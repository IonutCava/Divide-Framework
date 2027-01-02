/*
Copyright (c) 2018 DIVIDE-Studio
Copyright (c) 2009 Ionut Cava

This file is part of DIVIDE Framework.

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software
and associated documentation files (the "Software"), to deal in the Software
without restriction,
including without limitation the rights to use, copy, modify, merge, publish,
distribute, sublicense,
and/or sell copies of the Software, and to permit persons to whom the Software
is furnished to do so,
subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED,
INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
DAMAGES OR OTHER LIABILITY,
WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
CONNECTION WITH THE SOFTWARE
OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

*/

#pragma once
#ifndef DVD_OBJECT_POOL_H_
#define DVD_OBJECT_POOL_H_

#include "BlockArray.h"
#include "PoolHandle.h"

#include "Platform/Threading/Headers/SharedMutex.h"

namespace Divide {

/// Free slots are reused oldest-first (FIFO), so a freed slot waits behind every other free slot before it is
/// handed out again. A stale handle only matches a new object after its slot's 8-bit generation wraps, which
/// takes about 256 x (free slot count) allocations. A nearly full pool can still wrap a busy
/// slot quickly: handles are not guaranteed to stay stale forever.
/// N is the initial slot count and must be a power of two. Lookups never take the pool's lock.
template<typename T, size_t N, bool allowResize>
class ObjectPool {
    static_assert(std::has_single_bit(N) && N < U16_MAX, "PoolHandle ids are 16-bit and U16_MAX marks an empty free list");

public:
    /// Holds the pool's lock, so no other thread can add or remove objects during a batch of *Unlocked calls.
    class ScopedLocker
    {
    public:
        explicit ScopedLocker( ObjectPool& pool ) : _pool( pool ) { _pool.lock(); }
        ~ScopedLocker() { _pool.unlock(); }

        ScopedLocker( const ScopedLocker& ) = delete;
        ScopedLocker& operator=( const ScopedLocker& ) = delete;

    private:
        ObjectPool& _pool;
    };

    ObjectPool();

    template<typename... Args>
    [[nodiscard]] PoolHandle allocate(Args... args);
                        void deallocate(PoolHandle handle);

    [[nodiscard]] PoolHandle registerExisting(T& object);
                        void unregisterExisting(PoolHandle handle);

    /// Returns nullptr if the handle is stale or invalid. Never blocks, also while another thread holds the lock.
    [[nodiscard]] T* find( PoolHandle handle ) const noexcept;

    /// The *Unlocked variants expect the caller to hold the lock (see ScopedLocker).
    /// Constructors and destructors of pooled objects run under that lock, so they must not call back into the pool.
    template<typename... Args>
    [[nodiscard]] PoolHandle allocateUnlocked(Args... args);
                        void deallocateUnlocked(PoolHandle handle);

    [[nodiscard]] PoolHandle registerExistingUnlocked(T& object);
    /// Detaches the object from its slot and returns it; the caller owns it from here. A stale or invalid handle is fatal.
    [[nodiscard]] T* unregisterExistingUnlocked(PoolHandle handle);

    void lock();
    void unlock();

protected:
    static constexpr U16 NO_FREE_SLOT = U16_MAX;
    static constexpr size_t MAX_SLOTS = allowResize ? U16_MAX : N;

    /// find() reads the object and the generation without the lock. Every write needs the lock.
    struct Slot
    {
        /// nullptr while the slot is free
        std::atomic<T*>  _object{ nullptr };
        /// Full reuse count for in-flight lookups. Only the low eight bits travel in a PoolHandle.
        std::atomic<U32> _generation{ 0u };
        /// The next slot in the free list. Only used while the slot is free.
        U16              _nextFree{ NO_FREE_SLOT };
    };

    /// Links slots [first, last) onto the tail of the free list. The slots must be empty.
    void appendFreeSlotsUnlocked( size_t first, size_t last );

protected:
    BlockArray<Slot, MAX_SLOTS> _slots{ N };
    Mutex _poolLock;
    U16 _freeHead{ NO_FREE_SLOT };
    U16 _freeTail{ NO_FREE_SLOT };
};

} //namespace Divide

#endif //DVD_OBJECT_POOL_H_

#include "ObjectPool.inl"
