// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_EDITOR_NODE_REQUEST_QUEUE_H_
#define DVD_EDITOR_NODE_REQUEST_QUEUE_H_

namespace Divide
{
    class Mesh;
    class Terrain;

    /// What has to load before a node can be added
    struct NodeAsset
    {
        Handle<Mesh>    _model{ INVALID_HANDLE<Mesh> };
        Handle<Terrain> _terrain{ INVALID_HANDLE<Terrain> };

        bool operator==( const NodeAsset& other ) const noexcept = default;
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
            READY, ///< Also for nodes without an asset
            FAILED
        };

        struct Request
        {
            Node       _node{};
            NodeAsset  _asset{};
            AssetState _assetState{ AssetState::READY };
            bool       _add{ true };          ///< False for Undo
            bool       _fromHistory{ false }; ///< Undo and Redo depend on the steps before them
            bool       _cancelled{ false };
        };

        void push( Request request );

        /// Forgets every request. Assets that are still loading can only be released later, by process().
        void cancel() noexcept;

        [[nodiscard]] bool empty() const noexcept { return _requests.empty(); }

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
        bool historyWaits = false;
        for ( size_t i = 0u; i < _requests.size(); )
        {
            Request& request = _requests[i];
            if ( request._assetState == AssetState::NOT_REQUESTED && !request._cancelled )
            {
                request._asset      = load( request._node );
                request._assetState = request._asset != NodeAsset{} ? AssetState::LOADING : AssetState::FAILED;
            }
            if ( request._assetState == AssetState::LOADING )
            {
                request._assetState = inspect( request._asset );
            }

            const bool mayApply = request._cancelled || ( canApply && !( request._fromHistory && historyWaits ) );
            if ( !mayApply || request._assetState == AssetState::LOADING )
            {
                historyWaits = historyWaits || ( request._fromHistory && !request._cancelled );
                ++i;
                continue;
            }

            Request ready = MOV( request );
            _requests.erase( _requests.begin() + i );
            if ( !ready._cancelled )
            {
                // Removed nodes only leave the graph when the frame ends
                historyWaits = historyWaits || ( ready._fromHistory && !ready._add );
                apply( ready );
            }
            if ( ready._asset != NodeAsset{} )
            {
                release( ready._asset );
            }
        }
    }
} //namespace Divide

#endif //DVD_EDITOR_NODE_REQUEST_QUEUE_H_
