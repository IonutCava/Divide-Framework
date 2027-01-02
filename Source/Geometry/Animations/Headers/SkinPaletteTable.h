// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_ANIMATION_SKIN_PALETTE_TABLE_H_
#define DVD_ANIMATION_SKIN_PALETTE_TABLE_H_

#include "PoseEvaluation.h"
#include "SkinnedVertexCache.h"

namespace Divide
{
    class SceneAnimator;
} // namespace Divide

namespace Divide::Animation
{
    /// Every skin palette that one frame draws with, how to build it and where it goes in the GPU buffer. A pose is stored once,
    /// however many characters show it. The palettes of the last frame can still be found, because motion vectors read them.
    /// Offsets count vec4 values and change every frame. Not thread safe.
    class SkinPaletteTable
    {
    public:
        static constexpr U32 INVALID_OFFSET = U32_MAX;
        /// Offsets reach the shaders as floats, which hold every whole number up to twice this one. The buffer holds two frames.
        static constexpr size_t MAX_VALUE_COUNT = size_t{ 1u } << 23u;

        /// How to build one palette
        struct Job
        {
            const SceneAnimator* _animator{ nullptr };
            U32 _offset{ 0u };
            /// Size of the palette
            U32 _valueCount{ 0u };
            /// First entry in layers()
            U32 _firstLayer{ 0u };
            /// Zero if the palette is already in values()
            U32 _layerCount{ 0u };
            /// First entry in values()
            U32 _firstValue{ 0u };
        };

        /// Makes the palettes of the current frame the previous ones and starts an empty frame
        void beginFrame() noexcept;

        /// Offset of a pose that this frame already has, or INVALID_OFFSET. Poses need a valid key.
        [[nodiscard]] U32 find( const PoseKey& pose ) const noexcept { return Find( _current, pose ); }
        /// The same for the previous frame
        [[nodiscard]] U32 findPrevious( const PoseKey& pose ) const noexcept { return Find( _previous, pose ); }

        /// Adds a pose that this frame does not have yet and returns its offset. Whatever the layers refer to has to stay as it is
        /// until the palettes are built.
        [[nodiscard]] U32 add( const PoseKey& pose, const SceneAnimator& animator, std::span<const PoseLayer> layers );
        /// Adds a pose whose palette is already known
        [[nodiscard]] U32 add( const PoseKey& pose, const SceneAnimator& animator, std::span<const mat4<F32>> palette );
        /// Adds a palette that leaves every vertex in its bind pose
        [[nodiscard]] U32 addBindPose( const PoseKey& pose, const SceneAnimator& animator );

        /// Builds the palette of one job on the CPU
        void build( const Job& job, std::span<float4> paletteOut );
        /// Builds every palette of the frame on the CPU. The result is indexed by offset and valid until the next change.
        [[nodiscard]] std::span<const float4> buildAll();

        [[nodiscard]] std::span<const Job>       jobs()       const noexcept { return { _jobs.data(), _jobs.size() }; }
        [[nodiscard]] std::span<const PoseLayer> layers()     const noexcept { return { _layers.data(), _layers.size() }; }
        [[nodiscard]] std::span<const float4>    values()     const noexcept { return { _values.data(), _values.size() }; }
        /// Size of all palettes of this frame together
        [[nodiscard]] U32                        valueCount() const noexcept { return _valueCount; }

    private:
        struct Entry
        {
            PoseKey _pose{};
            U64 _frame{ 0u };
            U32 _offset{ 0u };
        };

        /// Open addressing hash table. An entry from another frame counts as free, so a new frame clears nothing.
        struct Lookup
        {
            vector<Entry> _entries;
            size_t _count{ 0u };
            U64 _frame{ 1u };
        };

        [[nodiscard]] static size_t SlotOf( const Lookup& lookup, const PoseKey& pose ) noexcept;
        [[nodiscard]] static U32 Find( const Lookup& lookup, const PoseKey& pose ) noexcept;
        [[nodiscard]] Job& addJob( const PoseKey& pose, const SceneAnimator& animator );
        void growLookup();

        Lookup _current{};
        Lookup _previous{};
        vector<Job> _jobs;
        vector<PoseLayer> _layers;
        vector<float4> _values;
        vector<float4> _built;
        PoseEvaluator _evaluator;
        U64 _frame{ 1u };
        U32 _valueCount{ 0u };
    };

} // namespace Divide::Animation

#endif //DVD_ANIMATION_SKIN_PALETTE_TABLE_H_
