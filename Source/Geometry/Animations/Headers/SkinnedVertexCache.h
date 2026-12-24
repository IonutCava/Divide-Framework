// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_ANIMATION_SKINNED_VERTEX_CACHE_H_
#define DVD_ANIMATION_SKINNED_VERTEX_CACHE_H_

namespace Divide::Animation
{
    /// Identifies the contents of a skin palette. Two palettes with the same key hold the same pose for as long as the program runs.
    struct PoseKey
    {
        /// Whatever built the pose. Zero if the pose has no identity, so nothing may be kept for it.
        U64 _source{ 0u };
        U64 _pose{ 0u };

        [[nodiscard]] bool valid() const noexcept { return _source != 0u; }
        [[nodiscard]] bool operator==( const PoseKey& other ) const noexcept = default;
    };

    /// Decides which skinned meshes stay in the GPU vertex pool and where. A mesh in a given pose is stored once, however many
    /// characters show it, and stays until its room is needed. A block used in the current frame is never replaced.
    /// Positions and sizes count vertices. Not thread safe.
    class SkinnedVertexCache
    {
    public:
        static constexpr U32 INVALID_BASE = U32_MAX;

        struct Block
        {
            /// First vertex, or INVALID_BASE if the mesh does not fit in this frame
            U32  _base{ INVALID_BASE };
            /// The block does not hold the vertices yet. True only for the first caller.
            bool _needsSkinning{ false };
        };

        /// Forgets every block
        void reset( U32 capacity );
        void beginFrame();

        /// Finds or makes room for a mesh in a pose, and keeps it for this frame
        [[nodiscard]] Block acquire( const PoseKey& pose, U64 meshID, U32 vertexCount );
        /// Like acquire, but only for vertices that are already there
        [[nodiscard]] U32 find( const PoseKey& pose, U64 meshID ) noexcept;

        [[nodiscard]] U32 capacity() const noexcept { return _capacity; }
        /// Vertices that this frame's acquire calls asked for, including those that did not fit
        [[nodiscard]] U64 demand() const noexcept { return _demand; }
        /// Meshes that the cache remembers, with or without a block
        [[nodiscard]] size_t entryCount() const noexcept { return _entries.size() - _freeEntries.size(); }

    private:
        static constexpr U32 NONE = U32_MAX;

        struct Entry
        {
            PoseKey _pose{};
            U64 _meshID{ 0u };
            U64 _frame{ 0u };
            U32 _base{ INVALID_BASE };
            U32 _vertexCount{ 0u };
            U32 _nextInBucket{ NONE };
            /// Neighbours in the order of last use
            U32 _older{ NONE };
            U32 _newer{ NONE };
        };

        struct Range
        {
            U32 _base{ 0u };
            U32 _count{ 0u };
        };

        [[nodiscard]] size_t bucketOf( const PoseKey& pose, U64 meshID ) const noexcept;
        [[nodiscard]] U32 findEntry( const PoseKey& pose, U64 meshID ) const noexcept;
        [[nodiscard]] U32 addEntry( const PoseKey& pose, U64 meshID, U32 vertexCount );
        void removeEntry( U32 index );
        void growBuckets();
        void unlink( U32 index ) noexcept;
        void linkNewest( U32 index ) noexcept;
        void touch( U32 index ) noexcept;

        [[nodiscard]] U32 allocate( U32 vertexCount );
        void release( Range range );

        vector<Entry> _entries;
        vector<U32> _freeEntries;
        /// Entries of this frame that got no room
        vector<U32> _unplacedEntries;
        /// Chained hash table. Entries are linked by index, so a steady state allocates nothing.
        vector<U32> _buckets;
        /// Sorted by base. Neighbours are always merged.
        vector<Range> _freeRanges;
        U64 _frame{ 1u };
        U64 _demand{ 0u };
        U32 _capacity{ 0u };
        U32 _oldest{ NONE };
        U32 _newest{ NONE };
    };

} // namespace Divide::Animation

#endif //DVD_ANIMATION_SKINNED_VERTEX_CACHE_H_
