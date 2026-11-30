/**
 * @file almotionpredictor_test.cpp
 * @brief Unit tests for viewer-side motion prediction arithmetic
 *
 * Copyright (c) 2026, Alchemy Viewer Project.
 *
 * The source code in this file is provided to you under the terms of the
 * GNU Lesser General Public License, version 2.1, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A
 * PARTICULAR PURPOSE. Terms of the LGPL can be found in doc/LGPL-licence.txt
 * in this distribution, or online at http://www.gnu.org/licenses/lgpl-2.1.txt
 *
 */

#include "linden_common.h"

#include <catch2/catch_test_macros.hpp>
#include "altestmatchers.h"

#include "../almotionpredictor.h"

#include <cmath>
#include <limits>

namespace
{
    struct predictor_data
    {
        ALMotionPredictor mPredictor;
        ALMotionPredictor::Tuning mTuning;   // defaults: 1 s / 3 s / K=4 / cap 10 / step 0.5, cadence off

        static constexpr F32 GRAVITY = -9.80665f;

        /// Feed the predictor @p count updates spaced @p interval apart, as a sim sending at a
        /// steady rate would.
        void feedCadence(F32 interval, S32 count = 12)
        {
            F64 t = 100.0;   // not zero: the first-update mark is "have I seen one", not a time
            for (S32 i = 0; i < count; ++i)
            {
                mPredictor.noteUpdate(t);
                t += interval;
            }
        }

        /// Drop from rest for @p seconds at @p fps, the way interpolateLinearMotion steps.
        /// Returns the total displacement and, through @p out_first, the first frame's.
        F32 drop(F32 fps, F32 seconds, F32* out_first = nullptr) const
        {
            const F32 dt = 1.f / fps;
            const S32 frames = (S32)std::lround(seconds * fps);
            const LLVector3 accel(0.f, 0.f, GRAVITY);

            LLVector3 vel = ALMotionPredictor::finalVelocity(LLVector3::zero, accel);
            LLVector3 pos = LLVector3::zero;

            for (S32 i = 0; i < frames; ++i)
            {
                const LLVector3 step = ALMotionPredictor::positionDelta(vel, accel, dt);
                if (i == 0 && out_first)
                {
                    *out_first = step.mV[VZ];
                }
                pos += step;
                vel += accel * dt;
            }

            return pos.mV[VZ];
        }
    };

    // ---------------------------------------------------------------- cadence

    TEST_CASE_METHOD(predictor_data, "ALMotionPredictor: one update establishes no rate", "[ALMotionPredictor]")
    {
        UNSCOPED_INFO("nothing seen yet");
        CHECK_FALSE(mPredictor.hasCadence());

        mPredictor.noteUpdate(100.0);
        UNSCOPED_INFO("a single update is a timestamp, not a rate");
        CHECK_FALSE(mPredictor.hasCadence());

        mPredictor.noteUpdate(100.1);
        UNSCOPED_INFO("a second update gives a rate");
        CHECK(mPredictor.hasCadence());
        UNSCOPED_INFO("interval is the observed gap");
        CHECK_THAT(mPredictor.getUpdateInterval(), ll_test::WithinBits(0.1f, 16));
    }

    TEST_CASE_METHOD(predictor_data, "ALMotionPredictor: cadence converges on a steady rate", "[ALMotionPredictor]")
    {
        feedCadence(0.1f);
        CHECK_THAT(mPredictor.getUpdateInterval(), ll_test::WithinBits(0.1f, 16));

        ALMotionPredictor slow;
        // Drive the second one directly so both start clean.
        F64 t = 100.0;
        for (S32 i = 0; i < 12; ++i) { slow.noteUpdate(t); t += 1.0; }
        CHECK_THAT(slow.getUpdateInterval(), ll_test::WithinBits(1.0f, 16));
    }

    TEST_CASE_METHOD(predictor_data, "ALMotionPredictor: silence is not folded back into the rate", "[ALMotionPredictor]")
    {
        feedCadence(0.1f);
        const F32 before = mPredictor.getUpdateInterval();

        // The gap the window exists to detect must not move the threshold to wherever the object
        // already is, or an object can never be late.
        mPredictor.noteUpdate(200.0);
        UNSCOPED_INFO("a long gap is not evidence about a send rate");
        CHECK(mPredictor.getUpdateInterval() == before);

        mPredictor.forgetCadence();
        UNSCOPED_INFO("a handoff clears it");
        CHECK_FALSE(mPredictor.hasCadence());
    }

