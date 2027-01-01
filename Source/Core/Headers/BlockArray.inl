// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_BLOCK_ARRAY_INL_
#define DVD_BLOCK_ARRAY_INL_

namespace Divide
{
    template<typename T, size_t MaxSize>
    BlockArray<T, MaxSize>::BlockArray( const size_t firstBlockSize )
        : _firstBlockShift( std::countr_zero( firstBlockSize ) )
    {
        DIVIDE_ASSERT( std::has_single_bit( firstBlockSize ) && firstBlockSize <= MaxSize,
                       "BlockArray: the first block's size must be a power of two that fits in the maximum size" );

        addBlock( firstBlockSize );
    }

    template<typename T, size_t MaxSize>
    T* BlockArray<T, MaxSize>::find( const size_t index ) const noexcept
    {
        if ( index >= MaxSize ) [[unlikely]]
        {
            return nullptr;
        }

        const size_t block = std::bit_width( index >> _firstBlockShift );
        T* elements = _blocks[block].load( std::memory_order_acquire );
        if ( elements == nullptr )
        {
            return nullptr;
        }

        const size_t firstIndex = block == 0u ? 0u : size_t{ 1u } << ( block - 1u + _firstBlockShift );
        return &elements[index - firstIndex];
    }

    template<typename T, size_t MaxSize>
    size_t BlockArray<T, MaxSize>::size() const noexcept
    {
        return _size.load( std::memory_order_acquire );
    }

    template<typename T, size_t MaxSize>
    bool BlockArray<T, MaxSize>::grow()
    {
        const size_t oldSize = size();
        if ( oldSize == MaxSize )
        {
            return false;
        }

        addBlock( std::min( oldSize, MaxSize - oldSize ) );
        return true;
    }

    template<typename T, size_t MaxSize>
    void BlockArray<T, MaxSize>::addBlock( const size_t blockSize )
    {
        _blockStorage[_blockCount] = std::make_unique<T[]>( blockSize );
        _blocks[_blockCount].store( _blockStorage[_blockCount].get(), std::memory_order_release );
        _size.store( size() + blockSize, std::memory_order_release );
        ++_blockCount;
    }

} //namespace Divide

#endif //DVD_BLOCK_ARRAY_INL_
