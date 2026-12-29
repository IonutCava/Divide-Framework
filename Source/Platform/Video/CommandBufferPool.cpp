// Copyright (c) 2026 DIVIDE-Studio


#include "Headers/CommandBufferPool.h"

namespace Divide {
namespace GFX {

static CommandBufferPool* g_sCommandBufferPool = nullptr;

void InitPools(const size_t poolSizeFactor)
{
    DIVIDE_ASSERT(g_sCommandBufferPool == nullptr);

    g_sCommandBufferPool = new CommandBufferPool(poolSizeFactor);
}

void DestroyPools() noexcept
{
    delete g_sCommandBufferPool;
    g_sCommandBufferPool = nullptr;
    CommandMemory::Trim();
}

CommandBufferPool::CommandBufferPool(const size_t poolSizeFactor)
    : _slots( poolSizeFactor )
{
    prependFreeSlotsLocked( 0u, _slots.size() );
}

CommandBufferPool::~CommandBufferPool()
{
    for ( size_t i = 0u; i < _slots.size(); ++i )
    {
        _memPool.deleteElement( _slots.find( i )->_buffer );
    }
}

void CommandBufferPool::prependFreeSlotsLocked( const size_t first, const size_t last ) noexcept
{
    for ( size_t i = last; i > first; --i )
    {
        const U32 index = to_U32( i - 1u );
        _slots.find( index )->_nextFree = _freeHead;
        _freeHead = index;
    }
}

void CommandBufferPool::reset() noexcept
{
    LockGuard<Mutex> lock( _mutex );
    for ( size_t i = 0u; i < _slots.size(); ++i )
    {
        Slot* slot = _slots.find( i );
        slot->_liveGeneration.store( NOT_IN_USE, std::memory_order_relaxed );
        if ( slot->_buffer != nullptr )
        {
            slot->_buffer->clear();
        }
    }

    _freeHead = NO_FREE_SLOT;
    prependFreeSlotsLocked( 0u, _slots.size() );
}

Handle<CommandBuffer> CommandBufferPool::allocateBuffer( const char* name, const size_t reservedCmdCount )
{
    LockGuard<Mutex> lock( _mutex );
    if ( _freeHead == NO_FREE_SLOT )
    {
        const size_t oldSize = _slots.size();
        if ( !_slots.grow() )
        {
            DIVIDE_UNEXPECTED_CALL();
        }
        prependFreeSlotsLocked( oldSize, _slots.size() );
    }

    const U32 index = _freeHead;
    Slot* slot = _slots.find( index );
    _freeHead = slot->_nextFree;

    if ( slot->_buffer == nullptr )
    {
        slot->_buffer = _memPool.newElement();
    }
    slot->_buffer->clear( name, reservedCmdCount );

    // Publishes the buffer to get(), so it has to come after every write above.
    const U8 generation = slot->_nextGeneration++;
    slot->_liveGeneration.store( generation, std::memory_order_release );

    return Handle<CommandBuffer>
    {
        ._generation = generation,
        ._index      = index
    };
}

void CommandBufferPool::deallocateBuffer( Handle<CommandBuffer>& handle )
{
    if ( handle != INVALID_HANDLE<CommandBuffer> )
    {
        LockGuard<Mutex> lock( _mutex );
        // A stale handle must not free its slot again: that would link the slot into the free list twice.
        CommandBuffer* buffer = get( handle );
        if ( buffer != nullptr )
        {
            _slots.find( handle._index )->_liveGeneration.store( NOT_IN_USE, std::memory_order_relaxed );
            buffer->clear();
            prependFreeSlotsLocked( handle._index, handle._index + 1u );
        }

        handle = INVALID_HANDLE<CommandBuffer>;
    }
}

CommandBuffer* CommandBufferPool::get( const Handle<CommandBuffer> handle ) const noexcept
{
    const Slot* slot = _slots.find( handle._index );
    const bool isCurrent = slot != nullptr && slot->_liveGeneration.load( std::memory_order_acquire ) == handle._generation;
    return isCurrent ? slot->_buffer : nullptr;
}

CommandBuffer* Get( const Handle<CommandBuffer> handle ) noexcept
{
    return g_sCommandBufferPool->get( handle );
}

Handle<CommandBuffer> AllocateCommandBuffer(const char* name, const size_t reservedCmdCount)
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

    return g_sCommandBufferPool->allocateBuffer(name, reservedCmdCount);
}

void DeallocateCommandBuffer( Handle<CommandBuffer>& buffer)
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

    g_sCommandBufferPool->deallocateBuffer(buffer);
}

}; //namespace GFX
}; //namespace Divide
