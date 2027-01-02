/*
   Copyright (c) 2018-2026 DIVIDE-Studio
   Copyright (c) 2009-2026 Ionut Cava

   This file is part of DIVIDE Framework.

   Permission is hereby granted, free of charge, to any person obtaining a copy
   of this software
   and associated documentation files (the "Software"), to deal in the Software
   without restriction,
   including without limitation the rights to use, copy, modify, merge, publish,
   distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so,
   subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED,
   INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
   PARTICULAR PURPOSE AND NONINFRINGEMENT.
   IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
   DAMAGES OR OTHER LIABILITY,
   WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
   IN CONNECTION WITH THE SOFTWARE
   OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

   */

#pragma once
#ifndef DVD_SCENE_GRAPH_NODE_H_
#define DVD_SCENE_GRAPH_NODE_H_

#include "SceneNodeFwd.h"
#include "SceneNodeEventQueue.h"
#include "SGNRelationshipCache.h"
#include "IntersectionRecord.h"

#include "ECS/Components/Headers/EditorComponent.h"
#include "ECS/Components/Headers/SGNComponent.h"

namespace Divide
{
    namespace XML
    {
        class Node;
        struct SaveSnapshot;
    }

    namespace GFX
    {
        struct MemoryBarrierCommand;
    };

    class SceneNode;
    class SceneGraph;
    class ECSManager;
    class SceneState;
    class PropertyWindow;
    class BoundsComponent;
    class TransformSystem;
    class RenderPassManager;
    class RenderPassExecutor;
    class RenderingComponent;
    class TransformComponent;

    struct RenderPackage;
    struct NodeCullParams;
    struct CameraSnapshot;
    struct RenderStagePass;
    struct RenderPassCuller;


    struct SceneNodeHandle
    {
        Handle<SceneNode> _handle = INVALID_HANDLE<SceneNode>;
        SceneNode* _nodePtr = nullptr;
        SceneNodeType _type = SceneNodeType::COUNT;
        DELEGATE<void> _deleter;
    };

    template<typename T> requires std::is_base_of_v<SceneNode, T>
    SceneNodeHandle FromHandle( const Handle<T> handle);

    template<typename T> requires std::is_base_of_v<SceneNode, T>
    SceneNodeHandle FromSharedHandle( const Handle<T> handle );

    struct SceneGraphNodeDescriptor
    {
        Str<64>            _name          = "";
        size_t             _instanceCount = 1u;
        SceneNodeHandle    _nodeHandle{};
        U32                _componentMask = 0u;
        U32                _dataFlag      = U32_MAX;
        NodeUsageContext   _usageContext  = NodeUsageContext::NODE_STATIC;
        bool               _serialize     = true;
        bool               _isDetached    = false;
        /// Created by its parent's scene node (a model's transform hierarchy) rather than by the scene file
        bool               _generated      = false;
        bool               _persistOnReset = false; ///< Keep the node even if it was added while the simulation runs. Needed for the parts a node adds itself
        bool               _restoreOnReset = true; ///< Bring the node back if gameplay removed it

    };

    /// Where a node's state file lives in the scene's nodes folder. Saving and scene loading both derive it from here.
    /// A node a model generates, and any node added under one, also carries a hash of its full path in the file name:
    /// model hierarchies repeat names across instances and models, so parent and node names alone would share a file
    struct NodeSaveLocation
    {
        std::string_view _name;
        std::string_view _parentName;
        size_t _pathHash = 0u;
        bool _generatedPath = false;

        [[nodiscard]] static NodeSaveLocation Root( std::string_view name ) noexcept;
        /// sameNameIndex counts only earlier generated siblings with the same name, and only generated nodes use it
        [[nodiscard]] NodeSaveLocation child( std::string_view name, bool generated, U32 sameNameIndex ) const noexcept;
        /// The node file name without extension
        [[nodiscard]] string fileName() const;
    };

    namespace Attorney
    {
        class SceneGraphNodeEditor;
        class SceneGraphNodeComponent;
        class SceneGraphNodeSceneGraph;
        class SceneGraphNodeRenderPassCuller;
        class SceneGraphNodeRenderPassManager;
        class SceneGraphNodeRelationshipCache;
    };

