/**
 * @file almotionpredictor.h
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

#ifndef AL_MOTIONPREDICTOR_H
#define AL_MOTIONPREDICTOR_H

#include "llmath.h"
#include "llquaternion.h"
#include "stdtypes.h"
#include "v3dmath.h"
#include "v3math.h"

/**
 * Everything @ref LLViewerObject::idleUpdate has to decide about an object's motion, minus the
 * viewer.
 *
 * Between updates the viewer carries an object forward along the velocity and acceleration the
 * simulator last sent. Two questions have to be answered every frame -- how far to step, and how
 * much to believe a prediction that is getting old -- and @ref step answers both, then holds the
 * result to the land, the region's ceiling and the regions the viewer knows. Deliberately free of
 * viewer globals so @c almotionpredictor_test can exercise it directly: the step asks what it
 * needs of the world through @ref World, and is handed what it needs of the object.
 *
 * One instance lives on each @ref LLViewerObject, because the second question is answered from
 * that object's own history: see @ref phaseOutWindow.
 */
class ALMotionPredictor
{
public:
    /// The simulator steps its physics at 45 Hz. Update velocities are averages over one such
    /// step rather than the velocity at its end, so they need converting before they are
    /// integrated -- see @ref finalVelocity.
    static constexpr F32 SIM_TIMESTEP = 1.f / 45.f;

    /// Knobs, all in seconds except the three that are not.
    struct Tuning
    {
        /// False carries no object on at all, as the VelocityInterpolate setting turns it off.
        bool mVelocityInterpolate = true;
        /// Longest an object is carried on past its region's edge into a neighbour before it is
        /// stopped there, to wait for its new region's update.
        F32  mRegionCrossingTime = 1.f;
        /// Earliest a taper may begin, in seconds of silence. Floor for the cadence-derived start.
        F32  mPhaseOutTime  = 1.f;
        /// Where prediction has stopped entirely. Must exceed @c mPhaseOutTime to leave a ramp.
        F32  mMaxTime       = 3.f;
        /// Multiples of an object's own observed update interval before its taper starts.
        F32  mCadenceFactor = 4.f;
        /// Ceiling on the cadence-derived start, so a very slow mover still stops eventually.
        F32  mCadenceCap    = 10.f;
        /// Largest single step, seconds. Bounds what a stall can do when the viewer resumes.
        F32  mMaxFrameStep  = 0.5f;
        /// True opens the window on the object's own cadence. False, the default, ignores it: the
        /// window is then the fixed [mPhaseOutTime, mMaxTime], and the caller decides from the
        /// circuit whether it applies at all. Off until the cadence heuristic has been checked
        /// against what the simulator actually does with a ballistic object it has nothing to
        /// correct -- the very silence it would read as a fault.
        bool mCadenceAware  = false;
    };

    /// Where a taper runs from and to, in seconds since the last update.
    struct Window
    {
        F32 mStart = -1.f;
        F32 mEnd   = -1.f;

        /// A window only tapers if one was established. An object whose update rate has never
        /// been observed has no basis for calling silence a fault, and keeps coasting.
        bool isTapering() const { return mStart >= 0.f && mEnd > mStart; }
    };

    // -- observed update cadence ---------------------------------------------------------------

    /**
     * Record that an update was accepted at @p now_seconds.
     *
     * The gap since the previous one feeds an EWMA of this object's update interval. The first
     * call only sets the mark: one update is a timestamp, not a rate.
     */
    void noteUpdate(F64 now_seconds);

    /// Forget the observed rate, for when an object's update source changes (a region handoff).
    void forgetCadence();

    bool hasCadence() const  { return mUpdateInterval > 0.f; }
    F32  getUpdateInterval() const { return mUpdateInterval; }

    // -- decisions -----------------------------------------------------------------------------

    /**
     * The taper window for this object.
     *
     * The simulator stops sending updates for two quite different reasons: the prediction is
     * still right (a ballistic arc it has nothing to correct), or the updates are not arriving
     * (loss, a handoff, an interest-list drop). Only the second should stop the object, and what
     * separates them is the object's own history -- an object that had been updating at 10 Hz and
     * has said nothing for two seconds is in trouble; one that has never sent a second update is
     * not evidence of anything. So the window opens at a multiple of the observed interval, never
     * earlier than @c mPhaseOutTime and never later than @c mCadenceCap, and an object with no
     * observed cadence gets no window at all.
     */
    Window phaseOutWindow(const Tuning& tuning) const;

