// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/ResourceCache.h"

#include "Utility/Headers/Localization.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Time/Headers/ApplicationTimer.h"

#include "Platform/Headers/PlatformRuntime.h"

namespace Divide {

namespace
{
    thread_local fixed_vector<size_t, 8, true> g_ownedLoadHashes;
}

SharedMutex ResourceLoadLock::s_hashLock;
fixed_vector<size_t, 64, true> ResourceLoadLock::s_loadingHashes;

Mutex ResourceCache::s_poolLock;
vector<ResourcePoolBase*> ResourceCache::s_resourcePools;

ResourceLoadLock::ResourceLoadLock(const size_t hash, PlatformContext& context)
    : _loadingHash(hash)
{
    if ( eastl::find( g_ownedLoadHashes.cbegin(), g_ownedLoadHashes.cend(), _loadingHash ) != g_ownedLoadHashes.cend() )
    {
        DIVIDE_UNEXPECTED_CALL_MSG( "ResourceLoadLock: a task stolen during a wait requested a resource this thread is already loading" );
    }

    while (!SetLoading(_loadingHash))
    {
        if ( Runtime::isMainThread() )
        {
            PlatformContextIdleCall();
        }
        else if ( !context.taskPool( TaskPoolType::ASSET_LOADER ).threadWaiting() )
        {
            std::this_thread::yield();
        }
    }

    // The lock is not reentrant: a stolen Parallel_For partition, such as another scene root child, could ask for this hash and spin forever
    TaskPool::PushParallelForHelperBlock();
    g_ownedLoadHashes.push_back( _loadingHash );
}

ResourceLoadLock::~ResourceLoadLock()
{
    DIVIDE_ASSERT( !g_ownedLoadHashes.empty() && g_ownedLoadHashes.back() == _loadingHash );
    g_ownedLoadHashes.pop_back();
    TaskPool::PopParallelForHelperBlock();
    DIVIDE_EXPECTED_CALL_MSG( SetLoadingFinished(_loadingHash),  "ResourceLoadLock failed to remove a resource lock!" );
}

bool ResourceLoadLock::SetLoading(const size_t hash)
{
    {
        SharedLock<SharedMutex> r_lock( s_hashLock );
        if ( eastl::find( s_loadingHashes.cbegin(), s_loadingHashes.cend(), hash ) != s_loadingHashes.cend() )
        {
            return false;
        }
    }

    LockGuard<SharedMutex> w_lock(s_hashLock);
    if ( eastl::find( s_loadingHashes.cbegin(), s_loadingHashes.cend(), hash ) != s_loadingHashes.cend() )
    {
        return false;
    }

    s_loadingHashes.push_back( hash );
    return true;
}

bool ResourceLoadLock::SetLoadingFinished(const size_t hash)
{
    LockGuard<SharedMutex> w_lock(s_hashLock);
    const auto it = eastl::find( s_loadingHashes.begin(), s_loadingHashes.end(), hash );
    if ( it == s_loadingHashes.end() )
    {
        return false;
    }

    s_loadingHashes.erase_unsorted( it );
    return true;
}

PlatformContext* ResourceCache::s_context = nullptr;
RenderAPI ResourceCache::s_renderAPI = RenderAPI::COUNT;
bool ResourceCache::s_enabled = false;
std::atomic_bool ResourceCache::s_deletionQueueDirty{ false };

ResourcePoolBase::ResourcePoolBase(const RenderAPI api)
   : _api(api)
{
    ResourceCache::RegisterPool( this );
}

ResourcePoolBase::~ResourcePoolBase()
{
}

void ResourceCache::RegisterPool( ResourcePoolBase* pool )
{
    LockGuard<Mutex> w_lock( s_poolLock );
    s_resourcePools.push_back( pool );
}

void ResourceCache::Init( RenderAPI renderAPI, PlatformContext& context)
{
    s_context = &context;
    s_renderAPI = renderAPI;
    s_enabled = true;
}

void ResourceCache::Stop()
{
    s_enabled = false;
    Console::printfn(LOCALE_STR("STOP_RESOURCE_CACHE"));

    for ( ResourcePoolBase* pool : s_resourcePools)
    {
        pool->processDeletionQueue();
    }
}

void ResourceCache::PrintLeakedResources()
{
    // Drain once up front so pool summaries are not charged for the session backlog.
    const D64 preFlushStartMs = Time::App::ElapsedMilliseconds();
    Console::Flush();
    const D64 preFlushMs = Time::App::ElapsedMilliseconds() - preFlushStartMs;

    const D64 scanStartMs = Time::App::ElapsedMilliseconds();
    for ( ResourcePoolBase* pool : s_resourcePools )
    {
        pool->printResources( true );
    }
    const D64 scanMs = Time::App::ElapsedMilliseconds() - scanStartMs;

    const D64 flushStartMs = Time::App::ElapsedMilliseconds();
    Console::Flush();
    const D64 flushMs = Time::App::ElapsedMilliseconds() - flushStartMs;

    Console::printfn( "Shutdown: PrintLeakedResources pre-flush {:.1f} ms, scanned {} pools in {:.1f} ms, Console::Flush in {:.1f} ms",
                      preFlushMs,
                      to_U32( s_resourcePools.size() ),
                      scanMs,
                      flushMs );
}

void ResourceCache::OnFrameStart()
{
    bool expected = true;
    if (s_deletionQueueDirty.compare_exchange_strong(expected, false))
    {
        // Pools register lazily from loader threads, so the vector can grow while this runs. Take the lock only to read an entry, never across a deletion.
        for ( size_t i = 0u;; ++i )
        {
            ResourcePoolBase* pool = nullptr;
            {
                LockGuard<Mutex> r_lock( s_poolLock );
                if ( i >= s_resourcePools.size() )
                {
                    break;
                }
                pool = s_resourcePools[i];
            }
            pool->processDeletionQueue();
        }
    }
}

void ResourceCache::OnFrameEnd()
{
    NOP();
}

} //namespace Divide
