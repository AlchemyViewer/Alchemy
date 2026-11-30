/**
 * @file almotionpredictor.cpp
 * @brief The arithmetic behind viewer-side prediction of object motion between
 *        simulator updates
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * Alchemy Viewer Source Code
 * Copyright (C) 2026, Alchemy Viewer Project.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation;
 * version 2.1 of the License only.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 * $/LicenseInfo$
 */

#include "linden_common.h"

#include "almotionpredictor.h"

#include "llmath.h"

void ALMotionPredictor::noteUpdate(F64 now_seconds)
{
    if (mLastUpdate > 0.0)
    {
        const F32 gap = (F32)(now_seconds - mLastUpdate);
        if (gap >= MIN_CREDIBLE_INTERVAL && gap <= MAX_CREDIBLE_INTERVAL)
        {
            mUpdateInterval = (mUpdateInterval > 0.f)
                ? lerp(mUpdateInterval, gap, CADENCE_SMOOTHING)
                : gap;
        }
    }

    mLastUpdate = now_seconds;
}

void ALMotionPredictor::forgetCadence()
{
    mLastUpdate     = 0.0;
    mUpdateInterval = 0.f;
}

ALMotionPredictor::Window ALMotionPredictor::phaseOutWindow(const Tuning& tuning) const
{
    Window window;

    // Either bound switched off means prediction is never tapered, which is how the viewer
    // behaves with the interpolation times set to zero.
    if (tuning.mMaxTime <= 0.f || tuning.mPhaseOutTime <= 0.f)
    {
        return window;
    }

    if (!tuning.mCadenceAware)
    {
        window.mStart = tuning.mPhaseOutTime;
        window.mEnd   = llmax(tuning.mMaxTime, tuning.mPhaseOutTime);
        return window;
    }

    // One update is a timestamp, not a rate. Without a second one there is nothing to call late.
    if (!hasCadence())
    {
        return window;
    }

    // Scale the wait with how often this object actually speaks, so a 1 Hz scripted mover is not
    // stopped for a silence that is normal for it, and a 10 Hz avatar is not left coasting for
    // three seconds after its stream dies. The cap keeps a very slow mover bounded regardless.
    const F32 taper = tuning.mMaxTime - tuning.mPhaseOutTime;
    const F32 ceiling = llmax(tuning.mCadenceCap, tuning.mPhaseOutTime);

    window.mStart = llclamp(mUpdateInterval * tuning.mCadenceFactor, tuning.mPhaseOutTime, ceiling);
    window.mEnd   = llmax(tuning.mMaxTime, window.mStart + llmax(taper, 0.f));

    return window;
}

// static
F32 ALMotionPredictor::phaseOutFactor(F32 time_since_update, const Window& window)
{
    if (!window.isTapering() || time_since_update <= window.mStart)
    {
        return 1.f;
    }

    if (time_since_update >= window.mEnd)
    {
        return 0.f;
    }

    return (window.mEnd - time_since_update) / (window.mEnd - window.mStart);
}

// static
F32 ALMotionPredictor::clampFrameStep(F32 dt, const Tuning& tuning)
{
    if (dt <= 0.f)
    {
        return 0.f;
    }

    return (tuning.mMaxFrameStep > 0.f) ? llmin(dt, tuning.mMaxFrameStep) : dt;
}

// static
LLVector3 ALMotionPredictor::finalVelocity(const LLVector3& reported, const LLVector3& accel)
{
    return reported + accel * (SIGN_AVERAGE_TO_FINAL * 0.5f * SIM_TIMESTEP);
}

// static
LLVector3 ALMotionPredictor::positionDelta(const LLVector3& vel, const LLVector3& accel, F32 dt)
{
    return vel * dt + accel * (0.5f * dt * dt);
}

LLVector3d ALMotionPredictor::Region::globalFromRegion(const LLVector3& pos_region) const
{
    LLVector3d pos_region_d;
    pos_region_d.setVec(pos_region);
    return pos_region_d + mOriginGlobal;
}