    /**
     * How much of the predicted step to keep, 1 down to 0 across @p window.
     *
     * One expression rather than a first-frame case and a continuing case, which is what the two
     * of them were: written separately they disagreed, and the switch between them put a step of
     * about a third into a curve whose entire purpose is to not have one.
     */
    static F32 phaseOutFactor(F32 time_since_update, const Window& window);

    /// Bound a single step. A frame that spans a stall -- a paused viewer, a long hitch -- would
    /// otherwise carry every moving object forward by the whole of it at once.
    static F32 clampFrameStep(F32 dt, const Tuning& tuning);

    // -- integration ---------------------------------------------------------------------------

    /**
     * Convert a reported velocity into the velocity at the end of the simulator's timestep.
     *
     * Applied once, when an update arrives, rather than folded into every frame of the
     * integration. Done per frame it depends on the viewer's frame time, and above 45 fps the
     * correction is larger than the step it corrects: the first frame of a fall then moves the
     * object *upward*, by about half a millimetre at 120 fps and not at all at 45.
     *
     * @see SIGN_AVERAGE_TO_FINAL for the size and direction of the offset.
     */
    static LLVector3 finalVelocity(const LLVector3& reported, const LLVector3& accel);

    /// Exact constant-acceleration step. Frame-size independent, and never opposes @p accel.
    static LLVector3 positionDelta(const LLVector3& vel, const LLVector3& accel, F32 dt);

    // -- a frame's step ------------------------------------------------------------------------

    /// What an object is, as far as its step goes.
    enum class Kind : U8
    {
        Object,     ///< moved and spun, and held no deeper under the land than its radius
        Avatar,     ///< moved and spun, and held above the land by half its height
        Attachment, ///< spun but not moved, since it rides its avatar's joint
    };

    /// An object's motion as each frame's step reads it and leaves it: the fields of
    /// @ref LLViewerObject that prediction keeps.
    struct Motion
    {
        LLVector3    mPositionRegion;              ///< where it stands in its region
        LLQuaternion mRotation;                    ///< against its parent, or its region for a root
        LLVector3    mVelocity;
        LLVector3    mAcceleration;
        LLVector3    mAngularVelocity;
        LLQuaternion mAngularVelocityRot;          ///< its spin so far, which an update puts back
        F32          mRotTime               = 0.f; ///< the seconds it has spun
        F64          mLastInterpUpdateSecs  = 0.0; ///< the frame time of its last step
        F64          mLastMessageUpdateSecs = 0.0; ///< when the last update whose motion read came
        F64          mRegionCrossExpire     = 0.0; ///< when a crossing stops it; 0 with none under way
        bool         mStatic                = false;
    };

    /// What else a step reads of the object.
    struct Object
    {
        Kind      mKind     = Kind::Object;
        bool      mSelected = false;
        LLVector3 mScale;
    };

    /// The object's region, where the viewer knows it.
    struct Region
    {
        LLVector3d mOriginGlobal;
        F32        mWidth        = 256.f;
        F32        mTimeDilation = 1.f;

        /// A position in the region, as a global one (LLViewerRegion::getPosGlobalFromRegion).
        LLVector3d globalFromRegion(const LLVector3& pos_region) const;
        /// A global position, as one in the region (LLViewerRegion::getPosRegionFromGlobal).
        LLVector3 regionFromGlobal(const LLVector3d& pos_global) const;
    };

    /// The circuit to the object's region, as the taper reads it.
    struct Circuit
    {
        /// Dead or blocked, or not found.
        bool mLost = true;
        /// The seconds since it brought a packet of any kind, or 0 if it was not found.
        F64  mSinceLastPacket = 0.0;
    };

    /// What a step asks of the world around the object. The viewer answers from LLWorld and the
    /// message system; a test answers from the world it sets up.
    class World
    {
    public:
        virtual ~World() = default;