    // ----------------------------------------------------------------- window

    TEST_CASE_METHOD(predictor_data, "ALMotionPredictor: no observed cadence means no taper", "[ALMotionPredictor]")
    {
        mTuning.mCadenceAware = true;
        const ALMotionPredictor::Window w = mPredictor.phaseOutWindow(mTuning);
        UNSCOPED_INFO("a ballistic object the sim never corrects keeps coasting");
        CHECK_FALSE(w.isTapering());
        UNSCOPED_INFO("and keeps its full step");
        CHECK(ALMotionPredictor::phaseOutFactor(60.f, w) == 1.f);
    }

    TEST_CASE_METHOD(predictor_data, "ALMotionPredictor: window scales with the object's own update rate", "[ALMotionPredictor]")
    {
        mTuning.mCadenceAware = true;
        struct { F32 mInterval; F32 mStart; F32 mEnd; } cases[] = {
            { 0.1f,  1.f,  3.f },   // ~10 Hz: floored at the configured phase-out time
            { 0.5f,  2.f,  4.f },   // ~2 Hz throttled: 4 x 0.5
            { 1.0f,  4.f,  6.f },   // 1 Hz scripted mover: not called late at 3 s
        };

        for (const auto& c : cases)
        {
            ALMotionPredictor p;
            F64 t = 100.0;
            for (S32 i = 0; i < 12; ++i) { p.noteUpdate(t); t += c.mInterval; }

            const ALMotionPredictor::Window w = p.phaseOutWindow(mTuning);
            CAPTURE(c.mInterval);
            REQUIRE(w.isTapering());
            REQUIRE_THAT(w.mStart, ll_test::WithinBits(c.mStart, 16));
            REQUIRE_THAT(w.mEnd, ll_test::WithinBits(c.mEnd, 16));
            UNSCOPED_INFO("taper span is preserved");
            REQUIRE(w.mEnd - w.mStart >= 2.f - 1e-4f);
        }
    }

    TEST_CASE_METHOD(predictor_data, "ALMotionPredictor: a very slow mover is still bounded by the cap", "[ALMotionPredictor]")
    {
        ALMotionPredictor p;
        F64 t = 100.0;
        for (S32 i = 0; i < 12; ++i) { p.noteUpdate(t); t += 2.4; }   // just inside credible

        // 8 x 2.4 is 19.2 s, which would be a window wide enough that the object never stops.
        mTuning.mCadenceAware  = true;
        mTuning.mCadenceFactor = 8.f;

        const ALMotionPredictor::Window w = p.phaseOutWindow(mTuning);
        CHECK(w.isTapering());
        CHECK_THAT(w.mStart, ll_test::WithinBits(mTuning.mCadenceCap, 16));
        UNSCOPED_INFO("and the taper still follows it");
        CHECK_THAT(w.mEnd, ll_test::WithinBits(mTuning.mCadenceCap + 2.f, 16));
    }

    TEST_CASE_METHOD(predictor_data, "ALMotionPredictor: legacy mode ignores cadence entirely", "[ALMotionPredictor]")
    {
        // No cadence observed at all, yet the window still exists -- that is the default.
        const ALMotionPredictor::Window w = mPredictor.phaseOutWindow(mTuning);
        CHECK(w.isTapering());
        CHECK_THAT(w.mStart, ll_test::WithinBits(1.f, 4));
        CHECK_THAT(w.mEnd, ll_test::WithinBits(3.f, 4));
    }

    // ------------------------------------------------------------------- ramp