    class SceneGraphNode final : public ECS::Entity<SceneGraphNode>,
        public GUIDWrapper,
        public PlatformContextComponent
    {
        friend class Attorney::SceneGraphNodeEditor;
        friend class Attorney::SceneGraphNodeComponent;
        friend class Attorney::SceneGraphNodeSceneGraph;
        friend class Attorney::SceneGraphNodeRenderPassCuller;
        friend class Attorney::SceneGraphNodeRenderPassManager;
        friend class Attorney::SceneGraphNodeRelationshipCache;

        public:

        enum class Flags : U16
        {
            LOADING = toBit( 1 ),
            HOVERED = toBit( 2 ),
            SELECTED = toBit( 3 ),
            ACTIVE = toBit( 4 ),
            VISIBILITY_LOCKED = toBit( 5 ),
            SELECTION_LOCKED = toBit( 6 ),
            IS_CONTAINER = toBit( 7 ),
            VEGETATION_TREE = toBit( 8 ),
            /// Shadow maps draw the node however small it is, up to the distance that
            /// Config::Lighting::CSM_CASTER_SIZE_BANDS allows. More shadow maps then redraw when the node moves, so keep it
            /// for objects whose shadow must not vanish nearby. Set it on an object's top node, because a culled parent hides
            /// its children. Set it after attaching that node, because attaching takes the flag from the parent. Children
            /// attached later get it that way; pass recursive to setFlag for those already there.
            SHADOW_AT_ANY_SIZE = toBit( 9 ),
            COUNT = 10
        };

        /// How visitDescendants goes on after a node
        enum class VisitResult : U8
        {
            CONTINUE      = 0u,
            SKIP_CHILDREN = 1u,
            STOP          = 2u
        };

        struct ChildContainer
        {
            mutable SharedMutex _lock;
            fixed_vector<SceneGraphNode*, 32, true> _data;
            /// Live children. Removed authored ones follow them in _data until Stop.
            /// Changes under the lock, but a caller that only asks whether there are any children can read it without
            std::atomic<U32> _count{ 0u };

            void append( SceneGraphNode* child );
            void suspend( SceneGraphNode* child );
            /// Account for a permanent erasure from the live prefix. Caller holds the write lock.
            void erased( size_t index );
            [[nodiscard]] SceneGraphNode* authoredAt( size_t index ) const;
            void restore();

            /// Return a specific child by index. Does not recurse.
            SceneGraphNode* getChild( const U32 idx );
        };

       public:
        /// Avoid creating SGNs directly. Use the "addChildNode" on an existing node (even root) or "addNode" on the existing SceneGraph
        explicit SceneGraphNode( PlatformContext& context, SceneGraph* sceneGraph, const SceneGraphNodeDescriptor& descriptor );
        ~SceneGraphNode() override;

        inline SceneGraph* sceneGraph() noexcept
        {
            return _sceneGraph;
        }

        SceneGraphNode* addChildNode( const SceneGraphNodeDescriptor& descriptor );
        /// False when scene files leave out this node or one above it
        [[nodiscard]] bool savedWithScene() const noexcept;

        /// If this function returns true, the node will no longer be part of the scene hierarchy.
        /// If the node is not a child of the calling node, we will recursively look in all of its children for a match
        bool removeChildNode( const SceneGraphNode* node, bool recursive = true, bool deleteNode = true );

        /// Find a child Node using the given name (either SGN name or SceneNode name)
        SceneGraphNode* findChild( U64 nameHash, bool sceneNodeName = false, bool recursive = false ) const;

        /// Find a child using the given SGN or SceneNode GUID
        SceneGraphNode* findChild( I64 GUID, bool sceneNodeGuid = false, bool recursive = false ) const;

        /// Find the occurrence-th direct child that its parent's scene node generated with the given name (0 is the first)
        [[nodiscard]] SceneGraphNode* findGeneratedChild( U64 nameHash, U32 occurrence ) const;
        /// The inverse of findGeneratedChild: how many earlier generated siblings share this generated node's name
        [[nodiscard]] U32 generatedOccurrence() const;

        /// Scripts and scene code that look the node up need the new name too
        void rename( const Str<64>& name );

        [[nodiscard]] NodeSaveLocation saveLocation() const;
        /// The node file name without extension (see NodeSaveLocation)
        [[nodiscard]] string saveFileName() const;

        /// If this function returns true, at least one node of the specified type was removed.
        bool removeNodesByType( SceneNodeType nodeType );

        /// Changing a node's parent means removing this node from the current parent's child list and appending it to the new parent's list (queued on the scene graph when defer is true)
        /// rebaseSimulationDefault: for editor edits, the simulation default keeps its authored world pose
        void setParent( SceneGraphNode* parent, bool defer = false, bool rebaseSimulationDefault = false );

        /// Returns true if the current node is related somehow to the specified target node (see RelationshipType enum for more details)
        bool isRelated( const SceneGraphNode* target ) const;
        /// Returns true if the current node is related to the specified target node in the specified way (see RelationshipType enum for more details)
        bool isRelated( const SceneGraphNode* target, SGNRelationshipCache::RelationshipType relationship ) const;

        /// Returns true if the specified target node is a parent or grandparent(if recursive == true) of the current node
        bool isChild( const SceneGraphNode* target, bool recursive ) const;

        ChildContainer& getChildren() noexcept
        {
            return _children;
        }
        const ChildContainer& getChildren() const noexcept
        {
            return _children;
        }

        /// Calls visitor( SceneGraphNode& ) -> VisitResult for each node below, parents first. False if stopped.
        /// The child lists down to the visited node are locked: the visitor must not change or read them.
        template<typename Visitor>
        bool visitDescendants( const Visitor& visitor ) const;

        /// Called from parent SceneGraph
        void sceneUpdate( U64 deltaTimeUS, SceneState& sceneState );

        /// Invoked by the contained SceneNode when it finishes all of its internal loading and is ready for processing
        void postLoad();

        /// Find the graph nodes whom's bounding boxes intersects the given ray.
        /// Nodes with an active collider skip their own OBB test unless includeActiveColliders is set; their descendants are traversed as usual.
        bool intersect( const IntersectionRay& ray, float2 range, bool includeActiveColliders, vector<SGNRayResult>& intersections ) const;

        void changeUsageContext( const NodeUsageContext& newContext );
        /// Swaps the scene node for a loaded one of the same type. Keeps the name, components and children. Main thread only, outside scene updates
        void replaceNode( SceneNodeHandle nodeHandle );

        /// Refreshes world AO whatever the node draws, and the cached static shadows if the node is a static caster
        void invalidateWorldAO( bool previouslyCastShadows = false ) const noexcept;

        /// General purpose flag management. Certain flags propagate to children (e.g. selection)!
        void setFlag( Flags flag, bool recursive = true );
        /// Clearing a flag might propagate to child nodes (e.g. selection).
        void clearFlag( Flags flag, bool recursive = true );
        /// Returns true only if the current node has the specified flag. Does not check children!
        [[nodiscard]] bool hasFlag( const Flags flag ) const noexcept;

        /// Always use the level of redirection needed to reduce virtual function overhead.
        /// Use getNode<SceneNode> if you need material properties for ex.
        template <typename T = SceneNode> requires std::is_base_of_v<SceneNode, T>
        T& getNode() noexcept
        {
            return static_cast<T&>(*_node);
        }

        FORCE_INLINE SceneNodeHandle handle() const noexcept
        {
            return _descriptor._nodeHandle;
        }

        /// Always use the level of redirection needed to reduce virtual function overhead.
        /// Use getNode<SceneNode> if you need material properties for ex.
        template <typename T = SceneNode>  requires std::is_base_of_v<SceneNode, T>
        const T& getNode() const noexcept
        {
            return static_cast<const T&>(*_node);
        }

        /// Returns a pointer to a specific component. Returns null if the SGN does not have the component requested
        template <typename T>
        [[nodiscard]] FORCE_INLINE T* get() const
        {
            return GetComponent<T>();
        }

        [[nodiscard]] bool isDetached() const noexcept
        {
            return _descriptor._isDetached;
        }
        FORCE_INLINE U32 dataFlag() const noexcept { return _descriptor._dataFlag; }
        FORCE_INLINE bool generated() const noexcept { return _descriptor._generated; }
        FORCE_INLINE bool persistOnReset() const noexcept { return _descriptor._persistOnReset; }

        void SendEvent( ECS::CustomEvent&& event );

        /// Sends a global event but dispatched is handled between update steps
        template<class E, class... ARGS>
        void SendEvent( ARGS&&... eventArgs ) const;

        /// Sends a global event with dispatched happening immediately. Avoid using often. Bad for performance.
        template<class E, class... ARGS>
        void SendAndDispatchEvent( ARGS&&... eventArgs ) const;

        /// Emplacement call for an ECS component. Pass in the component's constructor parameters. Can only add one component of a single type. 
        /// This may be bad for scripts, but there are workarounds
        template<class T, class ...P> requires std::is_base_of_v<SGNComponent, T>
        T* AddSGNComponent( P&&... param );

        /// Remove a component by type (if any). Because we have a limit of one component type per node, this works as expected
        template<class T> requires std::is_base_of_v<SGNComponent, T>
        void RemoveSGNComponent();

        void AddComponents( U32 componentMask, bool allowDuplicates );
        void RemoveComponents( U32 componentMask );
        [[nodiscard]] bool HasComponents( ComponentType componentType ) const;
        [[nodiscard]] bool HasComponents( U32 componentMask ) const;
        /// Serialization: adds this node's XML file and those of its children to snapshotOut
        void saveToXML( const ResourcePath& sceneLocation, XML::SaveSnapshot& snapshotOut ) const;
        /// Reads the node's XML file; transformLoadedOut tells whether the node took a transform from it
        [[nodiscard]] NodeLoadResult loadFromXML( const ResourcePath& sceneLocation, bool& transformLoadedOut );
        /// Serialization: load from the root of the node's XML file
        void loadFromXML( const XML::Node& pt );

      private:
        void saveToXML( const ResourcePath& sceneLocation, const NodeSaveLocation& location, XML::SaveSnapshot& snapshotOut ) const;
        void saveChildSnapshots( const ResourcePath& sceneLocation, const NodeSaveLocation& location, XML::SaveSnapshot& snapshotOut ) const;

        /// Process any events that might of queued up during the ECS Update stages
        void processEvents();
        SceneGraphNode* addChildNode( SceneGraphNode* sgn );

        /// Returns a collision result that determines if the node SHOULD be culled (is not visible for the current stage). 
        FrustumCollision stateCullNode( const NodeCullParams& params, U16 cullFlags, U32 filterMask, const F32 distanceToClosestPointSQ ) const;
        FrustumCollision clippingCullNode( const NodeCullParams& params ) const;
        FrustumCollision frustumCullNode( const NodeCullParams& params, U16 cullFlags, F32& distanceToClosestPointSQ ) const;
        /// Called after preRender and after we rebuild our command buffers. Useful for modifying the command buffer that's going to be used for this RenderStagePass
        void prepareRender( RenderingComponent& rComp,
                            RenderPackage& pkg,
                            GFX::MemoryBarrierCommand& postDrawMemCmd,
                            const RenderStagePass& renderStagePass,
                            const CameraSnapshot& cameraSnapshot,
                            bool refreshData );
        /// Called whenever we send a networking packet from our NetworkingComponent (if any). FrameCount is the frame ID sent with the packet.
        void onNetworkSend( U32 frameCount ) const;
        /// Returns a bottom-up list(leafs -> root) of all of the nodes parented under the current one.
        void getAllNodes( vector<SceneGraphNode*>& nodeList );
        /// Destructs a direct child identified by its graph-node GUID.
        void destroyChild( I64 guid );
        void invalidateAggregateBounds();
        /// Similar to the saveToXML call but is geared towards temporary state (e.g. save game)
        bool saveCache( ByteBuffer& outputBuffer ) const;
        /// Similar to the loadFromXML call but is geared towards temporary state (e.g. save game)
        bool loadCache( ByteBuffer& inputBuffer );
        static bool DropSavedTransformEdit( const ECSManager& ecsManager, ByteBuffer& bufferInOut );
        /// As opposed to "postLoad()" that's called when the SceneNode is ready for processing, this call is used as a callback for when the SceneNode finishes loading as a Resource. postLoad() is called after this always.
        static void PostLoad( SceneNode* sceneNode, SceneGraphNode* sgn );
        /// This indirect is used to avoid including ECS headers in this file, but we still need the ECS engine for templated methods
        ECS::ECSEngine& GetECSEngine() const noexcept;
        /// Only called from within "setParent()" (which is also called from "addChildNode()"). Used to mark the existing relationship cache as invalid.
        void invalidateRelationshipCache( SceneGraphNode* source = nullptr );
        void setParentInternal( SceneGraphNode* immediateParent = nullptr );

        bool canDraw( const RenderStagePass& stagePass ) const;

        void AddSGNComponentInternal( SGNComponent* comp );
        void RemoveSGNComponentInternal( SGNComponent* comp );

        SceneGraphNode* findChildBySceneNodeName( U64 nameHash, bool recursive = false ) const;
        SceneGraphNode* findChildBySceneNodeGUID( I64 GUID, bool recursive = false ) const;

        SceneGraphNode* findChildByGraphNodeName(U64 nameHash, bool recursive = false) const;
        SceneGraphNode* findChildByGraphNodeGUID(I64 GUID, bool recursive = false) const;

     private:
        SGNRelationshipCache _relationshipCache;
        ChildContainer _children;

        // ToDo: Remove this HORRIBLE hack -Ionut
        struct hacks
        {
            vector<SGNComponent*> _components;
            TransformComponent* _transformComponentCache = nullptr;
            BoundsComponent* _boundsComponentCache = nullptr;
            RenderingComponent* _renderingComponent = nullptr;
        } Hacks;

        SceneNodeEventQueue _events;
        U32                 _removedIndex = 0u;
        PROPERTY_R( bool, simulationSpawned, false );
        PROPERTY_R( bool, simulationRemoved, false );

    private:
        bool _permanentRemoval = false;
        bool _rebaseSimulationDefaultOnParentChange = false;

        POINTER_R( SceneGraph, sceneGraph, nullptr );
        POINTER_R( SceneNode, node, nullptr );
        POINTER_R( ECS::ComponentManager, compManager, nullptr );
        POINTER_R( SceneGraphNode, parent, nullptr );
        PROPERTY_R( Str<64>, name, "" );
        PROPERTY_R( U64, nameHash, 0u );
        PROPERTY_R( I64, queuedNewParent, -1 );
        /// GFXDevice::FrameCount() when a descendant's post-render walk last passed through this node
        U64 _postRenderFrame{ U64_MAX };
        PROPERTY_R( U32, componentMask, 0u );
        PROPERTY_R( U32, nodeFlags, 0u );
        PROPERTY_R( U32, instanceCount, 1u );
        PROPERTY_R( bool, serialize, true );
        PROPERTY_R( NodeUsageContext, usageContext, NodeUsageContext::NODE_STATIC );
        mutable std::atomic<I8> _frustPlaneCache{ -1 };

        private:
          SceneGraphNodeDescriptor _descriptor;
    };

