// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_ANIMATION_LIVE_POSE_H_
#define DVD_ANIMATION_LIVE_POSE_H_

#include "PoseEvaluation.h"
#include "SkinnedVertexCache.h"

namespace Divide
{
    class BoundingBox;
} // namespace Divide

namespace Divide::Animation
{
    struct SkinBounds;

    /// A character's pose from outside its clips, given once per simulation tick (decision 0012, D2). Frames blend its last two ticks.
    /// All parts of a character share one object. The skeleton must outlive it. Not thread safe.
    class LivePose
    {
    public:
        explicit LivePose( const Skeleton& skeleton );

        /// The first pose shows at once. Later ones take effect with the next tick, and the last call before it counts.
        /// Holds one parent-relative transform per joint. Returns false for any other number of them.
        [[nodiscard]] bool set( std::span<const JointTransform> localPose );
        /// Does nothing if it was already called for this tick
        void advance( U64 tick );

        [[nodiscard]] const PoseEvaluator& current() const noexcept { return _current._evaluator; }
        /// 0 is the previous tick, 1 the current one. Valid until the next change or call.
        [[nodiscard]] const PoseEvaluator& between( F32 factor );
        /// Mesh-space bounds of every pose that between() can return
        [[nodiscard]] BoundingBox skinBounds( const SkinBounds& bounds ) const noexcept;

        /// True if the drawn pose changes on every frame until the next tick
        [[nodiscard]] bool movesBetweenTicks() const noexcept { return _moving; }
        /// Changes with every tick that moves the drawn pose, including the one in which it comes to rest
        [[nodiscard]] PoseKey key() const noexcept { return { ._source = _id, ._pose = to_U64( _revision ) << 32u }; }
        /// Of the pose that between() returns
        [[nodiscard]] PoseKey key( F32 factor ) const noexcept;

    private:
        struct Tick
        {
            vector<JointTransform> _local;
            PoseEvaluator _evaluator;
        };

        Tick _current{};
        Tick _previous{};
        Tick _between{};
        vector<JointTransform> _next;
        const Skeleton& _skeleton;
        const U64 _id;
        U64 _tick{ 0u };
        U32 _revision{ 0u };
        F32 _betweenFactor{ -1.f }; ///< Of the pose in _between, negative if there is none
        bool _hasNext{ false };
        bool _moving{ false }; ///< The two ticks differ
    };

} // namespace Divide::Animation

#endif //DVD_ANIMATION_LIVE_POSE_H_
