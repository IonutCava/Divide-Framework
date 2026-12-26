/*
Copyright (c) 2018 DIVIDE-Studio
Copyright (c) 2009 Ionut Cava

This file is part of DIVIDE Framework.

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software
and associated documentation files (the "Software"), to deal in the Software
without restriction,
including without limitation the rights to use, copy, modify, merge, publish,
distribute, sublicense,
and/or sell copies of the Software, and to permit persons to whom the
Software is furnished to do so,
subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED,
INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
DAMAGES OR OTHER LIABILITY,
WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
IN CONNECTION WITH THE SOFTWARE
OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

*/

#pragma once
#ifndef DVD_COMMAND_BUFFER_POOL_H_
#define DVD_COMMAND_BUFFER_POOL_H_

#include "CommandBuffer.h"

#include "Core/Headers/BlockArray.h"
#include "Platform/Threading/Headers/SharedMutex.h"

namespace Divide {
namespace GFX {

/// Hands out command buffers and keeps them, with their storage, for reuse once they are returned.
class CommandBufferPool
{
 public:
    /// poolSizeFactor is the initial number of slots and must be a power of two. The pool grows when it runs out.
    explicit CommandBufferPool(size_t poolSizeFactor);
    ~CommandBufferPool();

    [[nodiscard]] Handle<CommandBuffer> allocateBuffer( const char* name, size_t reservedCmdCount );
    void deallocateBuffer(Handle<CommandBuffer>& handle );
    /// Returns nullptr for a free slot or a mismatched generation. Never blocks.
    /// Discard copies on return. The 8-bit generation can match a later allocation after 256 reuses.
    [[nodiscard]] CommandBuffer* get( Handle<CommandBuffer> handle ) const noexcept;

    void reset() noexcept;

 private:
    static constexpr U32 NO_FREE_SLOT = U32_MAX;
    static constexpr U16 NOT_IN_USE   = U16_MAX; ///< Matches no 8-bit handle generation
    /// Every index a handle can hold, except for the last one, which is the invalid index
    static constexpr size_t MAX_SLOTS = INVALID_HANDLE<CommandBuffer>._index;

    /// get() reads _liveGeneration without the lock, then _buffer if the slot is in use. Every other access needs the lock.
    struct Slot
    {
        CommandBuffer*   _buffer{ nullptr };            ///< Created on first use, kept until the pool is destroyed
        U32              _nextFree{ NO_FREE_SLOT };     ///< Only used while the slot is free
        std::atomic<U16> _liveGeneration{ NOT_IN_USE }; ///< The current handle's generation, NOT_IN_USE while free
        U8               _nextGeneration{ 0u };
    };

    /// Puts slots [first, last) at the front of the free list, lowest index first
    void prependFreeSlotsLocked( size_t first, size_t last ) noexcept;

 private:
    BlockArray<Slot, MAX_SLOTS> _slots;
    MemoryPool<CommandBuffer, prevPOW2( sizeof( CommandBuffer ) ) * (1u << 3u)> _memPool;
    Mutex _mutex;
    U32 _freeHead{ NO_FREE_SLOT };
};

void InitPools(const size_t poolSizeFactor);
void DestroyPools() noexcept;

[[nodiscard]] Handle<CommandBuffer> AllocateCommandBuffer(const char* name, size_t reservedCmdCount = CommandBuffer::COMMAND_BUFFER_INIT_SIZE );
void DeallocateCommandBuffer(Handle<CommandBuffer>& buffer);
[[nodiscard]] CommandBuffer* Get(Handle<CommandBuffer> handle) noexcept;

}; //namespace GFX
}; //namespace Divide

#endif //DVD_COMMAND_BUFFER_POOL_H_

#include "CommandBufferPool.inl"