    TEST_CASE_METHOD(predictor_data, "ALMotionPredictor: the phase-out ramp is continuous and monotone and bounded", "[ALMotionPredictor]")
    {
        ALMotionPredictor::Window w;
        w.mStart = 1.f;
        w.mEnd   = 3.f;

        UNSCOPED_INFO("full before the window");
        CHECK(ALMotionPredictor::phaseOutFactor(0.5f, w) == 1.f);
        UNSCOPED_INFO("full at the start");
        CHECK(ALMotionPredictor::phaseOutFactor(1.f, w) == 1.f);
        UNSCOPED_INFO("stopped at the end");
        CHECK(ALMotionPredictor::phaseOutFactor(3.f, w) == 0.f);
        UNSCOPED_INFO("stopped after it");
        CHECK(ALMotionPredictor::phaseOutFactor(9.f, w) == 0.f);
        UNSCOPED_INFO("halfway");
        CHECK_THAT(ALMotionPredictor::phaseOutFactor(2.f, w), ll_test::WithinBits(0.5f, 16));

        // The step the two-branch form put in was about a third of full speed. Walking the ramp at
        // 240 fps, no single frame may drop by anything like that.
        const F32 dt = 1.f / 240.f;
        F32 prev = 1.f;
        F32 worst = 0.f;
        for (F32 t = 0.f; t < 4.f; t += dt)
        {
            const F32 v = ALMotionPredictor::phaseOutFactor(t, w);
            CAPTURE(t);
            REQUIRE(v <= prev + 1e-6f);
            worst = llmax(worst, prev - v);
            prev = v;
        }
        UNSCOPED_INFO("no step in the curve");
        CHECK(worst < 0.01f);
    }

    // --------------------------------------------------------------- dt clamp

    TEST_CASE_METHOD(predictor_data, "ALMotionPredictor: a stalled frame cannot carry an object the whole stall", "[ALMotionPredictor]")
    {
        UNSCOPED_INFO("an ordinary frame passes through");
        CHECK_THAT(ALMotionPredictor::clampFrameStep(1.f / 60.f, mTuning),
                   ll_test::WithinBits(1.f / 60.f, 5));
        UNSCOPED_INFO("a 30 s pause is bounded");
        CHECK(ALMotionPredictor::clampFrameStep(30.f, mTuning) == mTuning.mMaxFrameStep);
        UNSCOPED_INFO("time never runs backwards");
        CHECK(ALMotionPredictor::clampFrameStep(-1.f, mTuning) == 0.f);

        mTuning.mMaxFrameStep = 0.f;
        UNSCOPED_INFO("zero disables the clamp");
        CHECK(ALMotionPredictor::clampFrameStep(30.f, mTuning) == 30.f);
    }

    // ------------------------------------------------------------ integration

    TEST_CASE_METHOD(predictor_data, "ALMotionPredictor: integration is independent of frame rate", "[ALMotionPredictor]")
    {
        const F32 reference = drop(60.f, 1.f);
        const F32 fps[] = { 30.f, 45.f, 90.f, 120.f, 144.f, 240.f, 300.f };

        for (F32 f : fps)
        {
            CAPTURE(f);
            REQUIRE_THAT(drop(f, 1.f), ll_test::WithinBits(reference, 8));
        }
    }

    TEST_CASE_METHOD(predictor_data, "ALMotionPredictor: converting once reproduces the old per-frame form exactly", "[ALMotionPredictor]")
    {
        // The viewer used to fold the timestep correction into every frame as
        //     (vel + 0.5 * (dt - PHYSICS_TIMESTEP) * accel) * dt
        // rather than converting the velocity once on arrival. Expanding both shows they are the
        // same expression -- v*dt + 0.5*a*dt^2 - 0.5*a*TS*dt either way -- so this restructure is
        // a refactor and nothing more. That is worth pinning: it is the claim that lets the
        // separate question of the correction's direction be settled on its own.
        const F32 fps[] = { 30.f, 45.f, 60.f, 120.f, 144.f, 240.f, 300.f };
        const LLVector3 accel(0.f, 0.f, GRAVITY);
        const F32 SIM_TS = ALMotionPredictor::SIM_TIMESTEP;

        for (F32 f : fps)
        {
            const F32 dt = 1.f / f;
            const S32 frames = (S32)std::lround(f);   // one second

            LLVector3 old_vel = LLVector3::zero;      // old form integrated the reported velocity
            LLVector3 new_vel = ALMotionPredictor::finalVelocity(LLVector3::zero, accel);
            F32 old_pos = 0.f;
            F32 new_pos = 0.f;

            for (S32 i = 0; i < frames; ++i)
            {
                const LLVector3 old_step = (old_vel + (0.5f * (dt - SIM_TS)) * accel) * dt;
                old_pos += old_step.mV[VZ];
                old_vel += accel * dt;

                new_pos += ALMotionPredictor::positionDelta(new_vel, accel, dt).mV[VZ];
                new_vel += accel * dt;
            }

            CAPTURE(f);
            REQUIRE_THAT(new_pos, ll_test::WithinBits(old_pos, 20));
        }
    }

