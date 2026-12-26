// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_BLOCK_ARRAY_H_
#define DVD_BLOCK_ARRAY_H_

namespace Divide
{
    /// An array that grows by adding blocks, so its elements never move and find() never needs a lock.
    /// Blocks are only freed with the array.
    /// Threads that share an element have to synchronise access to its contents themselves.
    template<typename T, size_t MaxSize>
    class BlockArray
    {
        static_assert( MaxSize > 0u );

    public:
        /// Starts with one block of firstBlockSize elements, which must be a power of two no larger than MaxSize.
        explicit BlockArray( size_t firstBlockSize );

        BlockArray( const BlockArray& ) = delete;
        BlockArray& operator=( const BlockArray& ) = delete;

        /// Returns nullptr if the array has not grown to hold that index. Any thread may call this at any time.
        [[nodiscard]] T* find( size_t index ) const noexcept;

        /// The number of elements in all blocks. Any thread may call this at any time.
        [[nodiscard]] size_t size() const noexcept;

        /// Doubles the size, up to MaxSize, with default-constructed elements. Returns false if the array already has
        /// MaxSize elements. Only one thread at a time may call this.
        [[nodiscard]] bool grow();

    private:
        /// One more than the block of the last index if the first block holds a single element
        static constexpr size_t MAX_BLOCKS = std::bit_width( MaxSize - 1u ) + 1u;

        void addBlock( size_t blockSize );

    private:
        /// The first block, then blocks that each hold as many elements as all blocks before them. The last one can be smaller.
        std::array<std::unique_ptr<T[]>, MAX_BLOCKS> _blockStorage{};
        /// Set for find() once a block's elements are built
        std::array<std::atomic<T*>, MAX_BLOCKS>      _blocks{};
        std::atomic<size_t>                          _size{ 0u };
        size_t                                       _blockCount{ 0u };
        size_t                                       _firstBlockShift{ 0u };
    };

} //namespace Divide

#endif //DVD_BLOCK_ARRAY_H_

#include "BlockArray.inl"
