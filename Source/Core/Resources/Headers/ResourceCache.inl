

/*
   Copyright (c) 2018-2026 DIVIDE-Studio
   Copyright (c) 2009-2026 Ionut Cava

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
#ifndef DVD_RESOURCE_CACHE_INL_
#define DVD_RESOURCE_CACHE_INL_

#include "Core/Time/Headers/ApplicationTimer.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/RenderBackend/None/Headers/NonePlaceholderObjects.h"
#include "Platform/Video/RenderBackend/NRI/Headers/NRIPlaceholderObjects.h"
#include "Platform/Video/RenderBackend/Vulkan/Textures/Headers/vkTexture.h"
#include "Platform/Video/RenderBackend/Vulkan/Shaders/Headers/vkShaderProgram.h"
#include "Platform/Video/RenderBackend/OpenGL/Textures/Headers/glTexture.h"
#include "Platform/Video/RenderBackend/OpenGL/Shaders/Headers/glShaderProgram.h"
#include "Utility/Headers/Localization.h"

namespace Divide
{
    struct ResourcePoolBase
    {
        explicit ResourcePoolBase( RenderAPI api );

        virtual ~ResourcePoolBase();
        virtual void printResources( bool error ) = 0;
        virtual void processDeletionQueue() = 0;

       protected:
        const RenderAPI _api;
    };

    template<typename T>
    struct ResourcePool final : public ResourcePoolBase
    {
        /// Slots never move, so get() reads them without the lock. Every write needs the lock held exclusively.
        struct Slot
        {
            std::atomic<ResourcePtr<T>> _ptr{ nullptr };
            size_t                      _descriptorHash{ 0u };
            U32                         _refCount{ 0u };
            /// LIVE_BIT and a 31-bit reuse count. Only the low eight bits of the count travel in a handle.
            std::atomic<U32>            _state{ 0u };
        };

        /// Slots in the first block. Every further block is twice as large as the one before it.
        constexpr static size_t ResourcePoolSize = 512u;
        /// Covers every index a handle can hold, except for the last ones, which include the invalid index.
        constexpr static size_t MAX_BLOCKS = 15u;

        constexpr static U32 GENERATION_MASK = U8_MAX;
        constexpr static U32 LIVE_BIT        = 1u << 31u;

        [[nodiscard]] static constexpr Handle<T> MakeHandle( const U32 index, const U32 state ) noexcept
        {
            return Handle<T>{ ._generation = state & GENERATION_MASK, ._index = index };
        }

        explicit ResourcePool( RenderAPI api );

        void queueDeletion(Handle<T>& handle);
        void processDeletionQueue() override;

        /// Returns nullptr for a generation mismatch or an uncommitted resource. Never blocks.
        /// A stale handle can match again after 256 reuses of its slot.
        [[nodiscard]] ResourcePtr<T> get( Handle<T> handle ) const noexcept;

        /// The slot the handle refers to, or nullptr if the handle is stale. Needs the lock.
        [[nodiscard]] Slot* findLiveSlotLocked( Handle<T> handle ) noexcept;

        /// Calls predicate( index, slot ) for each slot until one returns true. Returns whether one did. Needs the lock.
        template<typename Predicate>
        bool findSlotLocked( Predicate&& predicate );

        Handle<T> retrieveHandleLocked( const size_t descriptorHash );

        void deallocate( Handle<T>& handle );

        [[nodiscard]] Handle<T> allocate( size_t descriptorHash );

        void commitLocked(Handle<T> handle, ResourcePtr<T> ptr);

        void printResources( bool error ) final;

        SharedMutex _lock;
        std::atomic<size_t> _liveCount{ 0u };

        void deallocateInternal( ResourcePtr<T> ptr );
        [[nodiscard]] Handle<T> allocateLocked( size_t descriptorHash );

    private:
        [[nodiscard]] static constexpr bool IsLiveGeneration( const U32 state, const U32 generation ) noexcept
        {
            return ( state & ( LIVE_BIT | GENERATION_MASK ) ) == ( LIVE_BIT | generation );
        }

        [[nodiscard]] static constexpr size_t BlockSize( const size_t block ) noexcept
        {
            return ResourcePoolSize << block;
        }

        [[nodiscard]] Slot* findSlot( U32 index ) const noexcept;
        void addBlockLocked();

    private:
        std::array<std::unique_ptr<Slot[]>, MAX_BLOCKS> _blockStorage{};
        /// Published for get() once the block's slots are built
        std::array<std::atomic<Slot*>, MAX_BLOCKS>      _blocks{};
        size_t                                          _blockCount{ 0u };
        std::atomic<size_t>                             _slotCount{ 0u };
        moodycamel::ConcurrentQueue<Handle<T>>          _deletionQueue;
    };

    template <typename T> requires std::is_base_of_v<CachedResource, T>
    using MemPool = MemoryPool<T, prevPOW2( sizeof( T ) ) * 1u << 5u>;

    template <typename T> requires std::is_base_of_v<CachedResource, T>
    MemPool<T>& GetMemPool()
    {
        static MemPool<T> s_memPool;
        return s_memPool;
    }

    template <typename T> requires std::is_base_of_v<CachedResource, T>
    ResourcePool<T>& GetPool( const RenderAPI api)
    {
        static ResourcePool<T> s_pool(api);

        return s_pool;
    }

    template<typename T>
    void ResourcePool<T>::queueDeletion( Handle<T>& handle )
    {
        if ( handle != INVALID_HANDLE<T> )
        {
            _deletionQueue.enqueue(handle);
            ResourceCache::s_deletionQueueDirty.store(true, std::memory_order_release);
            handle = INVALID_HANDLE<T>;
        }
    }

    template<typename T>
    void ResourcePool<T>::processDeletionQueue()
    {
        Handle<T> handle{};
        while (_deletionQueue.try_dequeue( handle ))
        {
            deallocate( handle );
        }
    }

    template<typename T>
    void ResourcePool<T>::printResources( const bool error )
    {
        // Skip the O(capacity) walk when nothing is live. Also keep console I/O
        // off the pool lock: errorfn flushes, and flushing a large backlog under
        // the shared lock stalled WarScene shutdown for tens of seconds.
        if ( _liveCount.load( std::memory_order_acquire ) == 0u )
        {
            Console::printfn( "Shutdown: leak-scan skipped (live=0, capacity={})",
                              to_U32( _slotCount.load( std::memory_order_relaxed ) ) );
            return;
        }

        size_t live = 0u;
        Str<32> typeName = "unknown";
        D64 lockMs = 0.0;
        D64 iterMs = 0.0;
        size_t poolSize = 0u;
        {
            const D64 lockStartMs = Time::App::ElapsedMilliseconds();
            SharedLock<SharedMutex> r_lock( _lock );
            lockMs = Time::App::ElapsedMilliseconds() - lockStartMs;
            poolSize = _slotCount.load( std::memory_order_relaxed );
            const D64 iterStartMs = Time::App::ElapsedMilliseconds();
            findSlotLocked( [&live, &typeName]( [[maybe_unused]] const U32 index, const Slot& slot )
            {
                if ( ( slot._state.load( std::memory_order_relaxed ) & LIVE_BIT ) != 0u )
                {
                    const ResourcePtr<T> ptr = slot._ptr.load( std::memory_order_relaxed );
                    DIVIDE_ASSERT( ptr != nullptr );
                    ++live;
                    if ( live == 1u )
                    {
                        typeName = ptr->typeName();
                    }
                }
                return false;
            } );
            iterMs = Time::App::ElapsedMilliseconds() - iterStartMs;
        }

        if ( live == 0u )
        {
            Console::printfn( "Shutdown: leak-scan skipped (live=0, capacity={})",
                              to_U32( poolSize ) );
            return;
        }

        // INFO only: ERROR/WARN flush the console queue. A single errorfn here
        // was spending ~15s draining the session backlog during WarScene smoke
        // shutdown. Engine-owned textures/shaders still alive until platform
        // terminate are expected at this point; do not treat them as FATAL noise.
        if ( error )
        {
            Console::printfn( "Shutdown: {} live {} resource(s) remain before platform terminate (capacity={} lock={:.1f}ms iter={:.1f}ms)",
                              to_U32( live ),
                              typeName.c_str(),
                              to_U32( poolSize ),
                              lockMs,
                              iterMs );
        }
        else
        {
            Console::printfn( LOCALE_STR( "RESOURCE_CACHE_POOL_TYPE" ), typeName.c_str() );
            Console::printfn( "Shutdown: leak-scan capacity={} live={} lock={:.1f}ms iter={:.1f}ms",
                              to_U32( poolSize ),
                              to_U32( live ),
                              lockMs,
                              iterMs );
        }
    }

    template<typename T>
    typename ResourcePool<T>::Slot* ResourcePool<T>::findSlot( const U32 index ) const noexcept
    {
        const size_t block = std::bit_width( index / ResourcePoolSize + 1u ) - 1u;
        if ( block >= MAX_BLOCKS ) [[unlikely]]
        {
            return nullptr;
        }

        Slot* slots = _blocks[block].load( std::memory_order_acquire );
        // The blocks before this one hold BlockSize( block ) - ResourcePoolSize slots
        return slots == nullptr ? nullptr : &slots[index - ( BlockSize( block ) - ResourcePoolSize )];
    }

    template<typename T>
    ResourcePtr<T> ResourcePool<T>::get( const Handle<T> handle ) const noexcept
    {
        const Slot* slot = findSlot( handle._index );
        if ( slot == nullptr )
        {
            return nullptr;
        }

        const U32 state = slot->_state.load( std::memory_order_acquire );
        if ( !IsLiveGeneration( state, handle._generation ) )
        {
            return nullptr;
        }

        const ResourcePtr<T> ptr = slot->_ptr.load( std::memory_order_acquire );
        // Acquiring a newer pointer also makes its slot state visible. Compare the full count in case the
        // handle generation wrapped while this reader was paused.
        return slot->_state.load( std::memory_order_relaxed ) == state ? ptr : nullptr;
    }

    template<typename T>
    typename ResourcePool<T>::Slot* ResourcePool<T>::findLiveSlotLocked( const Handle<T> handle ) noexcept
    {
        Slot*      slot   = findSlot( handle._index );
        const bool isLive = slot != nullptr &&
                            IsLiveGeneration( slot->_state.load( std::memory_order_relaxed ), handle._generation );
        return isLive ? slot : nullptr;
    }

    template<typename T>
    template<typename Predicate>
    bool ResourcePool<T>::findSlotLocked( Predicate&& predicate )
    {
        U32 index = 0u;
        for ( size_t block = 0u; block < _blockCount; ++block )
        {
            Slot* slots = _blockStorage[block].get();
            for ( size_t i = 0u; i < BlockSize( block ); ++i, ++index )
            {
                if ( predicate( index, slots[i] ) )
                {
                    return true;
                }
            }
        }

        return false;
    }

    template<typename T>
    ResourcePool<T>::ResourcePool(const RenderAPI api)
        : ResourcePoolBase(api)
    {
        addBlockLocked();
        // Publish only a fully constructed pool: the main thread walks the registry in OnFrameStart while loader threads create pools
        ResourceCache::RegisterPool( this );
    }

    template<typename T>
    void ResourcePool<T>::addBlockLocked()
    {
        if ( _blockCount == MAX_BLOCKS ) [[unlikely]]
        {
            DIVIDE_UNEXPECTED_CALL_MSG( "ResourcePool: no handle indices left!" );
        }

        _blockStorage[_blockCount] = std::make_unique<Slot[]>( BlockSize( _blockCount ) );
        _blocks[_blockCount].store( _blockStorage[_blockCount].get(), std::memory_order_release );
        _slotCount.fetch_add( BlockSize( _blockCount ), std::memory_order_relaxed );
        ++_blockCount;
    }

    template<typename T>
    Handle<T> ResourcePool<T>::allocateLocked( const size_t descriptorHash )
    {
        Handle<T> handleOut = INVALID_HANDLE<T>;
        const auto claimFreeSlot = [&handleOut, descriptorHash]( const U32 index, Slot& slot )
        {
            const U32 state = slot._state.load( std::memory_order_relaxed );
            if ( ( state & LIVE_BIT ) != 0u )
            {
                return false;
            }

            slot._descriptorHash = descriptorHash;
            slot._refCount       = 1u;
            slot._state.store( state | LIVE_BIT, std::memory_order_release );
            handleOut = MakeHandle( index, state );
            return true;
        };

        while ( !findSlotLocked( claimFreeSlot ) )
        {
            addBlockLocked();
        }

        _liveCount.fetch_add( 1u, std::memory_order_relaxed );
        return handleOut;
    }

    template<typename T>
    Handle<T> ResourcePool<T>::allocate( const size_t descriptorHash )
    {
        LockGuard<SharedMutex> lock( _lock );
        return allocateLocked( descriptorHash );
    }

    template <typename T>
    void ResourcePool<T>::deallocateInternal( ResourcePtr<T> ptr )
    {
        GetMemPool<T>().deleteElement( ptr );
    }

    template<>
    inline void ResourcePool<Texture>::deallocateInternal( ResourcePtr<Texture> ptr )
    {
        switch ( _api )
        {
            case RenderAPI::NRI_Vulkan:
            case RenderAPI::NRI_D3D12:
            case RenderAPI::NRI_D3D11:
            case RenderAPI::NRI_None: GetMemPool<nriTexture>().deleteElement( static_cast<ResourcePtr<nriTexture>>( ptr ) ); break;
            case RenderAPI::None:     GetMemPool<noTexture>().deleteElement( static_cast<ResourcePtr<noTexture>>( ptr ) ); break;
            case RenderAPI::OpenGL:   GetMemPool<glTexture>().deleteElement( static_cast<ResourcePtr<glTexture>>( ptr ) ); break;
            case RenderAPI::Vulkan:   GetMemPool<vkTexture>().deleteElement( static_cast<ResourcePtr<vkTexture>>( ptr ) ); break;

            case RenderAPI::COUNT:
            default:                  DIVIDE_UNEXPECTED_CALL();
        }
    }

    template<>
    inline void ResourcePool<ShaderProgram>::deallocateInternal( ResourcePtr<ShaderProgram> ptr )
    {
        switch ( _api )
        {
            case RenderAPI::NRI_Vulkan:
            case RenderAPI::NRI_D3D12:
            case RenderAPI::NRI_D3D11:
            case RenderAPI::NRI_None: GetMemPool<nriShaderProgram>().deleteElement(static_cast<ResourcePtr<nriShaderProgram>>(ptr)); break;
            case RenderAPI::None:     GetMemPool<noShaderProgram>().deleteElement( static_cast<ResourcePtr<noShaderProgram>>( ptr) ); break;
            case RenderAPI::OpenGL:   GetMemPool<glShaderProgram>().deleteElement( static_cast<ResourcePtr<glShaderProgram>>( ptr) ); break;
            case RenderAPI::Vulkan:   GetMemPool<vkShaderProgram>().deleteElement( static_cast<ResourcePtr<vkShaderProgram>>( ptr) ); break;
            case RenderAPI::COUNT:
            default:                  DIVIDE_UNEXPECTED_CALL();
        }
    }

    template <typename T>
    void ResourcePool<T>::deallocate( Handle<T>& handle )
    {
        if ( handle == INVALID_HANDLE<T> )
        {
            Console::errorfn( LOCALE_STR( "ERROR_RESOURCE_CACHE_UNKNOWN_RESOURCE" ) );
            return;
        }

        ResourcePtr<T> ptr = nullptr;
        size_t descriptorHash = 0u;

        {
            LockGuard<SharedMutex> w_lock( _lock );
            Slot* slot = findLiveSlotLocked( handle );
            if ( slot == nullptr )
            {
                // Already free
                return;
            }

            if ( --slot->_refCount == 0u )
            {
                ptr            = slot->_ptr.load( std::memory_order_relaxed );
                descriptorHash = slot->_descriptorHash;

                // Retire the handle before the pointer goes, so get() can't pair this generation with a later resource
                const U32 state = slot->_state.load( std::memory_order_relaxed );
                slot->_state.store( ( state + 1u ) & ~LIVE_BIT, std::memory_order_release );
                slot->_ptr.store( nullptr, std::memory_order_release );
                slot->_descriptorHash = 0u;
                _liveCount.fetch_sub( 1u, std::memory_order_relaxed );
            }
            else if constexpr ( Config::Build::IS_DEBUG_BUILD )
            {
                // Intermediate decrements flood console I/O during mass scene
                // unload (10k+ lines on WarScene) and were logged under the pool
                // write lock, stalling Release smoke past the 60s shutdown window.
                Console::printfn( LOCALE_STR( "RESOURCE_CACHE_REM_RES_DEC" ), slot->_ptr.load( std::memory_order_relaxed )->resourceName().c_str(), slot->_refCount );
            }
        }
        handle = INVALID_HANDLE<T>;

        if ( ptr != nullptr )
        {
            if constexpr ( Config::Build::IS_DEBUG_BUILD )
            {
                Console::printfn( LOCALE_STR( "RESOURCE_CACHE_REM_RES" ), ptr->resourceName().c_str(), descriptorHash );
            }

            if ( ptr->getState() == ResourceState::RES_LOADED)
            {
                ptr->setState(ResourceState::RES_UNLOADING);
                if (ptr->unload())
                {
                    ptr->setState(ResourceState::RES_CREATED);
                }
                else
                {
                    ptr->setState(ResourceState::RES_UNKNOWN);
                    Console::errorfn( LOCALE_STR( "ERROR_RESOURCE_REM" ), ptr->resourceName().c_str(), ptr->getGUID() );
                }
            }

            deallocateInternal( ptr );
        }
    }

    template<typename T>
    Handle<T> ResourcePool<T>::retrieveHandleLocked( const size_t descriptorHash )
    {
        Handle<T> ret = INVALID_HANDLE<T>;
        findSlotLocked( [&ret, descriptorHash]( const U32 index, Slot& slot )
        {
            const U32 state = slot._state.load( std::memory_order_relaxed );
            if ( ( state & LIVE_BIT ) == 0u || slot._descriptorHash != descriptorHash )
            {
                return false;
            }

            ++slot._refCount;
            ret = MakeHandle( index, state );

            if constexpr ( Config::Build::IS_DEBUG_BUILD )
            {
                Console::printfn( LOCALE_STR( "RESOURCE_CACHE_GET_RES_INC" ), slot._ptr.load( std::memory_order_relaxed )->resourceName(), slot._refCount );
            }
            return true;
        } );

        return ret;
    }

    template <typename T>
    void ResourcePool<T>::commitLocked( const Handle<T> handle, ResourcePtr<T> ptr )
    {
        Slot* slot = findLiveSlotLocked( handle );
        if ( DIVIDE_ASSERT( slot != nullptr ) )
        {
            slot->_ptr.store( ptr, std::memory_order_release );
        }
    }

    template <typename T> requires std::is_base_of_v<CachedResource, T>
    [[nodiscard]] Handle<T> ResourceCache::RetrieveFromCache( const Handle<T> handle )
    {
        if ( handle != INVALID_HANDLE<T>)
        {
            ResourcePool<T>& pool = GetPool<T>( s_renderAPI );
            LockGuard<SharedMutex> w_lock( pool._lock );
            if ( typename ResourcePool<T>::Slot* slot = pool.findLiveSlotLocked( handle ); slot != nullptr )
            {
                ++slot->_refCount;
                if constexpr ( Config::Build::IS_DEBUG_BUILD )
                {
                    Console::printfn( LOCALE_STR( "RESOURCE_CACHE_GET_RES_INC" ), slot->_ptr.load( std::memory_order_relaxed )->resourceName(), slot->_refCount );
                }
            }
        }

        return handle;
    }

    template <typename T> requires std::is_base_of_v<CachedResource, T>
    Handle<T> ResourceCache::RetainResource( const T* resource )
    {
        if ( resource == nullptr )
        {
            return INVALID_HANDLE<T>;
        }

        ResourcePool<T>& pool = GetPool<T>( s_renderAPI );
        LockGuard<SharedMutex> w_lock( pool._lock );
        Handle<T> handle = INVALID_HANDLE<T>;
        pool.findSlotLocked( [&handle, resource]( const U32 index, typename ResourcePool<T>::Slot& slot )
        {
            const U32 state = slot._state.load( std::memory_order_relaxed );
            if ( ( state & ResourcePool<T>::LIVE_BIT ) == 0u || slot._ptr.load( std::memory_order_relaxed ) != resource )
            {
                return false;
            }

            ++slot._refCount;
            handle = ResourcePool<T>::MakeHandle( index, state );
            return true;
        } );

        return handle;
    }

    template <typename T> requires std::is_base_of_v<CachedResource, T>
    Handle<T> ResourceCache::RetrieveOrAllocateHandle( const size_t descriptorHash, bool& wasInCache )
    {
        ResourcePool<T>& pool = GetPool<T>(s_renderAPI);
        LockGuard<SharedMutex> w_lock( pool._lock );
        const Handle<T> ret = pool.retrieveHandleLocked( descriptorHash );
        if ( ret != INVALID_HANDLE<T> )
        {
            wasInCache = true;
            return MOV(ret);
        }

        // Cache miss. Allocate new resource
        return pool.allocateLocked(descriptorHash);
    }


    template <typename T> requires std::is_base_of_v<CachedResource, T>
    T* ResourceCache::Get( const Handle<T> handle )
    {
        if ( handle == INVALID_HANDLE<T> ) [[unlikely]]
        {
            return nullptr;
        }

        return GetPool<T>( s_renderAPI ).get( handle );
    }

    template <typename T> requires std::is_base_of_v<CachedResource, T>
    ResourceSnapshot ResourceCache::Inspect( const Handle<T> handle )
    {
        if ( handle != INVALID_HANDLE<T> ) [[likely]]
        {
            ResourcePool<T>& pool = GetPool<T>( s_renderAPI );
            SharedLock<SharedMutex> r_lock( pool._lock );
            // Holding the lock keeps the resource alive while it is read
            const T* resource = pool.get( handle );
            if ( resource != nullptr )
            {
                return { resource->getState(), resource->getGUID() };
            }
        }

        return {};
    }

    template <typename T> requires std::is_base_of_v<CachedResource, T>
    void ResourceCache::Destroy( Handle<T>& handle, const bool immediate )
    {
        if ( handle == INVALID_HANDLE<T> ) [[unlikely]]
        {
            //Perfectly valid operation (e.g. material texture slots). Easier to check here instead of every single DestroyResourceCall.
            NOP();
            return;
        }

        if ( immediate || !s_enabled ) [[unlikely]]
        {
            GetPool<T>( s_renderAPI ).deallocate( handle );
        }
        else
        {
            GetPool<T>( s_renderAPI ).queueDeletion( handle );
        }
        
    }

    template<typename T> requires std::is_base_of_v<Resource, T>
    ResourcePtr<T> ResourceCache::AllocateInternal( const ResourceDescriptor<T>& descriptor )
    {
        return GetMemPool<T>().newElement( descriptor );
    }

    template<>
    inline ResourcePtr<ShaderProgram> ResourceCache::AllocateInternal<ShaderProgram>( const ResourceDescriptor<ShaderProgram>& descriptor )
    {
        switch ( s_renderAPI )
        {
            case RenderAPI::NRI_Vulkan:
            case RenderAPI::NRI_D3D12:
            case RenderAPI::NRI_D3D11:
            case RenderAPI::NRI_None: return GetMemPool<nriShaderProgram>().newElement(*s_context, descriptor);
            case RenderAPI::None:     return GetMemPool<noShaderProgram>().newElement( *s_context, descriptor );
            case RenderAPI::OpenGL:   return GetMemPool<glShaderProgram>().newElement( *s_context, descriptor );
            case RenderAPI::Vulkan:   return GetMemPool<vkShaderProgram>().newElement( *s_context, descriptor );
            case RenderAPI::COUNT:
            default:                  DIVIDE_UNEXPECTED_CALL();
        }
    }

    template<>
    inline ResourcePtr<Texture> ResourceCache::AllocateInternal<Texture>( const ResourceDescriptor<Texture>& descriptor )
    {
        switch ( s_renderAPI )
        {
            case RenderAPI::NRI_Vulkan:
            case RenderAPI::NRI_D3D12:
            case RenderAPI::NRI_D3D11:
            case RenderAPI::NRI_None: return GetMemPool<nriTexture>().newElement(*s_context, descriptor);
            case RenderAPI::None:     return GetMemPool<noTexture>().newElement( *s_context, descriptor );
            case RenderAPI::OpenGL:   return GetMemPool<glTexture>().newElement( *s_context, descriptor );
            case RenderAPI::Vulkan:   return GetMemPool<vkTexture>().newElement( *s_context, descriptor );
            case RenderAPI::COUNT:
            default:                  DIVIDE_UNEXPECTED_CALL();
        }
    }

    template<typename T> requires std::is_base_of_v<Resource, T>
    ResourcePtr<T> ResourceCache::AllocateAndCommit( const Handle<T> handle, const ResourceDescriptor<T>& descriptor )
    {
        ResourcePool<T>& pool = GetPool<T>( s_renderAPI );

        LockGuard<SharedMutex> lock( pool._lock );
        ResourcePtr<T> ptr = AllocateInternal<T>( descriptor );
        if ( ptr != nullptr )
        {
            pool.commitLocked( handle, ptr );
        }

        return ptr;
    }

    template<typename T> requires std::is_base_of_v<Resource, T>
    void ResourceCache::Build( ResourcePtr<T> ptr, const ResourceDescriptor<T>& descriptor )
    {
        Time::ProfileTimer loadTimer{};

        loadTimer.start();
        if ( ptr != nullptr )
        {
            ptr->setState( ResourceState::RES_LOADING );

            if ( ptr->load( *s_context ) ) [[likely]]
            {
                ptr->setState( ResourceState::RES_THREAD_LOADED );
            }
            else
            {
                ptr->setState( ResourceState::RES_THREAD_LOAD_FAILED);
            }
        }
        loadTimer.stop();
        const F32 durationMS = Time::MicrosecondsToMilliseconds<F32>( loadTimer.get() );

        if ( ptr != nullptr && ptr->getState() == ResourceState::RES_THREAD_LOADED ) [[likely]]
        {
            Console::printfn( LOCALE_STR( "RESOURCE_CACHE_BUILD" ),
                              descriptor.resourceName(),
                              ptr->typeName(),
                              ptr->getGUID(),
                              descriptor.getHash(),
                              durationMS );
        }
        else
        {
            Console::errorfn( LOCALE_STR( "RESOURCE_CACHE_BUILD_FAILED" ),
                              descriptor.resourceName(),
                              durationMS );
        }
    }

    template<typename T> requires std::is_base_of_v<Resource, T>
    ResourcePtr<T> ResourceCache::Allocate( const Handle<T> handle, const ResourceDescriptor<T>& descriptor, const size_t descriptorHash )
    {
        Time::ProfileTimer loadTimer{};
        loadTimer.start();
        ResourcePtr<T> ptr = AllocateAndCommit<T>( handle, descriptor );
        loadTimer.stop();
        const F32 durationMS = Time::MicrosecondsToMilliseconds<F32>( loadTimer.get() );

        if ( ptr != nullptr ) [[likely]]
        {
            Console::printfn( LOCALE_STR( "RESOURCE_CACHE_ALLOCATE" ),
                              descriptor.resourceName(),
                              ptr->typeName(),
                              ptr->getGUID(),
                              descriptorHash,
                              durationMS );
        }
        else
        {
            Console::errorfn( LOCALE_STR("RESOURCE_CACHE_ALLOCATE_FAILED"),
                              descriptor.resourceName(),
                              durationMS );
        }

        return ptr;
    }

    template <typename T> requires std::is_base_of_v<CachedResource, T>
    Handle<T> ResourceCache::LoadResource( const ResourceDescriptor<T>& descriptor, bool& wasInCache, std::atomic_uint* taskCounter )
    {
        DIVIDE_ASSERT(s_enabled);

        if (taskCounter != nullptr)
        {
            taskCounter->fetch_add( 1u );
        }

        // The loading process may change the resource descriptor so always use the user-specified descriptor hash for lookup!
        const size_t loadingHash = descriptor.getHash();

        // If two threads are trying to load the same resource at the same time, by the time one of them adds the resource to the cache, it's too late
        // So check if the hash is currently in the "processing" list, and if it is, just busy-spin until done
        // Once done, lock the hash for ourselves
        ResourceLoadLock res_lock( loadingHash, *s_context );
        /// Check cache first to avoid loading the same resource twice (or if we have stale, expired pointers in there)

        Handle<T> ret = RetrieveOrAllocateHandle<T>( loadingHash, wasInCache );
        if ( wasInCache )
        {
            if (taskCounter != nullptr)
            {
                taskCounter->fetch_sub( 1u );
            }
            return MOV(ret);
        }

        Console::printfn( LOCALE_STR( "RESOURCE_CACHE_GET_RES" ), descriptor.resourceName().c_str(), loadingHash );

        ResourcePtr<T> ptr = ResourceCache::Allocate<T>(ret, descriptor, loadingHash);

        if ( ptr != nullptr )
        {
            s_context->taskPool(TaskPoolType::ASSET_LOADER).enqueue(
                *CreateTask([ptr, descriptor]( const Task& )
                            {
                                // A stolen Parallel_For partition could wait for this same resource
                                TaskPool::PushParallelForHelperBlock();
                                ResourceCache::Build<T>( ptr, descriptor );
                                TaskPool::PopParallelForHelperBlock();
                            }),
                            descriptor.waitForReady() ? TaskPriority::REALTIME : TaskPriority::HIGH,
                            [ptr, ret, taskCounter, resName = descriptor.resourceName()]()
                            {
                                DIVIDE_ASSERT(ret != INVALID_HANDLE<T>);

                                if ( ptr->getState() == ResourceState::RES_THREAD_LOADED) [[likely]]
                                {
                                    if (ptr->postLoad())
                                    {
                                        ptr->setState( ResourceState::RES_LOADED );
                                    }
                                    else
                                    {
                                        ptr->setState(ResourceState::RES_LOAD_FAILED);
                                    }
                                }

                                if ( ptr->getState() != ResourceState::RES_LOADED)
                                {
                                    Console::printfn( LOCALE_STR( "ERROR_RESOURCE_CACHE_LOAD_RES_NAME" ), resName.c_str() );
                                    Handle<T> retCpy = ret;
                                    GetPool<T>(s_renderAPI).deallocate( retCpy );
                                }

                                if (taskCounter != nullptr)
                                {
                                    taskCounter->fetch_sub( 1u );
                                }
                            }
                );
        }
        else
        {
            GetPool<T>(s_renderAPI).deallocate( ret );
            if (taskCounter != nullptr)
            {
                taskCounter->fetch_sub( 1u );
            }
        }

        return MOV(ret);
    }

} //namespace Divide

#endif //DVD_RESOURCE_CACHE_INL_