    TEST_CASE_METHOD(predictor_data, "ALMotionPredictor: the timestep correction currently opposes the acceleration", "[ALMotionPredictor]")
    {
        // Characterisation, not endorsement. With the direction the viewer has always used, a
        // dropped object is handed an initial velocity *against* gravity of half a timestep's
        // worth -- so for the first ~11 ms it rises, and whether any given frame shows that
        // depends on whether the frame is longer than 11 ms. Hence the first step of a fall is
        // downward at 30 fps and upward at 60 and above.
        //
        // Reading the average-velocity rationale literally gives the opposite sign: if a reported
        // velocity is the mean over the last step then the true velocity leads it and the offset
        // should add. This test exists so that flipping SIGN_AVERAGE_TO_FINAL fails loudly here
        // rather than silently changing every falling object, and it should be rewritten -- not
        // just re-baselined -- when the "Interpolate" residual log settles the question.
        F32 first_at_30 = 0.f;
        F32 first_at_60 = 0.f;
        drop(30.f, 0.2f, &first_at_30);
        drop(60.f, 0.2f, &first_at_60);

        UNSCOPED_INFO("first frame is downward when the frame outlasts the correction");
        CHECK(first_at_30 < 0.f);
        UNSCOPED_INFO("and upward when it does not -- this is the open question, not a feature");
        CHECK(first_at_60 > 0.f);

        const LLVector3 accel(0.f, 0.f, GRAVITY);
        const LLVector3 converted = ALMotionPredictor::finalVelocity(LLVector3::zero, accel);
        UNSCOPED_INFO("the offset opposes the acceleration");
        CHECK(converted.mV[VZ] * GRAVITY < 0.f);
    }

    TEST_CASE_METHOD(predictor_data, "ALMotionPredictor: the sim timestep correction is small and only along the acceleration", "[ALMotionPredictor]")
    {
        const LLVector3 accel(0.f, 0.f, GRAVITY);
        const LLVector3 converted = ALMotionPredictor::finalVelocity(LLVector3::zero, accel);

        // Half a timestep of gravity, ~0.109 m/s. Direction is deliberately whatever the viewer
        // has always used; see SIGN_AVERAGE_TO_FINAL.
        CHECK_THAT(fabsf(converted.mV[VZ]),
                   ll_test::WithinBits(fabsf(0.5f * GRAVITY * ALMotionPredictor::SIM_TIMESTEP), 16));
        CHECK(converted.mV[VX] == 0.f);
        CHECK(converted.mV[VY] == 0.f);

        // With no acceleration there is nothing to convert, which is the overwhelmingly common
        // case -- an avatar walking, a scripted mover at constant velocity.
        const LLVector3 walking(3.2f, 0.f, 0.f);
        UNSCOPED_INFO("unaccelerated velocity passes through untouched");
        CHECK(ALMotionPredictor::finalVelocity(walking, LLVector3::zero) == walking);
    }

    // ------------------------------------------------------------- the step

    /// A world whose land lies flat at mLand under a ceiling at 4096 m, whose circuit is
    /// mCircuit, and whose regions either reach everywhere, if mOpen, or end at the object's
    /// region, where a move off it holds the object where it was.
    struct test_world : public ALMotionPredictor::World
    {
        ALMotionPredictor::Circuit mCircuit{ false, 0.0 };
        F32  mLand = 0.f;
        bool mOpen = false;
        mutable S32 mCircuitsAsked = 0;

        ALMotionPredictor::Circuit circuit() const override
        {
            ++mCircuitsAsked;
            return mCircuit;
        }

        F32 landHeight(const LLVector3d&) const override { return mLand; }

        F32 maxHeight() const override { return 4096.f; }

        LLVector3d clipToVisibleRegions(const LLVector3d& start, const LLVector3d& end) const override
        {
            return mOpen ? end : start;
        }
    };

    struct step_data
    {
        ALMotionPredictor mPredictor;
        ALMotionPredictor::Tuning mTuning;
        ALMotionPredictor::Region mRegion;
        ALMotionPredictor::Object mObject;
        ALMotionPredictor::Motion mMotion;
        test_world mWorld;