LLVector3 ALMotionPredictor::Region::regionFromGlobal(const LLVector3d& pos_global) const
{
    LLVector3 pos_region;
    pos_region.setVec(pos_global - mOriginGlobal);
    return pos_region;
}

// static
bool ALMotionPredictor::carriesOn(bool is_static, bool selected, const Tuning& tuning)
{
    return !is_static && tuning.mVelocityInterpolate && !selected;
}

ALMotionPredictor::Step ALMotionPredictor::step(Motion& motion, const Object& object, const Region* region,
                                                const World& world, F64 frame_time, const Tuning& tuning) const
{
    Step step;
    if (!carriesOn(motion.mStatic, object.mSelected, tuning))
    {
        return step;
    }

    // calculate dt from last update
    const F32 time_dilation = region ? region->mTimeDilation : 1.0f;
    const F32 dt_raw = (F32)(frame_time - motion.mLastInterpUpdateSecs);
    const F32 dt = time_dilation * dt_raw;

    step.mTurned = turn(motion, dt);

    // An attachment rides its joint, so there is no linear motion to predict. An update carrying a
    // region handle the viewer does not know yet leaves the object's region unknown without
    // killing it, and the clamps below read the region for every predicted position, so such an
    // object holds where it is too.
    if (object.mKind != Kind::Attachment && region)
    {
        move(motion, step, object, *region, world, frame_time, dt, tuning);
    }

    // Update the last time we did anything. Leaving the clock behind on a frame with nothing to
    // integrate would store up the whole idle span as one huge dt the moment motion resumes.
    motion.mLastInterpUpdateSecs = frame_time;
    return step;
}

// static
bool ALMotionPredictor::turn(Motion& motion, F32 dt)
{
    //do target omega here
    motion.mRotTime += dt;
    LLVector3 ang_vel = motion.mAngularVelocity;
    F32 omega = ang_vel.magVecSquared();
    F32 angle = 0.0f;
    LLQuaternion dQ;
    if (omega > 0.00001f)
    {
        omega = sqrt(omega);
        angle = omega * dt;

        ang_vel *= 1.f/omega;

        // calculate the delta increment based on the object's angular velocity
        dQ.setQuat(angle, ang_vel);

        // Quaternion multiplication does not renormalise, and both of these accumulate one product
        // per frame for as long as the object spins. An llTargetOmega object that never receives a
        // rotation update -- the common case, since the simulator has nothing to correct -- drifts
        // off the unit sphere, and a rotation built from a quaternion of magnitude m scales the
        // object by m*m. Measured at 8 h and 300 fps that is a fifth of the object's size.

        // accumulate the angular velocity rotations to re-apply in the case of an object update
        motion.mAngularVelocityRot *= dQ;
        motion.mAngularVelocityRot.normalize();

        // Just apply the delta increment to the current rotation
        LLQuaternion new_rot = motion.mRotation * dQ;
        new_rot.normalize();
        motion.mRotation = new_rot;
        return true;
    }
    return false;
}

