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
    struct TransformValues;

    namespace XML
    {
        struct SceneNode;
    }

    class NodeCreator final : NonCopyable, NonMovable
    {
    public:
        /// For a change to several nodes at once
        struct NodeSet
        {
            vector<I64> _nodeGUIDs;               ///< Without nodes that go with one above them
            vector<I64> _lostGUIDs;               ///< What Undo can't bring back, as the user knows
            const char* _blockedReason = nullptr; ///< Set if the change isn't possible for one of them
        };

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
        [[nodiscard]] NodeSet checkRemoval( std::span<const I64> nodeGUIDs ) const;
        /// What Undo couldn't bring back of the node and everything below it. Locks the children, as drawing the hierarchy does
        [[nodiscard]] static vector<const SceneGraphNode*> FindLostNodes( const SceneGraphNode& node );
        /// Takes the nodes and everything below them out of the scene as one step for Undo
        void remove( const NodeSet& nodes );
        [[nodiscard]] NodeSet checkDuplication( std::span<const I64> nodeGUIDs ) const;
        /// Copies the nodes and everything below them, each next to its original, as one step for Undo
        void duplicate( const NodeSet& nodes );
        [[nodiscard]] NodeSet checkRenaming( std::span<const I64> nodeGUIDs ) const;
        /// Uses a similar name if another node has this one
        void rename( I64 nodeGUID, std::string_view name );
        /// Undo and Redo give a node a new GUID. Takes any GUID the node had
        [[nodiscard]] I64 currentGUID( I64 nodeGUID ) const noexcept;
        /// Two nodes can share neither their name nor the file that saves them
        [[nodiscard]] static bool IsNameTaken( const SceneGraph& sceneGraph,
                                               const SceneGraphNode& parent,
                                               std::string_view name,
                                               const SceneGraphNode* skipped = nullptr );
        struct NodeState
        {
            Str<64> _name;
            I64     _nodeGUID = -1;
        };
        /// The node and everything below it, parents first
        [[nodiscard]] static vector<NodeState> CaptureStates( SceneGraphNode& node );
        /// Call SeparateSavedFiles next: other nodes can have taken the files in the meantime
        static void RestoreStates( const SceneGraph& sceneGraph, std::span<const NodeState> states );
        /// Gives the node the name, or a similar one that is free. Parts of a model go with it
        static void Rename( const SceneGraph& sceneGraph, SceneGraphNode& nodeInOut, std::string_view name );
        /// Call after a move or RestoreStates. Renames the node, and those below it, where another node already has the save file
        static void SeparateSavedFiles( const SceneGraph& sceneGraph, SceneGraphNode& movedInOut );

        /// Call at the end of the frame. Nodes are only added or removed while the simulation doesn't play
        void processRequests();
        /// Assets that still load are released later, by processRequests()
        void cancel() noexcept;
        [[nodiscard]] bool busy() const noexcept { return !_requests.empty(); }
        /// Undo and Redo of anything have to wait while nodes still leave the scene or come back. Null if they can run
        [[nodiscard]] const char* undoBlockedReason() const;

    private:
        struct NewNode;
        struct NodeGroup;
        struct Renaming;
        /// Why an action isn't for these nodes
        struct BlockedReasons
        {
            const char* _root      = nullptr;
            const char* _generated = nullptr;
            const char* _unsaved   = nullptr; ///< Null if it's for them too
            const char* _playing   = nullptr;
        };
        /// One of them is set
        struct Change
        {
            std::shared_ptr<NewNode>   _newNode;
            std::shared_ptr<NodeGroup> _group; ///< Nodes that leave the scene or come back
            vector<I64>                _copiedGUIDs;
            std::shared_ptr<Renaming>  _renaming;
        };
        using RequestQueue = NodeRequestQueue<Change>;

        [[nodiscard]] std::shared_ptr<NewNode> createFromTemplate( NodeKind kind, I64 parentGUID ) const;
        void queueNew( const std::shared_ptr<NewNode>& newNode );
        void queueGroup( const std::shared_ptr<NodeGroup>& group, bool inScene );
        void queueRenaming( const std::shared_ptr<Renaming>& renaming, bool isUndo );
        void applyRequest( Scene& scene, const RequestQueue::Request& request );
        void addNode( Scene& scene, NewNode& newNode );
        void removeNodes( Scene& scene, const std::shared_ptr<NodeGroup>& group );
        void copyNodes( Scene& scene, const vector<I64>& nodeGUIDs );
        void renameNode( const Scene& scene, const std::shared_ptr<Renaming>& renaming, bool isUndo );
        void restoreStates( const SceneGraph& sceneGraph, vector<NodeState>& statesInOut ) const;
        /// A group without a step in the history holds new copies
        void restoreNodes( Scene& scene, NodeGroup& group );
        /// False if a node below wasn't restored
        [[nodiscard]] bool onRestored( const XML::SceneNode& captured, const SceneGraphNode& node, bool isCopy, NodeGroup& missingOut );
        void registerUndo( const Scene& scene, const std::shared_ptr<NodeGroup>& group, string name, bool added );
        /// Empty if the nodes can still leave without losing more than the user knows
        [[nodiscard]] string newRemovalBlockedReason( const SceneGraph& sceneGraph, std::span<const I64> nodeGUIDs, std::span<const I64> knownLostGUIDs ) const;
        /// Empty if Undo and Redo can take the nodes out again
        [[nodiscard]] string removalBlockedReason( const NodeGroup& group ) const;
        [[nodiscard]] NodeSet collectNodes( std::span<const I64> nodeGUIDs, const BlockedReasons& reasons ) const;
        static void AddGeometryBounds( const SceneGraphNode& node, const mat4<F32>& nodeMatrix, BoundingBox& boundsInOut );
        static void PlaceNode( const SceneGraphNode& node, NodePlacement placement, const float3& position );
        void selectNodes( const vector<SceneGraphNode*>& nodes ) const;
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