        /// A unit cube 100 m up in the middle of a region, whose last update and last step were
        /// both at 10 s.
        step_data()
        {
            mRegion.mOriginGlobal.setVec(256000.0, 512000.0, 0.0);
            mObject.mScale.setVec(1.f, 1.f, 1.f);
            mMotion.mPositionRegion.setVec(128.f, 128.f, 100.f);
            mMotion.mLastInterpUpdateSecs  = 10.0;
            mMotion.mLastMessageUpdateSecs = 10.0;
        }

        /// One frame at @p frame_time, in @p region.
        ALMotionPredictor::Step frame(F64 frame_time, const ALMotionPredictor::Region* region)
        {
            return mPredictor.step(mMotion, mObject, region, mWorld, frame_time, mTuning);
        }

        ALMotionPredictor::Step frame(F64 frame_time) { return frame(frame_time, &mRegion); }

        /// @p seconds of frames at @p fps from the last step, giving what the last frame did.
        ALMotionPredictor::Step run(F64 fps, F64 seconds, const ALMotionPredictor::Region* region)
        {
            const F64 start = mMotion.mLastInterpUpdateSecs;
            const S32 frames = (S32)std::lround(seconds * fps);
            ALMotionPredictor::Step last;
            for (S32 i = 1; i <= frames; ++i)
            {
                last = frame(start + i / fps, region);
            }
            return last;
        }

        ALMotionPredictor::Step run(F64 fps, F64 seconds) { return run(fps, seconds, &mRegion); }
    };

    void checkNear(const LLVector3& actual, const LLVector3& expected, F32 distance)
    {
        for (S32 i = 0; i < 3; ++i)
        {
            CAPTURE(i);
            CHECK_THAT(actual.mV[i], ll_test::WithinDistance(expected.mV[i], distance));
        }
    }

    void checkNear(const LLQuaternion& actual, const LLQuaternion& expected, F32 distance)
    {
        for (S32 i = 0; i < 4; ++i)
        {
            CAPTURE(i);
            CHECK_THAT(actual.mQ[i], ll_test::WithinDistance(expected.mQ[i], distance));
        }
    }

    TEST_CASE_METHOD(step_data, "ALMotionPredictor: a step carries an object on by its velocity and acceleration", "[ALMotionPredictor]")
    {
        mMotion.mVelocity.setVec(1.f, 0.f, 0.f);
        mMotion.mAcceleration.setVec(0.f, 0.f, -2.f);
        const ALMotionPredictor::Step last = run(60.0, 1.0);

        UNSCOPED_INFO("a metre along x, and a metre down, half of 2 m/s/s for a second squared");
        checkNear(mMotion.mPositionRegion, LLVector3(129.f, 128.f, 99.f), 1e-3f);
        checkNear(mMotion.mVelocity, LLVector3(1.f, 0.f, -2.f), 1e-4f);
        CHECK(last.mMoved);
        CHECK_FALSE(last.mTurned);
        CHECK_FALSE(mMotion.mStatic);
        UNSCOPED_INFO("its clock is the last frame's");
        CHECK(mMotion.mLastInterpUpdateSecs == 10.0 + 60 / 60.0);
        UNSCOPED_INFO("and the last update's time stays");
        CHECK(mMotion.mLastMessageUpdateSecs == 10.0);
    }

    TEST_CASE_METHOD(step_data, "ALMotionPredictor: a step turns a spinning object and adds the turn to its spin so far", "[ALMotionPredictor]")
    {
        mMotion.mAngularVelocity.setVec(0.f, 0.f, 1.f);
        const ALMotionPredictor::Step last = run(60.0, 1.0);

        // A radian about z, half of it in each of the quaternion's parts.
        const LLQuaternion turned(0.f, 0.f, std::sin(0.5f), std::cos(0.5f));
        checkNear(mMotion.mRotation, turned, 1e-5f);
        checkNear(mMotion.mAngularVelocityRot, turned, 1e-5f);
        CHECK_THAT(mMotion.mRotTime, ll_test::WithinDistance(1.f, 1e-5f));
        CHECK(last.mTurned);
        UNSCOPED_INFO("an object that only spins doesn't move");
        CHECK_FALSE(last.mMoved);
        CHECK(mMotion.mPositionRegion == LLVector3(128.f, 128.f, 100.f));
    }