        /// The circuit to the object's region. Asked only once the object has gone longer than
        /// the phase-out time without an update, so the common path never looks it up.
        virtual Circuit circuit() const = 0;
        /// The land's height under a global position, the object's own region tried first
        /// (LLWorld::resolveLandHeightGlobal).
        virtual F32 landHeight(const LLVector3d& pos_global) const = 0;
        /// The highest an object may be (LLWorld::getRegionMaxHeight).
        virtual F32 maxHeight() const = 0;
        /// Where a move from @p start to @p end ends, held to the regions the viewer knows
        /// (LLWorld::clipToVisibleRegions). Asked only of a move that leaves the object's region.
        virtual LLVector3d clipToVisibleRegions(const LLVector3d& start, const LLVector3d& end) const = 0;
    };

    /// What a step changed, for the viewer to apply to its object.
    struct Step
    {
        bool mTurned  = false; ///< its rotation and spin so far turned
        bool mMoved   = false; ///< its position and velocity moved
        bool mStopped = false; ///< a region's edge took its acceleration away
        bool mRetired = false; ///< it came to rest, and is static from now on
        bool mHeld    = false; ///< its predicted motion wasn't finite, so it held where it was
    };

    /// Whether a frame steps an object at all: never a static one, nor a selected one, which the
    /// editor holds, nor any while prediction is off.
    static bool carriesOn(bool is_static, bool selected, const Tuning& tuning);

    /**
     * Carries an object's motion on to @p frame_time, as each frame does between its updates.
     *
     * The time since its last step, times its region's dilation, turns it by its angular velocity
     * and moves it by its velocity and acceleration, held to @c mMaxFrameStep, and tapered once
     * prediction has gone on too long without an update: see @ref phaseOutWindow. The move is then
     * held above the land and below the ceiling, and to the regions the viewer knows, where a
     * crossing into a neighbour may go on for @c mRegionCrossingTime. An object that comes to rest
     * so is retired to static. Its clock moves to @p frame_time whatever else it does, so the next
     * frame steps it from here; an object the frame does not carry on (@ref carriesOn) is left as
     * it was, its clock with it. @p region is null if the viewer doesn't know the object's region,
     * which turns the object at no dilation and moves it nowhere.
     */
    Step step(Motion& motion, const Object& object, const Region* region, const World& world,
              F64 frame_time, const Tuning& tuning) const;

private:
    /// Turns an object by its angular velocity for @p dt, true if it spins fast enough to turn.
    static bool turn(Motion& motion, F32 dt);

    /// Moves an object that isn't an attachment for @p dt_seconds.
    void move(Motion& motion, Step& step, const Object& object, const Region& region,
              const World& world, F64 frame_time, F32 dt_seconds, const Tuning& tuning) const;

private:
    /**
     * Direction of the average-to-final velocity conversion, in units of `0.5 * accel * timestep`.
     *
     * -1 reproduces what the viewer has always done. It is not obviously right: if a reported
     * velocity really is the mean over the last timestep then the true velocity *leads* it and
     * the offset should be +1, which is 44 mm of difference per 0.2 s of prediction under gravity.
     * The two are distinguishable by measuring predicted position against the next reported one,
     * which the "Interpolate" debug log now records -- so this stays where the viewer has it until
     * that reading says otherwise, and changing it is a one-character change here.
     */
    static constexpr F32 SIGN_AVERAGE_TO_FINAL = -1.f;

    /// Weight given to the newest interval. Low enough that one late packet does not redefine
    /// the object's rate, high enough to follow a sim that genuinely changes its send rate.
    static constexpr F32 CADENCE_SMOOTHING = 0.25f;

    /// Intervals outside this are not evidence about a send rate: below is a burst of updates in
    /// one frame, above is the silence the window exists to detect, and folding either back into
    /// the average would move the threshold to wherever the object already is.
    static constexpr F32 MIN_CREDIBLE_INTERVAL = SIM_TIMESTEP;
    static constexpr F32 MAX_CREDIBLE_INTERVAL = 2.5f;

    F64 mLastUpdate     = 0.0;
    F32 mUpdateInterval = 0.f;  ///< EWMA; <= 0 until a second update has been seen
};

#endif // AL_MOTIONPREDICTOR_H
