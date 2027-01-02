// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_EDITOR_NODE_REQUEST_QUEUE_H_
#define DVD_EDITOR_NODE_REQUEST_QUEUE_H_

namespace Divide
{
    class Mesh;
    class Terrain;

    /// What has to load before nodes can be added
    struct NodeAssets
    {
        vector<Handle<Mesh>>    _models;
        vector<Handle<Terrain>> _terrains;

        [[nodiscard]] bool empty() const noexcept { return _models.empty() && _terrains.empty(); }
        bool operator==( const NodeAssets& other ) const noexcept = default;
    };

    /// Nodes that the editor adds to the scene, or takes out again. It owns a reference to each asset until its request is done.
    template<typename Node>
    class NodeRequestQueue
    {
    public:
        enum class AssetState : U8
        {
            NOT_REQUESTED,
            LOADING,
            READY, ///< Also for nodes without assets
            FAILED
        };

        struct Request
        {
            Node       _node{};
            NodeAssets _assets{};
            AssetState _assetState{ AssetState::READY };
            bool       _add{ true };      ///< False for a node to take out
            bool       _inOrder{ false }; ///< Every later request waits for it
            bool       _cancelled{ false };
        };

        void push( Request request );

        /// Forgets every request. Assets that are still loading can only be released later, by process().
        void cancel() noexcept;

        [[nodiscard]] bool empty() const noexcept { return _requests.empty(); }
        /// Some request makes every later one wait
        [[nodiscard]] bool waitsInOrder() const noexcept
        {
            return std::ranges::any_of( _requests, []( const Request& request ) { return request._inOrder && !request._cancelled; } );
        }

        /// Starts loads, applies the requests that are ready and releases their assets. Without canApply, requests keep their place.
        template<typename Load, typename Inspect, typename Apply, typename Release>
        void process( bool canApply, Load&& load, Inspect&& inspect, Apply&& apply, Release&& release );

    private:
        vector<Request> _requests;
    };

    template<typename Node>
    void NodeRequestQueue<Node>::push( Request request )
    {
        _requests.push_back( MOV( request ) );
    }

    template<typename Node>
    void NodeRequestQueue<Node>::cancel() noexcept
    {
        for ( Request& request : _requests )
        {
            request._cancelled = true;
        }
    }

    template<typename Node>
    template<typename Load, typename Inspect, typename Apply, typename Release>
    void NodeRequestQueue<Node>::process( const bool canApply, Load&& load, Inspect&& inspect, Apply&& apply, Release&& release )
    {
        bool laterWait = false;
        for ( size_t i = 0u; i < _requests.size(); )
        {
            Request& request = _requests[i];
            // Redo only knows the assets of a node once Undo has taken it out
            const bool mayLoad = !request._inOrder || !laterWait;
            if ( request._assetState == AssetState::NOT_REQUESTED && mayLoad && !request._cancelled )
            {
                request._assets     = load( request._node );
                request._assetState = request._assets.empty() ? AssetState::FAILED : AssetState::LOADING;
            }
            if ( request._assetState == AssetState::LOADING )
            {
                request._assetState = inspect( request._assets );
            }

            const bool mayApply = request._cancelled || ( canApply && !laterWait );
            if ( !mayApply || request._assetState == AssetState::LOADING )
            {
                laterWait = laterWait || ( request._inOrder && !request._cancelled );
                ++i;
                continue;
            }

            Request ready = MOV( request );
            _requests.erase( _requests.begin() + i );
            if ( !ready._cancelled )
            {
                // Removed nodes only leave the graph when the frame ends
                laterWait = laterWait || ( ready._inOrder && !ready._add );
                apply( ready );
            }
            if ( !ready._assets.empty() )
            {
                release( ready._assets );
            }
        }
    }
} //namespace Divide

#endif //DVD_EDITOR_NODE_REQUEST_QUEUE_H_