    TEST_CASE_METHOD(step_data, "ALMotionPredictor: a static or selected object, or any with prediction off, is left as it was", "[ALMotionPredictor]")
    {
        mMotion.mVelocity.setVec(1.f, 0.f, 0.f);
        mMotion.mAngularVelocity.setVec(0.f, 0.f, 1.f);

        SECTION("static")
        {
            mMotion.mStatic = true;
        }
        SECTION("selected")
        {
            mObject.mSelected = true;
        }
        SECTION("prediction off")
        {
            mTuning.mVelocityInterpolate = false;
        }

        CHECK_FALSE(ALMotionPredictor::carriesOn(mMotion.mStatic, mObject.mSelected, mTuning));
        const ALMotionPredictor::Step last = frame(10.5);
        CHECK_FALSE(last.mMoved);
        CHECK_FALSE(last.mTurned);
        CHECK(mMotion.mPositionRegion == LLVector3(128.f, 128.f, 100.f));
        CHECK(mMotion.mRotation == LLQuaternion::DEFAULT);
        CHECK(mMotion.mRotTime == 0.f);
        UNSCOPED_INFO("its clock stays, so the next frame that steps it steps the whole time since");
        CHECK(mMotion.mLastInterpUpdateSecs == 10.0);
    }

    TEST_CASE_METHOD(step_data, "ALMotionPredictor: an attachment turns but rides its joint", "[ALMotionPredictor]")
    {
        mObject.mKind = ALMotionPredictor::Kind::Attachment;
        mMotion.mVelocity.setVec(1.f, 0.f, 0.f);
        mMotion.mAngularVelocity.setVec(0.f, 0.f, 1.f);
        const ALMotionPredictor::Step last = run(60.0, 1.0);

        CHECK(last.mTurned);
        CHECK_FALSE(last.mMoved);
        CHECK(mMotion.mPositionRegion == LLVector3(128.f, 128.f, 100.f));
        CHECK(mMotion.mVelocity == LLVector3(1.f, 0.f, 0.f));
        CHECK(mMotion.mLastInterpUpdateSecs == 10.0 + 60 / 60.0);
    }

    TEST_CASE_METHOD(step_data, "ALMotionPredictor: a region's time dilation slows the step", "[ALMotionPredictor]")
    {
        mRegion.mTimeDilation = 0.5f;
        mMotion.mVelocity.setVec(1.f, 0.f, 0.f);
        mMotion.mAngularVelocity.setVec(0.f, 0.f, 1.f);
        run(60.0, 1.0);

        checkNear(mMotion.mPositionRegion, LLVector3(128.5f, 128.f, 100.f), 1e-3f);
        checkNear(mMotion.mRotation, LLQuaternion(0.f, 0.f, std::sin(0.25f), std::cos(0.25f)), 1e-5f);
    }

    TEST_CASE_METHOD(step_data, "ALMotionPredictor: an object whose region isn't known turns undilated and holds", "[ALMotionPredictor]")
    {
        mRegion.mTimeDilation = 0.5f;
        mMotion.mVelocity.setVec(1.f, 0.f, 0.f);
        mMotion.mAngularVelocity.setVec(0.f, 0.f, 1.f);
        const ALMotionPredictor::Step last = run(60.0, 1.0, nullptr);

        checkNear(mMotion.mRotation, LLQuaternion(0.f, 0.f, std::sin(0.5f), std::cos(0.5f)), 1e-5f);
        CHECK_FALSE(last.mMoved);
        CHECK(mMotion.mPositionRegion == LLVector3(128.f, 128.f, 100.f));
        CHECK(mMotion.mLastInterpUpdateSecs == 10.0 + 60 / 60.0);
    }

    TEST_CASE_METHOD(step_data, "ALMotionPredictor: a stalled frame moves an object by the bound but turns it by the whole frame", "[ALMotionPredictor]")
    {
        mMotion.mVelocity.setVec(1.f, 0.f, 0.f);
        mMotion.mAcceleration.setVec(0.f, 0.f, -2.f);
        mMotion.mAngularVelocity.setVec(0.f, 0.f, 1.f);
        frame(12.0);

        UNSCOPED_INFO("half a second of the two");
        checkNear(mMotion.mPositionRegion, LLVector3(128.5f, 128.f, 99.75f), 1e-5f);
        checkNear(mMotion.mVelocity, LLVector3(1.f, 0.f, -1.f), 1e-6f);
        UNSCOPED_INFO("two radians");
        checkNear(mMotion.mRotation, LLQuaternion(0.f, 0.f, std::sin(1.f), std::cos(1.f)), 1e-6f);
    }

