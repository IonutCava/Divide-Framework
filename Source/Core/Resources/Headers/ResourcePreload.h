// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_RESOURCE_PRELOAD_H_
#define DVD_RESOURCE_PRELOAD_H_

#include "Core/Resources/Headers/ResourceCache.h"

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
}

#endif //DVD_RESOURCE_PRELOAD_H_
