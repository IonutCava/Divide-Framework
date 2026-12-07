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
#ifndef DVD_OBJECT_POOL_INL_
#define DVD_OBJECT_POOL_INL_

namespace Divide {

template<typename T, size_t N, bool allowResize>
ObjectPool<T, N, allowResize>::ObjectPool()
{
    _ids.resize(N, PoolHandle{});
    _pool.resize(N, nullptr);
    appendFreeSlotsUnlocked(0u, N);
}

template<typename T, size_t N, bool allowResize>
void ObjectPool<T, N, allowResize>::appendFreeSlotsUnlocked(const size_t first, const size_t last)
{
    for (size_t i = first; i < last; ++i)
    {
        const U16 idx = to_U16(i);
        _ids[idx]._id = NO_FREE_SLOT;
        if (_freeTail == NO_FREE_SLOT)
        {
            _freeHead = idx;
        }
        else
        {
            _ids[_freeTail]._id = idx;
        }
        _freeTail = idx;
    }
}

template<typename T, size_t N, bool allowResize>
T* ObjectPool<T, N, allowResize>::find(PoolHandle handle) const
{
    SharedLock<SharedMutex> r_lock(_poolLock);
    return findUnlocked(handle);
}

template<typename T, size_t N, bool allowResize>
T* ObjectPool<T, N, allowResize>::findUnlocked(PoolHandle handle) const
{
    const U32 id = handle._id;
    if (id == 0u || id > _ids.size())
    {
        return nullptr;
    }

    const U32 idx = id - 1u;
    const auto& slot = _ids[idx];
    if (slot._generation != handle._generation)
    {
        return nullptr;
    }

    return _pool[idx];
}

template<typename T, size_t N, bool allowResize>
void ObjectPool<T, N, allowResize>::lock()
{
    _poolLock.lock();
}

template<typename T, size_t N, bool allowResize>
void ObjectPool<T, N, allowResize>::unlock()
{
    _poolLock.unlock();
}

template<typename T, size_t N, bool allowResize>
void ObjectPool<T, N, allowResize>::lockShared() const
{
    _poolLock.lock_shared();
}

template<typename T, size_t N, bool allowResize>
void ObjectPool<T, N, allowResize>::unlockShared() const
{
    _poolLock.unlock_shared();
}

template<typename T, size_t N, bool allowResize>
template<typename... Args>
PoolHandle ObjectPool<T, N, allowResize>::allocate(Args... args)
{
    // Construct outside the lock: only the slot assignment needs it.
    T* obj = new T(FWD(args)...);
    return registerExisting(*obj);
}

template<typename T, size_t N, bool allowResize>
template<typename... Args>
PoolHandle ObjectPool<T, N, allowResize>::allocateUnlocked(Args... args)
{
    T* obj = new T(FWD(args)...);
    return registerExistingUnlocked(*obj);
}

template<typename T, size_t N, bool allowResize>
void ObjectPool<T, N, allowResize>::deallocate(const PoolHandle handle)
{
    T* obj = nullptr;
    {
        LockGuard<SharedMutex> w_lock(_poolLock);
        obj = unregisterExistingUnlocked(handle);
    }

    // Destructors run outside the lock so they can safely use the pool.
    delete obj;
}

template<typename T, size_t N, bool allowResize>
void ObjectPool<T, N, allowResize>::deallocateUnlocked(const PoolHandle handle)
{
    delete unregisterExistingUnlocked(handle);
}

template<typename T, size_t N, bool allowResize>
FORCE_INLINE PoolHandle ObjectPool<T, N, allowResize>::registerExisting( T& object )
{
    LockGuard<SharedMutex> w_lock( _poolLock );
    return registerExistingUnlocked(object);
}

template<typename T, size_t N, bool allowResize>
PoolHandle ObjectPool<T, N, allowResize>::registerExistingUnlocked( T& object )
{
    if (_freeHead == NO_FREE_SLOT)
    {
        if constexpr (!allowResize)
        {
            DIVIDE_UNEXPECTED_CALL();
        }
        else
        {
            const size_t oldSize = _ids.size();
            const size_t newSize = eastl::min(oldSize * 2u, MAX_SLOTS);
            if (newSize == oldSize)
            {
                DIVIDE_UNEXPECTED_CALL();
            }

            _ids.resize(newSize, PoolHandle{});
            _pool.resize(newSize, nullptr);
            appendFreeSlotsUnlocked(oldSize, newSize);
        }
    }

    const U16 idx = _freeHead;
    PoolHandle& handle = _ids[idx];
    _freeHead = handle._id;
    if (_freeHead == NO_FREE_SLOT)
    {
        _freeTail = NO_FREE_SLOT;
    }

    _pool[idx] = &object;
    handle._id = to_U16(idx + 1u);
    return handle;
}

template<typename T, size_t N, bool allowResize>
void ObjectPool<T, N, allowResize>::unregisterExisting(const PoolHandle handle)
{
    LockGuard<SharedMutex> w_lock(_poolLock);
    auto ret = unregisterExistingUnlocked(handle);
    DIVIDE_UNUSED(ret);
}

template<typename T, size_t N, bool allowResize>
T* ObjectPool<T, N, allowResize>::unregisterExistingUnlocked(const PoolHandle handle)
{
    const U32 id = handle._id;
    if (id == 0u || id > _ids.size())
    {
        DIVIDE_UNEXPECTED_CALL();
    }

    const U32 idx = id - 1u;
    PoolHandle& it = _ids[idx];
    T* obj = _pool[idx];
    if (it._generation != handle._generation || obj == nullptr)
    {
        DIVIDE_UNEXPECTED_CALL();
    }

    _pool[idx] = nullptr;
    ++it._generation;
    appendFreeSlotsUnlocked(idx, idx + 1u);
    return obj;
}

} //namespace Divide

namespace eastl
{
    template <>
    struct hash<Divide::PoolHandle>
    {
        size_t operator()(const Divide::PoolHandle& x) const noexcept
        {
            size_t h = 17;
            Divide::Util::Hash_combine(h, x._generation, x._id);
            return h;
        }
    };
} //namespace eastl

#endif //DVD_OBJECT_POOL_INL_