    TEST_CASE_METHOD(step_data, "ALMotionPredictor: a step tapers only while its circuit is lost or quiet", "[ALMotionPredictor]")
    {
        mMotion.mVelocity.setVec(1.f, 0.f, 0.f);

        SECTION("an update half a second ago never asks after the circuit")
        {
            mMotion.mLastInterpUpdateSecs = 10.49;
            mWorld.mCircuit = { true, 0.0 };
            frame(10.5);
            CHECK(mWorld.mCircuitsAsked == 0);
            CHECK_THAT(mMotion.mPositionRegion.mV[VX], ll_test::WithinDistance(128.01f, 1e-5f));
        }
        SECTION("a healthy circuit carries it on whole")
        {
            mMotion.mLastInterpUpdateSecs = 12.49;
            mWorld.mCircuit = { false, 0.2 };
            frame(12.5);
            CHECK(mWorld.mCircuitsAsked == 1);
            CHECK_THAT(mMotion.mPositionRegion.mV[VX], ll_test::WithinDistance(128.01f, 1e-5f));
        }
        SECTION("a lost circuit takes a quarter of the step at 2.5 s, from 1 s to nothing at 3 s")
        {
            mMotion.mLastInterpUpdateSecs = 12.49;
            mWorld.mCircuit = { true, 0.0 };
            frame(12.5);
            CHECK_THAT(mMotion.mPositionRegion.mV[VX], ll_test::WithinDistance(128.0025f, 1e-5f));
        }
        SECTION("a circuit quiet for 1.5 s tapers as a lost one does")
        {
            mMotion.mLastInterpUpdateSecs = 12.49;
            mWorld.mCircuit = { false, 1.5 };
            frame(12.5);
            CHECK_THAT(mMotion.mPositionRegion.mV[VX], ll_test::WithinDistance(128.0025f, 1e-5f));
        }
        SECTION("past 3 s it holds, and its clock moves on")
        {
            mMotion.mLastInterpUpdateSecs = 13.49;
            mWorld.mCircuit = { true, 0.0 };
            const ALMotionPredictor::Step last = frame(13.5);
            CHECK_FALSE(last.mMoved);
            CHECK(mMotion.mPositionRegion.mV[VX] == 128.f);
            CHECK(mMotion.mLastInterpUpdateSecs == 13.5);
        }
    }

    TEST_CASE_METHOD(step_data, "ALMotionPredictor: the land and the ceiling hold a step", "[ALMotionPredictor]")
    {
        SECTION("an object goes no deeper than its radius under the land")
        {
            mMotion.mPositionRegion.setVec(128.f, 128.f, 0.1f);
            mMotion.mVelocity.setVec(0.f, 0.f, -10.f);
            frame(10.1);
            CHECK_THAT(mMotion.mPositionRegion.mV[VZ], ll_test::WithinDistance(-0.5f * std::sqrt(3.f), 1e-6f));
        }
        SECTION("an avatar stays half its height above it")
        {
            mObject.mKind = ALMotionPredictor::Kind::Avatar;
            mObject.mScale.setVec(0.5f, 0.5f, 2.f);
            mMotion.mPositionRegion.setVec(128.f, 128.f, 0.1f);
            mMotion.mVelocity.setVec(0.f, 0.f, -10.f);
            frame(10.1);
            CHECK(mMotion.mPositionRegion.mV[VZ] == 1.f);
        }
        SECTION("an object goes no higher than the ceiling")
        {
            mMotion.mPositionRegion.setVec(128.f, 128.f, 4095.9f);
            mMotion.mVelocity.setVec(0.f, 0.f, 10.f);
            frame(10.1);
            CHECK(mMotion.mPositionRegion.mV[VZ] == 4096.f);
        }
        SECTION("and an avatar may")
        {
            mObject.mKind = ALMotionPredictor::Kind::Avatar;
            mMotion.mPositionRegion.setVec(128.f, 128.f, 4095.9f);
            mMotion.mVelocity.setVec(0.f, 0.f, 10.f);
            frame(10.1);
            CHECK_THAT(mMotion.mPositionRegion.mV[VZ], ll_test::WithinDistance(4096.9f, 1e-3f));
        }
        SECTION("with no limit to prediction's time, nothing holds it")
        {
            mTuning.mMaxTime = 0.f;
            mMotion.mPositionRegion.setVec(128.f, 128.f, 0.1f);
            mMotion.mVelocity.setVec(0.f, 0.f, -10.f);
            const ALMotionPredictor::Step last = frame(10.1);
            CHECK(last.mMoved);
            CHECK_THAT(mMotion.mPositionRegion.mV[VZ], ll_test::WithinDistance(-0.9f, 1e-6f));
        }
    }

