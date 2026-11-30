/**
 * @file aloracle_motion.cpp
 * @brief aloracle's motion prediction: an update's velocity converted, and a
 *        frame's step of an object between updates.
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * Alchemy Viewer Source Code
 * Copyright (C) 2026, Rye <rye@alchemyviewer.org>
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

#include "aloracleboundary.h"

#include "../newview/almotionpredictor.h"

#include "llmath.h"
#include "llquaternion.h"
#include "xform.h"

namespace
{
    LLVector3 vector(const float v[3])
    {
        return LLVector3(v[0], v[1], v[2]);
    }

    LLQuaternion quaternion(const float q[4])
    {
        return LLQuaternion(q[0], q[1], q[2], q[3]);
    }

    void put(const LLVector3& v, float out[3])
    {
        for (int i = 0; i < 3; ++i)
        {
            out[i] = v.mV[i];
        }
    }

    void put(const LLQuaternion& q, float out[4])
    {
        for (int i = 0; i < 4; ++i)
        {
            out[i] = q.mQ[i];
        }
    }

    /// The object's region and nothing else, its land the frame's under the
    /// ceiling. A move past the region's edge, which LLWorld would hold to
    /// the regions it knows, is noted rather than answered.
    class RegionAlone final : public ALMotionPredictor::World
    {
    public:
        explicit RegionAlone(const aloracle_motion_frame& frame) : mFrame(frame) {}

        ALMotionPredictor::Circuit circuit() const override
        {
            ALMotionPredictor::Circuit circuit;
            circuit.mLost = mFrame.circuit_lost != 0;
            circuit.mSinceLastPacket = mFrame.since_last_packet;
            return circuit;
        }

        // LLWorld::resolveLandHeightGlobal, with the object's region the only
        // one: LLViewerRegion::pointInRegionGlobal, then
        // LLSurface::resolveHeightGlobal.
        F32 landHeight(const LLVector3d& pos_global) const override
        {
            if (!mFrame.land)
            {
                return mFrame.land_height;
            }
            const LLVector3d origin(mFrame.region_origin[0], mFrame.region_origin[1], mFrame.region_origin[2]);
            LLVector3 pos_region;
            pos_region.setVec(pos_global - origin);
            const F32 width = mFrame.region_width;
            if (pos_region.mV[VX] < 0 || pos_region.mV[VX] >= width || pos_region.mV[VY] < 0
                || pos_region.mV[VY] >= width)
            {
                return 0.f;
            }
            return aloracle::landHeight(*mFrame.land, width, pos_region.mV[VX], pos_region.mV[VY]);
        }

        // LLWorld::getRegionMaxHeight
        F32 maxHeight() const override { return MAX_OBJECT_Z; }

        LLVector3d clipToVisibleRegions(const LLVector3d&, const LLVector3d& end) const override
        {
            mLeft = true;
            return end;
        }

        bool left() const { return mLeft; }

    private:
        const aloracle_motion_frame& mFrame;
        mutable bool mLeft = false;
    };

    bool kindOf(int32_t kind, ALMotionPredictor::Kind& out)
    {
        switch (kind)
        {
        case ALORACLE_MOTION_OBJECT:
            out = ALMotionPredictor::Kind::Object;
            return true;
        case ALORACLE_MOTION_AVATAR:
            out = ALMotionPredictor::Kind::Avatar;
            return true;
        case ALORACLE_MOTION_ATTACHMENT:
            out = ALMotionPredictor::Kind::Attachment;
            return true;
        default:
            return false;
        }
    }

    int32_t flagsOf(const ALMotionPredictor::Step& step)
    {
        return (step.mTurned ? ALORACLE_MOTION_TURNED : 0)
            | (step.mMoved ? ALORACLE_MOTION_MOVED : 0)
            | (step.mStopped ? ALORACLE_MOTION_STOPPED : 0)
            | (step.mRetired ? ALORACLE_MOTION_RETIRED : 0)
            | (step.mHeld ? ALORACLE_MOTION_HELD : 0);
    }
}

int32_t aloracle_motion_final_velocity(const float reported[3], const float acceleration[3], float velocity[3])
{
    if (!reported || !acceleration || !velocity)
    {
        return ALORACLE_BAD_ARGUMENT;
    }
    return aloracle::guarded(
        [&]() -> int32_t
        {
            put(ALMotionPredictor::finalVelocity(vector(reported), vector(acceleration)), velocity);
            return ALORACLE_OK;
        });
}

int32_t aloracle_motion_step(aloracle_motion* motion,
                             const aloracle_motion_parent* parent,
                             const aloracle_motion_frame* frame,
                             aloracle_motion_placement* placed,
                             int32_t* changed)
{
    ALMotionPredictor::Object object;
    if (!motion || !frame || !kindOf(frame->kind, object.mKind) || (frame->land && !aloracle::readable(*frame->land)))
    {
        return ALORACLE_BAD_ARGUMENT;
    }
    return aloracle::guarded(
        [&]() -> int32_t
        {
            object.mSelected = frame->selected != 0;
            object.mScale = vector(frame->scale);

            // Where LLViewerObject::getPositionRegion places it.
            const LLVector3 position = vector(motion->position);
            ALMotionPredictor::Motion stepped;
            stepped.mPositionRegion =
                parent ? vector(parent->position_region) + position * quaternion(parent->rotation) : position;
            stepped.mRotation = quaternion(motion->rotation);
            stepped.mVelocity = vector(motion->velocity);
            stepped.mAcceleration = vector(motion->acceleration);
            stepped.mAngularVelocity = vector(motion->angular_velocity);
            stepped.mAngularVelocityRot = quaternion(motion->angular_velocity_rot);
            stepped.mRotTime = motion->rot_time;
            stepped.mLastInterpUpdateSecs = motion->last_interp_update_secs;
            stepped.mLastMessageUpdateSecs = motion->last_message_update_secs;
            stepped.mRegionCrossExpire = motion->region_cross_expire;
            stepped.mStatic = motion->is_static != 0;

            ALMotionPredictor::Region region;
            region.mOriginGlobal.setVec(frame->region_origin[0], frame->region_origin[1], frame->region_origin[2]);
            region.mWidth = frame->region_width;
            region.mTimeDilation = frame->time_dilation;

            // The default tuning never asks the predictor for the cadence it keeps.
            const ALMotionPredictor predictor;
            const ALMotionPredictor::Tuning tuning;
            const RegionAlone world(*frame);
            const ALMotionPredictor::Step step = predictor.step(
                stepped, object, frame->has_region ? &region : nullptr, world, frame->frame_time, tuning);
            if (world.left())
            {
                return ALORACLE_BAD_ARGUMENT;
            }

            // Where LLViewerObject::setPositionRegion puts what moved.
            LLVector3 moved = position;
            if (step.mMoved)
            {
                moved = parent
                    ? (stepped.mPositionRegion - vector(parent->position_region)) * ~quaternion(parent->rotation_region)
                    : stepped.mPositionRegion;
            }

            put(moved, motion->position);
            put(stepped.mRotation, motion->rotation);
            put(stepped.mVelocity, motion->velocity);
            put(stepped.mAcceleration, motion->acceleration);
            put(stepped.mAngularVelocity, motion->angular_velocity);
            put(stepped.mAngularVelocityRot, motion->angular_velocity_rot);
            motion->rot_time = stepped.mRotTime;
            motion->last_interp_update_secs = stepped.mLastInterpUpdateSecs;
            motion->last_message_update_secs = stepped.mLastMessageUpdateSecs;
            motion->region_cross_expire = stepped.mRegionCrossExpire;
            motion->is_static = stepped.mStatic ? 1 : 0;

            if (placed)
            {
                // LLViewerObject::getPositionRegion and getRotationRegion.
                put(parent ? vector(parent->position_region) + moved * quaternion(parent->rotation) : moved,
                    placed->position);
                put(parent ? stepped.mRotation * quaternion(parent->rotation) : stepped.mRotation, placed->rotation);
            }
            if (changed)
            {
                *changed = flagsOf(step);
            }
            return ALORACLE_OK;
        });
}
