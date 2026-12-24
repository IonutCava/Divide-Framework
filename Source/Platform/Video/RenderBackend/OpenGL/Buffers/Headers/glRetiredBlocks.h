// Copyright (c) 2026 DIVIDE-Studio

#pragma once

namespace Divide::GLUtil::GLMemory
{
    /// Freed memory that the GPU may still read. Each block waits here for the first end-frame fence created after it was freed,
    /// so a mapped write to whatever takes its place cannot change a frame that is still being drawn.
    template<typename Block>
    class RetiredBlocks
    {
    public:
        /// Fences are numbered in the order they are created. `fence` must not go backwards from one call to the next.
        void retire( const Block& block, const U64 fence )
        {
            DIVIDE_ASSERT( _entries.empty() || _entries.back()._fence <= fence );
            _entries.push_back( Entry{ block, fence } );
        }

        /// Passes every block that waited for `completedFence` or an earlier one to `release`, oldest first
        template<typename Release>
        void releaseCompleted( const U64 completedFence, Release&& release )
        {
            size_t count = 0u;
            for ( ; count < _entries.size() && _entries[count]._fence <= completedFence; ++count )
            {
                release( _entries[count]._block );
            }
            _entries.erase( _entries.begin(), _entries.begin() + count );
        }

        /// Room for `count` waiting blocks, so freeing one mid-frame does not allocate
        void reserve( const size_t count ) { _entries.reserve( count ); }
        void clear() noexcept { _entries.clear(); }

    private:
        struct Entry
        {
            Block _block;
            U64 _fence;
        };

        vector<Entry> _entries;
    };

    /// Tries an allocation again, once, if `reclaim` made more memory available after the first attempt failed
    template<typename TryAllocate, typename Reclaim>
    [[nodiscard]] bool AllocateOrReclaim( TryAllocate&& tryAllocate, Reclaim&& reclaim )
    {
        return tryAllocate() || ( reclaim() && tryAllocate() );
    }
}