    TEST_CASE_METHOD(step_data, "ALMotionPredictor: a move off the region into none stops there and retires the object", "[ALMotionPredictor]")
    {
        mMotion.mPositionRegion.setVec(255.5f, 128.f, 100.f);
        mMotion.mVelocity.setVec(10.f, 0.f, 0.f);
        mMotion.mAcceleration.setVec(1.f, 0.f, 0.f);

        SECTION("an object that doesn't spin")
        {
            const ALMotionPredictor::Step last = frame(10.1);
            CHECK(last.mMoved);
            CHECK(last.mStopped);
            CHECK(last.mRetired);
            CHECK(mMotion.mStatic);
            CHECK(mMotion.mPositionRegion == LLVector3(255.5f, 128.f, 100.f));
            CHECK(mMotion.mVelocity.isExactlyZero());
            CHECK(mMotion.mAcceleration.isExactlyZero());
        }
        SECTION("an object that spins stops but isn't retired")
        {
            mMotion.mAngularVelocity.setVec(0.f, 0.f, 1.f);
            const ALMotionPredictor::Step last = frame(10.1);
            CHECK(last.mStopped);
            CHECK_FALSE(last.mRetired);
            CHECK_FALSE(mMotion.mStatic);
        }
    }

    TEST_CASE_METHOD(step_data, "ALMotionPredictor: a crossing into a neighbour goes on for a second and then stops", "[ALMotionPredictor]")
    {
        mWorld.mOpen = true;
        mMotion.mPositionRegion.setVec(255.5f, 128.f, 100.f);
        mMotion.mVelocity.setVec(1.f, 0.f, 0.f);

        F64 crossed = 0.0;
        F64 at = 10.0;
        ALMotionPredictor::Step last;
        while (!last.mStopped && at < 20.0)
        {
            at += 0.1;
            last = frame(at);
            if (crossed == 0.0 && mMotion.mRegionCrossExpire != 0.0)
            {
                crossed = at;
                UNSCOPED_INFO("the crossing is found once the step is past the edge");
                CHECK(mMotion.mPositionRegion.mV[VX] > 256.f);
                CHECK(mMotion.mRegionCrossExpire == at + 1.0);
            }
        }

        REQUIRE(crossed != 0.0);
        REQUIRE(last.mStopped);
        UNSCOPED_INFO("it stops at the first frame more than a second after it crossed");
        CHECK(at > crossed + 1.0);
        CHECK(at - 0.1 <= crossed + 1.0 + 1e-9);
        CHECK(last.mRetired);
        CHECK(mMotion.mRegionCrossExpire == 0.0);
        CHECK(mMotion.mVelocity.isExactlyZero());
    }

    TEST_CASE_METHOD(step_data, "ALMotionPredictor: a step whose motion isn't finite holds the object", "[ALMotionPredictor]")
    {
        // Infinite, rather than NaN, which the viewer's fast floating point can take for zero. The
        // regions reach everywhere, so the edge doesn't clip the move back to a finite one.
        mWorld.mOpen = true;
        mMotion.mVelocity.setVec(std::numeric_limits<F32>::infinity(), 0.f, 0.f);
        const ALMotionPredictor::Step last = frame(10.1);
        CHECK(last.mHeld);
        CHECK_FALSE(last.mMoved);
        CHECK(mMotion.mPositionRegion == LLVector3(128.f, 128.f, 100.f));
        CHECK(mMotion.mLastInterpUpdateSecs == 10.1);
    }
}
