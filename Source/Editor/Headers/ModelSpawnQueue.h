// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_EDITOR_MODEL_SPAWN_QUEUE_H_
#define DVD_EDITOR_MODEL_SPAWN_QUEUE_H_

#include "Core/Math/Headers/TransformInterface.h"

namespace Divide
{
    class Mesh;

    struct ModelSpawnRequest
    {
        TransformValues _transform{};
        string          _assetName;                      ///< Relative to the models folder. Loads the mesh if there is no handle yet
        Handle<Mesh>    _mesh{ INVALID_HANDLE<Mesh> };
        bool            _showModal{ true };
    };

    /// Meshes the user asked to add to the active scene. It owns a reference to each mesh until the mesh is taken.
    class ModelSpawnQueue
    {
    public:
        enum class LoadState : U8
        {
            LOADING,
            LOADED,
            FAILED
        };

        void push( ModelSpawnRequest request );

        /// Forgets every request. Meshes that are still loading can only be released later, by resolve().
        void cancel();

        /// True if a request that is not cancelled still waits for this asset
        [[nodiscard]] bool loading( std::string_view assetName ) const noexcept;

        /// True once there is nothing left to load, add or release
        [[nodiscard]] bool empty() const noexcept;

        /// Starts loads, readies finished ones and releases cancelled ones. Returns the number of requests that failed.
        template<typename Load, typename Inspect, typename Release>
        [[nodiscard]] size_t resolve( Load&& load, Inspect&& inspect, Release&& release );

        /// The oldest loaded request, or null
        [[nodiscard]] ModelSpawnRequest* front() noexcept;

        /// Hands over the oldest loaded request, and its mesh reference with it
        [[nodiscard]] ModelSpawnRequest takeFront();

    private:
        struct Entry
        {
            ModelSpawnRequest _request;
            bool              _cancelled{ false };
        };

        vector<Entry>             _unresolved;
        vector<ModelSpawnRequest> _ready;
    };

    template<typename Load, typename Inspect, typename Release>
    size_t ModelSpawnQueue::resolve( Load&& load, Inspect&& inspect, Release&& release )
    {
        size_t failed = 0u;
        for ( size_t i = 0u; i < _unresolved.size(); )
        {
            Entry& entry = _unresolved[i];
            if ( !entry._cancelled && entry._request._mesh == INVALID_HANDLE<Mesh> )
            {
                entry._request._mesh = load( entry._request._assetName );
            }

            if ( entry._request._mesh != INVALID_HANDLE<Mesh> )
            {
                const LoadState state = inspect( entry._request._mesh );
                if ( state == LoadState::LOADING )
                {
                    ++i;
                    continue;
                }
                if ( state == LoadState::LOADED && !entry._cancelled )
                {
                    _ready.push_back( MOV( entry._request ) );
                    _unresolved.erase( _unresolved.begin() + i );
                    continue;
                }
                release( entry._request._mesh );
            }

            failed += entry._cancelled ? 0u : 1u;
            _unresolved.erase( _unresolved.begin() + i );
        }
        return failed;
    }
} //namespace Divide

#endif //DVD_EDITOR_MODEL_SPAWN_QUEUE_H_