    namespace Attorney
    {
        class SceneGraphNodeEditor
        {
            static const vector<SGNComponent*>& components( const SceneGraphNode* node ) noexcept
            {
                return node->Hacks._components;
            }

            friend class Divide::PropertyWindow;
        };

        class SceneGraphNodeSceneGraph
        {
            static void PostLoadDetached( SceneGraphNode* const node )
            {
                SceneGraphNode::PostLoad( node->_node, node );
            }

            static void MarkPermanentRemoval( SceneGraphNode& node )
            {
                node._permanentRemoval = true;
            }

            static bool RetainOnRemoval( const SceneGraphNode& node )
            {
                return node._descriptor._restoreOnReset && !node._permanentRemoval && !node.simulationSpawned();
            }

            static void SetRemoved( SceneGraphNode& node, const bool removed )
            {
                node._simulationRemoved = removed;
            }

            static void ChildrenChanged( SceneGraphNode& node )
            {
                node.invalidateAggregateBounds();
                node.invalidateRelationshipCache();
            }

            static void processEvents( SceneGraphNode* node )
            {
                node->processEvents();
            }
            static void changeParent( SceneGraphNode* node )
            {
                node->setParentInternal();
            }
            static void onNetworkSend( const SceneGraphNode* node, const U32 frameCount )
            {
                node->onNetworkSend( frameCount );
            }

