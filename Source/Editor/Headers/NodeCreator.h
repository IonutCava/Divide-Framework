// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_EDITOR_NODE_CREATOR_H_
#define DVD_EDITOR_NODE_CREATOR_H_

#include "Editor/Headers/NodeCatalogue.h"
#include "Editor/Headers/NodeRequestQueue.h"
#include "Core/Resources/Headers/Resource.h"
#include "Physics/Headers/PhysicsRayQueryScratch.h"

namespace Divide
{
    class BoundingBox;
    class Editor;
    class Scene;
    class SceneGraph;
    class SceneGraphNode;
    class Terrain;
    struct TransformValues;

    class NodeCreator final : NonCopyable, NonMovable
    {
    public:
        explicit NodeCreator( Editor& parent ) noexcept;

        /// Null without a selection, or if it is the scene root
        [[nodiscard]] SceneGraphNode* selectedNode() const;
        [[nodiscard]] SceneGraphNode* targetParent() const;
        [[nodiscard]] NodeAddContext addContext( const SceneGraphNode& parent ) const;

        void add( NodeKind kind, I64 parentGUID );
        /// modelPath is relative to Paths::g_modelsLocation
        void addModel( std::string_view modelPath, I64 parentGUID );
        /// folder is a name in Paths::g_heightmapLocation
        void addTerrain( std::string_view folder, std::string_view name, I64 parentGUID );
        [[nodiscard]] I64 lastAddedGUID() const noexcept { return _lastAddedGUID; }
        /// Redo gives a node a new GUID. Takes any GUID the node had
        [[nodiscard]] I64 currentGUID( I64 nodeGUID ) const noexcept;
        /// Two nodes can share neither their name nor the file that saves them
        [[nodiscard]] static bool IsNameTaken( const SceneGraph& sceneGraph, const SceneGraphNode& parent, std::string_view name );
        /// True if node, or one below it, would save to another node's file under newParent
        [[nodiscard]] static bool MoveTakesSavedFile( const SceneGraph& sceneGraph,
                                                      const SceneGraphNode& node,
                                                      const SceneGraphNode& newParent );

        /// Call at the end of the frame. Nodes are only added or removed while the simulation doesn't play
        void processRequests();
        /// Assets that still load are released later, by processRequests()
        void cancel() noexcept;
        [[nodiscard]] bool busy() const noexcept { return !_requests.empty(); }

    private:
        struct AddedNode;
        using RequestQueue = NodeRequestQueue<std::shared_ptr<AddedNode>>;

        [[nodiscard]] std::shared_ptr<AddedNode> createFromTemplate( NodeKind kind, I64 parentGUID ) const;
        void queueAdd( const std::shared_ptr<AddedNode>& added );
        void applyRequest( Scene& scene, const RequestQueue::Request& request );
        void addNode( Scene& scene, const std::shared_ptr<AddedNode>& added );
        void removeNode( Scene& scene, AddedNode& added );
        void registerUndo( const Scene& scene, const std::shared_ptr<AddedNode>& added );
        static void AddGeometryBounds( const SceneGraphNode& node, const mat4<F32>& nodeMatrix, BoundingBox& boundsInOut );
        static void PlaceNode( const SceneGraphNode& node, NodePlacement placement, const float3& position );
        void selectNode( SceneGraphNode& node ) const;
        [[nodiscard]] float3 viewedPoint( const Scene& scene );
        void showMessage( std::string_view message, bool error ) const;

    private:
        PhysicsRayQueryScratch _rayScratch;
        vector<SGNRayResult> _rayHits;
        vector<std::pair<I64, I64>> _replacedGUIDs; ///< Old and new, oldest first
        RequestQueue _requests;
        Editor& _parent;
        std::atomic_uint _loadTasks{ 0u };
        I64 _lastAddedGUID = -1;
        U32 _addedCount = 0u; ///< Keeps resource names unique

        PROPERTY_RW( bool, addToRoot, false ); ///< Even while a node is selected
    };

    FWD_DECLARE_MANAGED_CLASS( NodeCreator );
}

#endif //DVD_EDITOR_NODE_CREATOR_H_
