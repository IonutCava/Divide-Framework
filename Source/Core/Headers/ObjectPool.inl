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
    appendFreeSlotsUnlocked(0u, _slots.size());
}

template<typename T, size_t N, bool allowResize>
void ObjectPool<T, N, allowResize>::appendFreeSlotsUnlocked(const size_t first, const size_t last)
{
    for (size_t i = first; i < last; ++i)
    {
        const U16 idx = to_U16(i);
        _slots.find(idx)->_nextFree = NO_FREE_SLOT;
        if (_freeTail == NO_FREE_SLOT)
        {
            _freeHead = idx;
        }
        else
        {
            _slots.find(_freeTail)->_nextFree = idx;
        }
        _freeTail = idx;
    }
}

template<typename T, size_t N, bool allowResize>
T* ObjectPool<T, N, allowResize>::find( const PoolHandle handle ) const noexcept
{
    if ( handle._id == 0u )
    {
        return nullptr;
    }

    const Slot* slot = _slots.find( handle._id - 1u );
    if ( slot == nullptr )
    {
        return nullptr;
    }

    const U32 generation = slot->_generation.load( std::memory_order_acquire );
    if ( ( generation & U8_MAX ) != handle._generation )
    {
        return nullptr;
    }

    // Acquiring a replacement also makes its generation visible. Compare the full count in case the
    // handle generation wrapped while this reader was paused.
    T* const object = slot->_object.load( std::memory_order_acquire );
    return slot->_generation.load( std::memory_order_relaxed ) == generation ? object : nullptr;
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
        LockGuard<Mutex> w_lock(_poolLock);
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
    LockGuard<Mutex> w_lock( _poolLock );
    return registerExistingUnlocked(object);
}

template<typename T, size_t N, bool allowResize>
PoolHandle ObjectPool<T, N, allowResize>::registerExistingUnlocked( T& object )
{
    if (_freeHead == NO_FREE_SLOT)
    {
        const size_t oldSize = _slots.size();
        if (!_slots.grow())
        {
            DIVIDE_UNEXPECTED_CALL();
        }
        appendFreeSlotsUnlocked(oldSize, _slots.size());
    }

    const U16 idx = _freeHead;
    Slot* slot = _slots.find(idx);
    _freeHead = slot->_nextFree;
    if (_freeHead == NO_FREE_SLOT)
    {
        _freeTail = NO_FREE_SLOT;
    }

    slot->_object.store( &object, std::memory_order_release );

    PoolHandle handle{};
    handle._id         = to_U16( idx + 1u );
    handle._generation = to_U8( slot->_generation.load( std::memory_order_relaxed ) & U8_MAX );
    return handle;
}

template<typename T, size_t N, bool allowResize>
void ObjectPool<T, N, allowResize>::unregisterExisting(const PoolHandle handle)
{
    LockGuard<Mutex> w_lock(_poolLock);
    auto ret = unregisterExistingUnlocked(handle);
    DIVIDE_UNUSED(ret);
}

template<typename T, size_t N, bool allowResize>
T* ObjectPool<T, N, allowResize>::unregisterExistingUnlocked(const PoolHandle handle)
{
    T* obj = find(handle);
    if (obj == nullptr)
    {
        DIVIDE_UNEXPECTED_CALL();
    }

    const U32 idx  = handle._id - 1u;
    Slot*     slot = _slots.find( idx );
    // Readers that see the new generation must also see the removal of the previous object.
    slot->_object.store( nullptr, std::memory_order_relaxed );
    slot->_generation.fetch_add( 1u, std::memory_order_release );
    appendFreeSlotsUnlocked( idx, idx + 1u );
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
