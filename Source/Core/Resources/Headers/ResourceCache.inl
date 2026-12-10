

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
        struct Entry
        {
            ResourcePtr<T> _ptr{ nullptr };
            size_t _descriptorHash{ 0u };
            U32    _refCount{ 0u };
        };

        constexpr static size_t ResourcePoolSize = 512u;

        explicit ResourcePool( RenderAPI api );

        void resize( size_t size);

        void queueDeletion(Handle<T>& handle);
        void processDeletionQueue() override;

        [[nodiscard]] ResourcePtr<T> get( Handle<T> handle );
        
        Handle<T> retrieveHandleLocked( const size_t descriptorHash );

        void deallocate( Handle<T>& handle );

        [[nodiscard]] Handle<T> allocate( size_t descriptorHash );

        void commitLocked(Handle<T> handle, ResourcePtr<T> ptr);

        void printResources( bool error ) final;

        SharedMutex _lock;
        std::atomic<U64> _mutationVersion{ 1u };
        std::atomic<size_t> _liveCount{ 0u };
        fixed_vector<std::pair<bool, U8>, ResourcePoolSize, true> _freeList;
        fixed_vector<Entry, ResourcePoolSize, true> _resPool;

        void deallocateInternal( ResourcePtr<T> ptr );
        [[nodiscard]] Handle<T> allocateLocked( size_t descriptorHash );

    private:
        moodycamel::ConcurrentQueue<Handle<T>> _deletionQueue;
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
                              to_U32( _freeList.size() ) );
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
            poolSize = _freeList.size();
            const D64 iterStartMs = Time::App::ElapsedMilliseconds();
            for ( size_t i = 0u; i < poolSize; ++i )
            {
                if ( !_freeList[i].first )
                {
                    DIVIDE_ASSERT( _resPool[i]._ptr != nullptr );
                    ++live;
                    if ( live == 1u )
                    {
                        typeName = _resPool[i]._ptr->typeName();
                    }
                }
            }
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
    ResourcePtr<T> ResourcePool<T>::get( const Handle<T> handle )
    {
        DIVIDE_ASSERT(handle != INVALID_HANDLE<T>);

        SharedLock<SharedMutex> r_lock( _lock );
        DIVIDE_ASSERT( _freeList[handle._index].second == handle._generation );
        
        return _resPool[handle._index]._ptr;
    }

    template<typename T>
    ResourcePool<T>::ResourcePool(const RenderAPI api)
        : ResourcePoolBase(api)
    {
        resize( ResourcePoolSize );
        // Publish only a fully constructed pool: the main thread walks the registry in OnFrameStart while loader threads create pools
        ResourceCache::RegisterPool( this );
    }

    template<typename T>
    void ResourcePool<T>::resize( const size_t size )
    {
        _freeList.resize( size, std::make_pair( true, 0u ) );
        _resPool.resize( size, {} );
        _mutationVersion.fetch_add( 1u, std::memory_order_release );
    }

    template<typename T>
    Handle<T> ResourcePool<T>::allocateLocked( const size_t descriptorHash )
    {
        Handle<T> handleOut = {};
        for ( auto& it : _freeList )
        {
            if ( it.first )
            {
                it.first = false;
                handleOut._generation = it.second;
                Entry& entry = _resPool[handleOut._index];
                entry._descriptorHash = descriptorHash;
                entry._refCount = 1u;
                _liveCount.fetch_add( 1u, std::memory_order_relaxed );
                _mutationVersion.fetch_add( 1u, std::memory_order_release );

                return MOV(handleOut);
            }

            ++handleOut._index;
        }

        resize( _freeList.size() + ResourcePoolSize );

        return allocateLocked(descriptorHash);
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
            if ( _freeList[handle._index].second != handle._generation )
            {
                // Already free
                return;
            }

            Entry& entry = _resPool[handle._index];
            if ( --entry._refCount == 0u)
            {
                ptr = entry._ptr;
                descriptorHash = entry._descriptorHash;

                entry = {};
                ++_freeList[handle._index].second;
                _freeList[handle._index].first = true;
                _liveCount.fetch_sub( 1u, std::memory_order_relaxed );
                _mutationVersion.fetch_add( 1u, std::memory_order_release );
            }
            else if constexpr ( Config::Build::IS_DEBUG_BUILD )
            {
                // Intermediate decrements flood console I/O during mass scene
                // unload (10k+ lines on WarScene) and were logged under the pool
                // write lock, stalling Release smoke past the 60s shutdown window.
                Console::printfn( LOCALE_STR( "RESOURCE_CACHE_REM_RES_DEC" ), entry._ptr->resourceName().c_str(), entry._refCount );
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
        Handle<T> ret{};
        for ( const auto&[free, generation] : _freeList )
        {
            if ( !free )
            {
                Entry& entry = _resPool[ret._index];

                if ( entry._descriptorHash == descriptorHash )
                {
                    ret._generation = generation;
                    ++entry._refCount;

                    if constexpr ( Config::Build::IS_DEBUG_BUILD )
                    {
                        Console::printfn( LOCALE_STR( "RESOURCE_CACHE_GET_RES_INC" ), entry._ptr->resourceName(), entry._refCount );
                    }
                    return MOV(ret);
                }
            }
            ++ret._index;
        }

        return INVALID_HANDLE<T>;
    }

    template <typename T>
    void ResourcePool<T>::commitLocked( const Handle<T> handle, ResourcePtr<T> ptr )
    {
        _resPool[handle._index]._ptr = ptr;
        _mutationVersion.fetch_add( 1u, std::memory_order_release );
    }

    template <typename T> requires std::is_base_of_v<CachedResource, T>
    [[nodiscard]] Handle<T> ResourceCache::RetrieveFromCache( const Handle<T> handle )
    {
        if ( handle != INVALID_HANDLE<T>)
        {
            ResourcePool<T>& pool = GetPool<T>( s_renderAPI );
            LockGuard<SharedMutex> w_lock( pool._lock );
            if ( pool._freeList[handle._index].second == handle._generation )
            {
                auto& entry = pool._resPool[handle._index];
                ++entry._refCount;
                if constexpr ( Config::Build::IS_DEBUG_BUILD )
                {
                    Console::printfn( LOCALE_STR( "RESOURCE_CACHE_GET_RES_INC" ), entry._ptr->resourceName(), entry._refCount );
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
        Handle<T> handle{};
        for ( const auto& [free, generation] : pool._freeList )
        {
            if ( !free && pool._resPool[handle._index]._ptr == resource )
            {
                handle._generation = generation;
                ++pool._resPool[handle._index]._refCount;
                return handle;
            }
            ++handle._index;
        }

        handle = INVALID_HANDLE<T>;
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

        ResourcePool<T>& pool = GetPool<T>( s_renderAPI );

        struct GetCacheEntry
        {
            Handle<T> _handle = INVALID_HANDLE<T>;
            T* _ptr = nullptr;
            U64 _mutationVersion = U64_MAX;
        };

        thread_local GetCacheEntry s_cache;

        const U64 currentMutationVersion = pool._mutationVersion.load( std::memory_order_acquire );
        if ( s_cache._handle == handle && s_cache._mutationVersion == currentMutationVersion ) [[likely]]
        {
            return s_cache._ptr;
        }

        T* ptr = nullptr;
        {
            SharedLock<SharedMutex> r_lock( pool._lock );
            if ( handle._index < pool._freeList.size() &&
                 !pool._freeList[handle._index].first &&
                  pool._freeList[handle._index].second == handle._generation )
            {
                ptr = pool._resPool[handle._index]._ptr;
            }
        }

        s_cache._handle = handle;
        s_cache._ptr = ptr;
        s_cache._mutationVersion = pool._mutationVersion.load( std::memory_order_relaxed );

        return ptr;
    }

    template <typename T> requires std::is_base_of_v<CachedResource, T>
    ResourceSnapshot ResourceCache::Inspect( const Handle<T> handle )
    {
        if ( handle != INVALID_HANDLE<T> ) [[likely]]
        {
            ResourcePool<T>& pool = GetPool<T>( s_renderAPI );
            SharedLock<SharedMutex> r_lock( pool._lock );
            if ( handle._index < pool._freeList.size() &&
                 !pool._freeList[handle._index].first &&
                 pool._freeList[handle._index].second == handle._generation )
            {
                const T* resource = pool._resPool[handle._index]._ptr;
                if ( resource != nullptr )
                {
                    return { resource->getState(), resource->getGUID() };
                }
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
                                ResourceCache::Build<T>( ptr, descriptor );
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
