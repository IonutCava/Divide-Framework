// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_ANIMATION_BLENDED_POSE_H_
#define DVD_ANIMATION_BLENDED_POSE_H_

#include "AnimationClip.h"
#include "AnimationEvaluator.h"
#include "SkinnedVertexCache.h"
#include "Core/Math/Headers/Line.h"

namespace Divide::Animation
{
    class SkinPaletteTable;

    /// One character's stack of animation layers and the pose it produces (decision 0012, D9). Layer 0 is the clip the character
    /// is playing, and covers the whole skeleton. Each higher layer replaces the pose below it, on part of the skeleton if it has
    /// a mask. Every layer can crossfade between two clips. All parts of a character share one object.
    /// The skeleton and the clips must outlive it. Not thread safe, but different objects can be evaluated at the same time.
    class BlendedPose
    {
    public:
        static constexpr U8  MAX_LAYERS = 4u;
        static constexpr U32 NO_CLIP    = U32_MAX;

        /// How the character's own playback moved since the last call
        struct Playback
        {
            /// Time in the clip of layer 0, before wrapping
            D64  _baseSeconds{ 0.0 };
            /// Simulation time since the last call. Zero while paused, which holds the fades too.
            D64  _deltaSeconds{ 0.0 };
            /// Scales clip time but not fades
            F32  _speed{ 1.f };
            U32  _baseClip{ NO_CLIP };
            bool _reverse{ false };
        };

        struct LayerClip
        {
            /// Names the mask for playsRequest. Zero is the whole skeleton.
            U64  _maskID{ 0u };
            U32  _clip{ NO_CLIP };
            /// Zero switches at once
            F32  _fadeSeconds{ 0.f };
            /// A clip that does not loop fades its layer out so that both end together. Its fades take at most half of it each.
            bool _loop{ true };
        };

        /// Where the poses are in this frame's table, and what they hold
        struct Written
        {
            PoseKey _currentPose{};
            PoseKey _previousPose{};
            U32 _current{ U32_MAX };
            /// SkinPaletteTable::INVALID_OFFSET if this object was not drawn before
            U32 _previous{ U32_MAX };
        };

        BlendedPose( const Skeleton& skeleton, std::span<const AnimationClip> clips, bool useDualQuaternions );

        /// Starts fading layer 0 from one clip to another. Returns the time at which the target clip has to start: startSeconds, or
        /// where it already is if it was still fading out, which then turns the fade around.
        /// A layer mixes two clips at most, so a third one drops the clip that contributes less, which can show as a small jump.
        [[nodiscard]] D64 crossfadeBase( const Playback& from, U32 targetClip, D64 startSeconds, F32 fadeSeconds ) noexcept;
        /// Plays a clip on a layer above 0, and fades it in or crosses over from the layer's current clip.
        /// A looping clip that already plays there with the same mask plays on, so this can be called in every update.
        /// The mask holds one weight per joint; an empty one covers the whole skeleton. A clip without a length has to loop.
        void playLayer( U8 layer, const LayerClip& clip, std::span<const F32> jointWeights );
        void stopLayer( U8 layer, F32 fadeSeconds ) noexcept;
        /// True if playing this looping clip again would change nothing. Cheap enough to ask in every update.
        [[nodiscard]] bool playsRequest( U8 layer, const LayerClip& clip ) const noexcept;

        void advance( const Playback& playback ) noexcept;
        /// Builds the pose from the current clips, times and weights
        void evaluate() noexcept;

        /// False once no layer adds anything to the clip the character is playing
        [[nodiscard]] bool active() const noexcept;
        /// Changes with every evaluation. Zero before the first one.
        [[nodiscard]] U64 revision() const noexcept { return _revision; }
        /// Empty before the first evaluation
        [[nodiscard]] std::span<const mat4<F32>> palette() const noexcept;
        /// Lines from every joint to its parent, in mesh space
        [[nodiscard]] const vector<Line>& skeletonLines();

        /// Adds the current pose, and the one that was drawn in the previous frame, to this frame's table. Every part can call it.
        [[nodiscard]] Written write( SkinPaletteTable& tableInOut );
        /// Adds only the pose that was drawn last, for a character that has stopped blending
        [[nodiscard]] U32 writeLastDrawn( SkinPaletteTable& tableInOut ) const;
        [[nodiscard]] PoseKey lastDrawnPose() const noexcept;

        /// Identifies the part whose playback drives layer 0. Only compared, never read. Null if that part is gone.
        PROPERTY_RW( const void*, leader, nullptr );

    private:
        struct LayerSource
        {
            /// Empty covers every joint
            vector<F32> _jointWeights;
            D64  _seconds{ 0.0 };
            U32  _clip{ NO_CLIP };
            bool _loop{ true };
        };

        struct Layer
        {
            LayerSource _current{};
            LayerSource _previous{};
            U64 _maskID{ 0u };
            /// Share of the current clip against the previous one
            F32 _crossfade{ 1.f };
            /// Share of the layer against the ones below it
            F32 _weight{ 0.f };
            /// Length of every fade of this layer
            F32 _fadeSeconds{ 0.f };
            bool _stopping{ false };
        };

        struct Palette
        {
            vector<mat4<F32>>      _matrices;
            vector<DualQuaternion> _dualQuaternions;
        };

        static constexpr U8 NOT_DRAWN = U8_MAX;

        static void StartCrossfade( Layer& layerInOut, LayerSource&& target, F32 fadeSeconds ) noexcept;
        void advanceUpperLayer( Layer& layerInOut, const Playback& playback ) const noexcept;
        /// Follows the character's own playback. A clip change that was not a crossfade ends the running one.
        void syncBase( const Playback& playback ) noexcept;
        [[nodiscard]] U32 addPalette( const Palette& palette, SkinPaletteTable& tableInOut ) const;

        std::array<Layer, MAX_LAYERS> _layers{};
        /// The pose drawn last stays intact in one while the next one is built in the other
        std::array<Palette, 2u> _palettes{};
        vector<JointTransform> _local;
        vector<mat4<F32>> _model;
        vector<Line> _lines;
        std::span<const AnimationClip> _clips;
        const Skeleton& _skeleton;
        U64 _revision{ 0u };
        U64 _linesRevision{ 0u };
        U64 _writtenFrame{ 0u };
        /// Revision of the pose that was drawn last
        U64 _drawnRevision{ 0u };
        const U64 _id;
        Written _written{};
        U8 _currentPalette{ 0u };
        U8 _drawnPalette{ NOT_DRAWN };
        bool _useDualQuaternions{ false };
        bool _reverse{ false };
    };

    /// Weights that cover one joint and everything below it. Returns false if no joint has this name.
    [[nodiscard]] bool MaskFromJoint( const Skeleton& skeleton, U64 jointNameHash, vector<F32>& jointWeightsOut );

} // namespace Divide::Animation

#endif //DVD_ANIMATION_BLENDED_POSE_H_