            static void getAllNodes( SceneGraphNode* node, vector<SceneGraphNode*>& nodeList )
            {
                node->getAllNodes( nodeList );
            }

            static void destroyChild( SceneGraphNode* node, const I64 guid )
            {
                node->destroyChild( guid );
            }

            static bool saveCache( const SceneGraphNode* node, ByteBuffer& outputBuffer )
            {
                return node->saveCache( outputBuffer );
            }

            static bool DropSavedTransformEdit( const ECSManager& ecsManager, ByteBuffer& bufferInOut )
            {
                return SceneGraphNode::DropSavedTransformEdit( ecsManager, bufferInOut );
            }

            static bool loadCache( SceneGraphNode* node, ByteBuffer& inputBuffer )
            {
                return node->loadCache( inputBuffer );
            }

            static void saveChildSnapshots( const SceneGraphNode* node, const ResourcePath& sceneLocation, XML::SaveSnapshot& snapshotOut )
            {
                node->saveChildSnapshots( sceneLocation, node->saveLocation(), snapshotOut );
            }

            friend class Divide::SceneGraph;
        };

        class SceneGraphNodeComponent
        {
            static void prepareRender( SceneGraphNode* node, RenderingComponent& rComp, RenderPackage& pkg, GFX::MemoryBarrierCommand& postDrawMemCmd, const CameraSnapshot& cameraSnapshot, const RenderStagePass& renderStagePass, const bool refreshData )
            {
                node->prepareRender( rComp, pkg, postDrawMemCmd, renderStagePass, cameraSnapshot, refreshData );
            }

