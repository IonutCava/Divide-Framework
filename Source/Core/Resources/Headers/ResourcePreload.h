// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_RESOURCE_PRELOAD_H_
#define DVD_RESOURCE_PRELOAD_H_

#include "Core/Resources/Headers/ResourceCache.h"

namespace Divide
{
    enum class PreloadState : U8
    {
        NONE = 0,
        LOADING,
        READY,
        FAILED,
        COUNT
    };

    /// Loads a resource in the background and holds on to it until release or take. Main thread only
    template<typename T>
    class ResourcePreload final : NonCopyable
    {
    public:
        ResourcePreload() = default;

        ResourcePreload( ResourcePreload&& other ) noexcept
            : _handle( other.take() )
            , _wasCached( other._wasCached )
        {
        }

        ResourcePreload& operator=( ResourcePreload&& other ) noexcept
        {
            DIVIDE_ASSERT( _handle == INVALID_HANDLE<T> || this == &other );
            _wasCached = other._wasCached;
            _handle    = other.take();
            return *this;
        }

        void start( ResourceDescriptor<T> descriptor )
        {
            DIVIDE_ASSERT( _handle == INVALID_HANDLE<T> );
            descriptor.waitForReady( false );
            _handle = CreateResource( descriptor, _wasCached );
        }

        [[nodiscard]] PreloadState state() const
        {
            if ( _handle == INVALID_HANDLE<T> )
            {
                return PreloadState::NONE;
            }

            const T* resource = Get( _handle );
            switch ( resource != nullptr ? resource->getState() : ResourceState::RES_LOAD_FAILED )
            {
                case ResourceState::RES_LOADED: return PreloadState::READY;
                case ResourceState::RES_THREAD_LOAD_FAILED:
                case ResourceState::RES_LOAD_FAILED: return PreloadState::FAILED;
                default: return PreloadState::LOADING;
            }
        }

        [[nodiscard]] T* get() const { return Get( _handle ); }

        /// The caller destroys the resource
        [[nodiscard]] Handle<T> take() noexcept { return std::exchange( _handle, INVALID_HANDLE<T> ); }

        /// Returns false while the resource still loads
        [[nodiscard]] bool release()
        {
            const PreloadState current = state();
            if ( current == PreloadState::LOADING )
            {
                return false;
            }
            // A failed load releases the handle of the request that started it
            if ( current == PreloadState::READY || ( current == PreloadState::FAILED && _wasCached ) )
            {
                DestroyResource( _handle );
            }
            _handle = INVALID_HANDLE<T>;
            return true;
        }

    private:
        Handle<T> _handle    = INVALID_HANDLE<T>;
        bool      _wasCached = false;
    };
}

#endif //DVD_RESOURCE_PRELOAD_H_