void ALMotionPredictor::move(Motion& motion, Step& step, const Object& object, const Region& region,
                             const World& world, F64 frame_time, F32 dt_seconds, const Tuning& tuning) const
{
    // linear motion
    //
    // The correction for update velocities being the average over the simulator's timestep rather
    // than the velocity at its end is applied once, when the update lands -- see finalVelocity. It
    // used to be folded into every frame here, on the stated assumption that time dilation keeps
    // dt at or above the simulator timestep. Dilation only ever makes dt smaller, and any viewer
    // running faster than the simulator's 45 Hz is already below it, so the correction term went
    // negative and on the first frame of a fall -- where velocity is still near zero -- it was
    // larger than the step it was correcting. Dropped objects moved upward before they moved down,
    // at 60 fps and above and never at 45.
    //
    // *TODO: should also wrap linear accel/velocity in check
    // to see if object is selected, instead of explicitly
    // zeroing it out

    // A frame that spans a stall -- a paused viewer, a snapshot floater holding FreezeTime, a long
    // hitch -- would otherwise carry every moving object forward by the whole of it in one step.
    F32 dt = clampFrameStep(dt_seconds, tuning);
    const F64 time_since_last_update = frame_time - motion.mLastMessageUpdateSecs;
    if (time_since_last_update <= 0.0 || dt <= 0.f)
    {
        // Nothing to integrate this frame.
        return;
    }

    const LLVector3 accel = motion.mAcceleration;
    const LLVector3 vel   = motion.mVelocity;

    if (tuning.mMaxTime <= 0.f)
    {   // Old code path ... unbounded, simple interpolation
        if (!(accel.isExactlyZero() && vel.isExactlyZero()))
        {
            // region local
            motion.mPositionRegion = positionDelta(vel, accel, dt) + motion.mPositionRegion;
            motion.mVelocity = vel + accel*dt;
            step.mMoved = true;
        }
        return;
    }

    if (accel.isExactlyZero() && vel.isExactlyZero())
    {
        return;
    }

    // Object is moving, and hasn't been too long since we got an update from the server

    // Calculate predicted position and velocity
    LLVector3 new_pos = positionDelta(vel, accel, dt);
    LLVector3 new_v = accel * dt;

    // How much of that step to keep. No window can open before the configured phase-out time, so
    // until then the answer is always "all of it" -- which also keeps the circuit lookup off the
    // common path.
    const F32 age = (F32)time_since_last_update;
    if (tuning.mPhaseOutTime > 0.f && age > tuning.mPhaseOutTime)
    {
        // The simulator will NOT send updates if the object continues normally on the path
        // predicted by the velocity and the acceleration (often gravity) sent to the viewer, so
        // silence on its own is not a fault. What distinguishes the two is this object's own
        // history: one that had been updating steadily and has now stopped is in trouble, one that
        // has never established a rate is not evidence of anything.
        Window window = phaseOutWindow(tuning);

        // The circuit is a second, independent signal -- if it is dead or blocked then nothing is
        // arriving for any object on it, whatever this one's history says.
        const Circuit circuit = world.circuit();

        if (!tuning.mCadenceAware)
        {   // The default: the taper engages only when the whole circuit looks broken. Any packet at
            // all -- terrain, a ping, someone's chat -- refreshes that clock, so on a healthy
            // connection prediction runs unbounded, which is what the simulator expects of an
            // object it has stopped correcting. (ALInterpolationCadenceAware trades that for the
            // object's own history, above.)
            if (!circuit.mLost && circuit.mSinceLastPacket <= (F64)tuning.mPhaseOutTime)
            {
                window = Window();
            }
        }
        else if (circuit.mLost && !window.isTapering())
        {   // No rate established for this object, but its simulator has stopped talking
            // altogether. Fall back to the configured window rather than coasting forever.
            window.mStart = tuning.mPhaseOutTime;
            window.mEnd   = llmax(tuning.mMaxTime, tuning.mPhaseOutTime);
        }

        // Note - not killing angular motion here, out of paranoia about stopping rotation for
        // llTargetOmega objects and not having it restart.
        const F32 phase_out = phaseOutFactor(age, window);
        if (phase_out <= 0.f)
        {
            // Prediction has been given up on entirely, so hold where we are. Falling through would
            // spend the terrain and region-edge clamps below on a zero-length step, and could still
            // shift the object -- which is not what "stop predicting" should mean.
            return;
        }

        if (phase_out < 1.f)
        {
            new_pos = new_pos * phase_out;
            new_v = new_v * phase_out;
        }
    }

    new_pos = new_pos + motion.mPositionRegion;
    new_v = new_v + vel;

    // Clamp interpolated position to minimum underground and maximum region height
    LLVector3d new_pos_global = region.globalFromRegion(new_pos);
    F32 min_height;
    if (object.mKind == Kind::Avatar)
    {   // Make a better guess about AVs not going underground
        min_height = world.landHeight(new_pos_global);
        min_height += (0.5f * object.mScale.mV[VZ]);
    }
    else
    {   // This will put the object underground, but we can't tell if it will stop
        // at ground level or not. Allow objects to go up to their radius underground.
        const F32 land_height = world.landHeight(new_pos_global);
        const F32 radius = 0.5f * object.mScale.length();
        min_height = land_height - radius;
        // Cap maximum height
        new_pos.mV[VZ] = llmin(world.maxHeight(), new_pos.mV[VZ]);
    }

    new_pos.mV[VZ] = llmax(min_height, new_pos.mV[VZ]);

    // Check to see if it's going off the region
    LLVector3 temp(new_pos.mV[VX], new_pos.mV[VY], 0.f);
    if (temp.clamp(0.f, region.mWidth))
    {   // Going off this region, so see if we might end up on another region
        const LLVector3d old_pos_global = region.globalFromRegion(motion.mPositionRegion);
        new_pos_global = region.globalFromRegion(new_pos);     // Re-fetch in case it got clipped above

        // Clip the positions to known regions
        const LLVector3d clip_pos_global = world.clipToVisibleRegions(old_pos_global, new_pos_global);
        if (clip_pos_global != new_pos_global)
        {
            // Was clipped, so this means we hit a edge where there is no region to enter
            const LLVector3 clip_pos = region.regionFromGlobal(clip_pos_global);
            LL_DEBUGS("Interpolate") << "Hit empty region edge, clipped predicted position to "
                                     << clip_pos
                                     << " from " << new_pos << LL_ENDL;
            new_pos = clip_pos;

            // Stop motion and get server update for bouncing on the edge
            new_v.clear();
            motion.mAcceleration.clear();
            step.mStopped = true;
        }
        else
        {
            // Check for how long we are crossing.
            // Note: theoretically we can find time from velocity, acceleration and
            // distance from border to new position, but it is not going to work
            // if 'phase_out' activates
            if (motion.mRegionCrossExpire == 0.0)
            {
                // Workaround: we can't accurately figure out time when we cross border
                // so just write down time 'after the fact', it is far from optimal in
                // case of lags, but for lags the prediction phase-out kicks in first
                LL_DEBUGS("Interpolate") << "Predicted region crossing, new position " << new_pos << LL_ENDL;
                motion.mRegionCrossExpire = frame_time + (F64)tuning.mRegionCrossingTime;
            }
            else if (frame_time > motion.mRegionCrossExpire)
            {
                // Predicting crossing over 1s, stop motion
                // Stop motion
                LL_DEBUGS("Interpolate") << "Predicting region crossing for too long, stopping at " << new_pos << LL_ENDL;
                new_v.clear();
                motion.mAcceleration.clear();
                step.mStopped = true;
                motion.mRegionCrossExpire = 0.0;
            }
        }
    }
    else
    {
        motion.mRegionCrossExpire = 0.0;
    }

    // Set new position and velocity. The message path already refuses a non-finite position; the
    // predicted one can pick one up from the region clipping above, and a NaN here reaches the
    // drawable and the octree, where it is far harder to trace back.
    if (!new_pos.isFinite() || !new_v.isFinite())
    {
        step.mHeld = true;
        return;
    }

    motion.mPositionRegion = new_pos;
    motion.mVelocity = new_v;
    step.mMoved = true;

    // Prediction can bring an object to rest on its own -- the region-edge clamps above clear
    // velocity and acceleration outright. Static is otherwise only recomputed when a message
    // arrives, and if the simulator believes this object already crossed, none ever does: it stays
    // on the active list and in the more expensive active partition for the rest of the session,
    // walked every frame to do nothing. Retire it here instead.
    if (!motion.mStatic
        && new_v.isExactlyZero()
        && motion.mAcceleration.isExactlyZero()
        && motion.mAngularVelocity.isExactlyZero())
    {
        motion.mStatic = true;
        step.mRetired = true;
    }
}