            static U64& postRenderFrame( SceneGraphNode* node ) noexcept
            {
                return node->_postRenderFrame;
            }

            friend class Divide::BoundsComponent;
            friend class Divide::RenderingComponent;
            friend class Divide::TransformComponent;
        };

        class SceneGraphNodeRenderPassCuller
        {
            // Returns true if the node should be culled (is not visible for the current stage)
            static FrustumCollision frustumCullNode( const SceneGraphNode* node, const NodeCullParams& params, const U16 cullFlags, F32& distanceToClosestPointSQ )
            {
                return node->frustumCullNode( params, cullFlags, distanceToClosestPointSQ );
            }
            static FrustumCollision stateCullNode( const SceneGraphNode* node, const NodeCullParams& params, const U16 cullFlags, const U32 filterMask, F32 distanceToClosestPointSQ )
            {
                return node->stateCullNode( params, cullFlags, filterMask, distanceToClosestPointSQ );
            }
            static FrustumCollision clippingCullNode( const SceneGraphNode* node, const NodeCullParams& params )
            {
                return node->clippingCullNode( params );
            }

            static FrustumCollision frustumCullNode( const SceneGraphNode* node, const NodeCullParams& params, const U16 cullFlags )
            {
                F32 distanceToClosestPointSQ = F32_MAX;
                return frustumCullNode( node, params, cullFlags, distanceToClosestPointSQ );
            }

            friend struct Divide::RenderPassCuller;
        };

        class SceneGraphNodeRenderPassManager
        {
            static bool canDraw( const SceneGraphNode* node, const RenderStagePass& stagePass )
            {
                return node->canDraw( stagePass );
            }

            friend class Divide::RenderPassExecutor;
            friend class Divide::RenderPassManager;
        };


        class SceneGraphNodeRelationshipCache
        {
            static const SGNRelationshipCache& relationshipCache( const SceneGraphNode* node ) noexcept
            {
                return node->_relationshipCache;
            }

            friend class Divide::SGNRelationshipCache;
        };

    };  // namespace Attorney


};  // namespace Divide
#endif //DVD_SCENE_GRAPH_NODE_H_

#include "SceneGraphNode.inl"
