// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_RESOURCE_PRELOAD_H_
#define DVD_RESOURCE_PRELOAD_H_

#include "Core/Headers/TaskPool.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Platform/Headers/ConditionalWait.h"
#include "Platform/Headers/PlatformRuntime.h"

namespace Divide
{
    enum class PreloadState : U8
    {
        LOADING = 0,
        READY,
        FAILED
    };

    /// openLoads counts the loads that the caller started. A failed resource stays in use until its load callback has run
    template<typename T>
    [[nodiscard]] PreloadState GetPreloadState( const Handle<T> handle, const std::atomic_uint& openLoads )
    {
        const ResourceState state = ResourceCache::Inspect( handle )._state;
        if ( state == ResourceState::RES_LOADED )
        {
            return PreloadState::READY;
        }
        return IsLoading( state ) || openLoads.load( std::memory_order_acquire ) != 0u ? PreloadState::LOADING : PreloadState::FAILED;
    }

    /// Waits for a load that another caller started. Returns false if the load failed.
    /// Never call it from a task that the load itself needs
    template<typename T>
    [[nodiscard]] bool WaitForLoad( const Handle<T> handle, TaskPool& assetLoader )
    {
        // Queued loads may run here. A Parallel_For partition may not: it could wait for the same load
        TaskPool::PushParallelForHelperBlock();
        while ( IsLoading( ResourceCache::Inspect( handle )._state ) )
        {
            if ( Runtime::isMainThread() )
            {
                PlatformContextIdleCall();
            }
            else if ( !assetLoader.threadWaiting() )
            {
                std::this_thread::yield();
            }
        }
        TaskPool::PopParallelForHelperBlock();
        return ResourceCache::Inspect( handle )._state == ResourceState::RES_LOADED;
    }
}

#endif //DVD_RESOURCE_PRELOAD_H_
