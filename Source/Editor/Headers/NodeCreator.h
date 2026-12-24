// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_EDITOR_NODE_CREATOR_H_
#define DVD_EDITOR_NODE_CREATOR_H_

#include "Editor/Headers/NodeCatalogue.h"
#include "Core/Resources/Headers/Resource.h"
#include "Physics/Headers/PhysicsRayQueryScratch.h"

namespace Divide
{
    class BoundingBox;
    class Editor;
    class Mesh;
    class Scene;
    class SceneGraphNode;
    struct TransformValues;

    class NodeCreator final : NonCopyable, NonMovable
    {
    public:
        explicit NodeCreator( Editor& parent ) noexcept;
        ~NodeCreator();

        [[nodiscard]] SceneGraphNode* targetParent() const;
        [[nodiscard]] NodeAddContext addContext( const SceneGraphNode& parent ) const;

        void add( NodeKind kind, I64 parentGUID );
        /// modelPath is relative to Paths::g_modelsLocation
        void addModel( std::string_view modelPath, I64 parentGUID );
        [[nodiscard]] I64 lastAddedGUID() const noexcept { return _lastAddedGUID; }

        /// Call at the end of the frame, never while the simulation plays
        void processRequests();
        void reset();

    private:
        struct AddedNode;
        struct Request
        {
            std::shared_ptr<AddedNode> _node; ///< Null for a cancelled request that still has to release its model
            Handle<Mesh> _model = INVALID_HANDLE<Mesh>;
            bool _modelWasCached = false;
            bool _add = true; ///< False for Undo
        };

        [[nodiscard]] std::shared_ptr<AddedNode> createFromTemplate( NodeKind kind, I64 parentGUID ) const;
        void queueAdd( const std::shared_ptr<AddedNode>& added );
        /// Returns false while the request waits for its model
        [[nodiscard]] bool processRequest( Scene& scene, Request& request );
        /// Returns false while the model still loads
        [[nodiscard]] static bool ReleaseModel( Request& request );
        void addNode( Scene& scene, const std::shared_ptr<AddedNode>& added );
        void removeNode( Scene& scene, AddedNode& added );
        void registerUndo( const Scene& scene, const std::shared_ptr<AddedNode>& added );
        static void AddGeometryBounds( const SceneGraphNode& node, const mat4<F32>& nodeMatrix, BoundingBox& boundsInOut );
        static void PlaceNode( const SceneGraphNode& node, NodePlacement placement, const float3& position );
        void selectNode( SceneGraphNode& node ) const;
        [[nodiscard]] float3 viewedPoint( const Scene& scene );
        void showMessage( std::string_view message, bool error ) const;

    private:
        Editor& _parent;
        PhysicsRayQueryScratch _rayScratch;
        vector<SGNRayResult> _rayHits;
        vector<Request> _requests;
        I64 _lastAddedGUID = -1;
        U32 _addedCount = 0u; ///< Keeps resource names unique
    };

    FWD_DECLARE_MANAGED_CLASS( NodeCreator );
}

#endif //DVD_EDITOR_NODE_CREATOR_H_
