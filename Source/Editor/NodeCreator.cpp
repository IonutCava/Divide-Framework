// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/NodeCreator.h"

#include "Editor/Headers/Editor.h"

#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "ECS/Components/Headers/DirectionalLightComponent.h"
#include "ECS/Components/Headers/RigidBodyComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"
#include "Environment/Terrain/Headers/Terrain.h"
#include "Geometry/Shapes/Headers/Mesh.h"
#include "Geometry/Shapes/Headers/SubMesh.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Managers/Headers/ProjectManager.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "Scenes/Headers/Scene.h"
#include "Scenes/Headers/SceneAssetIdentity.h"
#include "Utility/Headers/XMLParser.h"

namespace Divide
{
    namespace
    {
        constexpr U64 ADDED_NODE_LOAD_PATH = _ID( "EditorAddedNodes" );

        constexpr F32 MAX_SURFACE_DISTANCE = 100.f; // Metres
        constexpr F32 FREE_DISTANCE = 5.f;          // Metres
        constexpr F32 RAISED_HEIGHT = 2.f;          // Metres

        [[nodiscard]] bool NodeNameTaken( const SceneGraph& sceneGraph, const std::string_view name )
        {
            for ( U16 i = 0u; i < to_base( SceneNodeType::COUNT ); ++i )
            {
                const vector<SceneGraphNode*>& nodes = sceneGraph.getNodesByType( static_cast<SceneNodeType>( i ) );
                // Node names end up in file names, which ignore case on some systems
                if ( std::ranges::any_of( nodes, [name]( const SceneGraphNode* node ) { return Util::CompareIgnoreCase( node->name().c_str(), name ); } ) )
                {
                    return true;
                }
            }
            return false;
        }

        [[nodiscard]] XML::SceneNode SceneNodeEntry( const Str<64>& name, const SceneNodeType type )
        {
            XML::SceneNode entry;
            entry.name = name;
            entry.typeHash = _ID( Names::sceneNodeType[to_base( type )] );
            return entry;
        }

        [[nodiscard]] bool HasAddedChildren( const SceneGraphNode& node )
        {
            const SceneGraphNode::ChildContainer& children = node.getChildren();
            SharedLock<SharedMutex> r_lock( children._lock );
            for ( U32 i = 0u; i < children._count; ++i )
            {
                const SceneGraphNode* child = children._data[i];
                const bool ownPart = child->generated() || !child->serialize() || child->getNode().type() == SceneNodeType::TYPE_SUBMESH;
                if ( !ownPart || HasAddedChildren( *child ) )
                {
                    return true;
                }
            }
            return false;
        }

        void MakeSubmeshesSolid( const SceneGraphNode& node )
        {
            const SceneGraphNode::ChildContainer& children = node.getChildren();
            SharedLock<SharedMutex> r_lock( children._lock );
            for ( U32 i = 0u; i < children._count; ++i )
            {
                const SceneGraphNode* child = children._data[i];
                if ( child->getNode().type() == SceneNodeType::TYPE_SUBMESH && child->getNode<SubMesh>().boneCount() == 0u )
                {
                    if ( RigidBodyComponent* body = child->get<RigidBodyComponent>() )
                    {
                        body->staticSubmeshCollider( StaticSubmeshCollider::TRIANGLE_MESH );
                    }
                }
                MakeSubmeshesSolid( *child );
            }
        }

        /// Pairs the parts with the files SceneGraphNode::saveToXML writes for them, which come in the same order
        void LoadParts( const SceneGraphNode& node, const vector<XML::Document>& states, size_t& nextState )
        {
            vector<SceneGraphNode*> parts;
            {
                const SceneGraphNode::ChildContainer& children = node.getChildren();
                SharedLock<SharedMutex> r_lock( children._lock );
                for ( size_t i = 0u; i < children._data.size(); ++i )
                {
                    SceneGraphNode* child = children.authoredAt( i );
                    if ( child->serialize() && !child->simulationSpawned() )
                    {
                        parts.push_back( child );
                    }
                }
            }
            for ( SceneGraphNode* part : parts )
            {
                if ( nextState < states.size() )
                {
                    part->loadFromXML( states[nextState++].root() );
                    LoadParts( *part, states, nextState );
                }
            }
        }
    }

    struct NodeCreator::AddedNode
    {
        XML::Document _state; ///< A node file: the template, or what Undo took out of the scene
        vector<XML::Document> _partStates; ///< Models only, filled by Undo
        string _source; ///< Model path or terrain folder
        Str<64> _name;
        Str<64> _parentName;
        I64 _parentGUID = -1;
        I64 _nodeGUID = -1;
        NodeKind _kind = NodeKind::EMPTY;
        bool _wasAdded = false;
        bool _inScene = false; ///< Until Undo takes the node out
    };

    NodeCreator::NodeCreator( Editor& parent ) noexcept
        : _parent( parent )
    {
    }

    NodeCreator::~NodeCreator()
    {
        reset();
    }

    SceneGraphNode* NodeCreator::targetParent() const
    {
        Scene* scene = Attorney::EditorNodeCreator::activeScene( _parent );
        if ( scene == nullptr )
        {
            return nullptr;
        }

        const Selections& selections = scene->getCurrentSelection();
        SceneGraphNode* selected = nullptr;
        if ( selections._selectionCount > 0u )
        {
            selected = scene->sceneGraph()->findNodeByGUID( selections._selections[selections._selectionCount - 1u] );
        }
        return selected != nullptr ? selected : scene->sceneGraph()->getRoot();
    }

    NodeAddContext NodeCreator::addContext( const SceneGraphNode& parent ) const
    {
        const SceneGraph& sceneGraph = *parent.sceneGraph();
        return NodeAddContext
        {
            ._skies = sceneGraph.getNodesByType( SceneNodeType::TYPE_SKY ).size(),
            ._terrains = sceneGraph.getNodesByType( SceneNodeType::TYPE_TERRAIN ).size(),
            ._infinitePlanes = sceneGraph.getNodesByType( SceneNodeType::TYPE_INFINITEPLANE ).size(),
            ._waterBodies = sceneGraph.getNodesByType( SceneNodeType::TYPE_WATER ).size(),
            ._parentType = parent.getNode().type(),
            ._parentIsRoot = parent.parent() == nullptr,
            ._parentIsTemporary = parent.simulationSpawned(),
            ._simulationPlaying = _parent.simulationState() == SimulationState::PLAYING
        };
    }

    std::shared_ptr<NodeCreator::AddedNode> NodeCreator::createFromTemplate( const NodeKind kind, const I64 parentGUID ) const
    {
        auto added = std::make_shared<AddedNode>();
        added->_kind = kind;
        added->_parentGUID = parentGUID;

        const NodeKindInfo& info = GetNodeKindInfo( kind );
        const ResourcePath templatePath = Paths::g_nodeTemplatesLocation / (string{ info._templateName } + ".xml");
        if ( !XML::readXML( templatePath, added->_state ) )
        {
            showMessage( Util::StringFormat( "ERROR: Couldn't read [ {} ]", templatePath.string() ), true );
            return nullptr;
        }
        return added;
    }

    void NodeCreator::add( const NodeKind kind, const I64 parentGUID )
    {
        DIVIDE_ASSERT( kind != NodeKind::MODEL && kind != NodeKind::TERRAIN, "NodeCreator::add: this kind needs files, use its own function" );
        const std::shared_ptr<AddedNode> added = createFromTemplate( kind, parentGUID );
        if ( added != nullptr )
        {
            queueAdd( added );
        }
    }

    void NodeCreator::addModel( const std::string_view modelPath, const I64 parentGUID )
    {
        const std::shared_ptr<AddedNode> added = createFromTemplate( NodeKind::MODEL, parentGUID );
        if ( added != nullptr )
        {
            added->_source = modelPath;
            added->_state.root().ensureChild( "model" ).setText( modelPath );
            queueAdd( added );
            showMessage( Util::StringFormat( "Loading [ {} ] ...", modelPath ), false );
        }
    }

    void NodeCreator::addTerrain( const std::string_view folder, const std::string_view name, const I64 parentGUID )
    {
        const Scene*                     scene = Attorney::EditorNodeCreator::activeScene( _parent );
        const std::shared_ptr<AddedNode> added = scene != nullptr ? createFromTemplate( NodeKind::TERRAIN, parentGUID ) : nullptr;
        if ( added != nullptr )
        {
            added->_source = folder;
            added->_name = UniqueNodeName( name, [scene]( const std::string_view taken )
            {
                return NodeNameTaken( *scene->sceneGraph(), taken );
            } );
            added->_state.root().ensureChild( "descriptor" ).setText( folder );
            queueAdd( added );
            showMessage( Util::StringFormat( "Loading [ {} ] ...", folder ), false );
        }
    }

    void NodeCreator::queueAdd( const std::shared_ptr<AddedNode>& added )
    {
        Request& request = _requests.emplace_back();
        request._node = added;
        if ( added->_kind == NodeKind::MODEL )
        {
            request._model.start( XMLModelDescriptor<Mesh>( added->_source ) );
        }
        else if ( added->_kind == NodeKind::TERRAIN )
        {
            // The scene loads the terrain under the name of its node
            if ( const auto descriptor = TerrainResourceDescriptor( added->_state.root(), added->_name.c_str(), 0u ) )
            {
                request._terrain.start( *descriptor );
            }
        }
    }

    void NodeCreator::processRequests()
    {
        if ( _requests.empty() )
        {
            return;
        }

        Scene* scene = Attorney::EditorNodeCreator::activeScene( _parent );
        if ( scene == nullptr || scene->getState() != ResourceState::RES_LOADED )
        {
            return;
        }

        bool historyWaits = false;
        for ( size_t i = 0u; i < _requests.size(); )
        {
            // Undo and Redo depend on the steps before them
            const bool fromHistory = _requests[i]._node != nullptr && _requests[i]._node->_wasAdded;
            if ( ( !fromHistory || !historyWaits ) && processRequest( *scene, _requests[i] ) )
            {
                // Removed nodes only leave the graph when the frame ends
                historyWaits = historyWaits || ( fromHistory && !_requests[i]._add );
                _requests.erase( _requests.begin() + i );
            }
            else
            {
                historyWaits = historyWaits || fromHistory;
                ++i;
            }
        }
    }

    bool NodeCreator::processRequest( Scene& scene, Request& request )
    {
        if ( request._node == nullptr )
        {
            return ReleaseResource( request );
        }

        if ( !request._add )
        {
            removeNode( scene, *request._node );
            return true;
        }

        AddedNode& added = *request._node;
        const bool isModel = added._kind == NodeKind::MODEL;
        if ( isModel || added._kind == NodeKind::TERRAIN )
        {
            const PreloadState state = isModel ? request._model.state() : request._terrain.state();
            if ( state == PreloadState::LOADING )
            {
                return false;
            }
            if ( state != PreloadState::READY )
            {
                showMessage( Util::StringFormat( "ERROR: Couldn't load [ {} ]", added._source ), true );
                return ReleaseResource( request );
            }
        }

        if ( isModel && !added._wasAdded )
        {
            added._state.root().ensureChild( "static" ).setValue( request._model.get()->animationCount() == 0u );
        }
        addNode( scene, request._node );
        return ReleaseResource( request );
    }

    bool NodeCreator::ReleaseResource( Request& request )
    {
        return request._model.release() && request._terrain.release();
    }

    void NodeCreator::addNode( Scene& scene, const std::shared_ptr<AddedNode>& added )
    {
        if ( added->_inScene )
        {
            return;
        }

        const NodeKindInfo& info = GetNodeKindInfo( added->_kind );
        const SceneGraph& sceneGraph = *scene.sceneGraph();

        SceneGraphNode* parent = sceneGraph.findNodeByGUID( added->_parentGUID );
        if ( parent == nullptr && added->_wasAdded )
        {
            parent = sceneGraph.findNode( _ID( added->_parentName.c_str() ) );
        }
        if ( parent == nullptr )
        {
            showMessage( "ERROR: The node to add to is no longer in the scene", true );
            return;
        }
        if ( const char* reason = NodeKindBlockedReason( added->_kind, addContext( *parent ) ) )
        {
            showMessage( reason, true );
            return;
        }

        // The new node must not be in the way of its own placement
        const bool place = !added->_wasAdded && parent->parent() == nullptr;
        const float3 position = place ? viewedPoint( scene ) : VECTOR3_ZERO;

        string baseName = added->_name.empty() ? info._nodeName : added->_name.c_str();
        if ( added->_name.empty() && added->_kind == NodeKind::MODEL )
        {
            baseName = ResourcePath{ added->_source }.fileSystemPath().stem().string();
        }
        added->_name = UniqueNodeName( baseName, [&sceneGraph]( const std::string_view name )
        {
            return NodeNameTaken( sceneGraph, name );
        } );
        added->_parentGUID = parent->getGUID();
        added->_parentName = parent->name();
        if ( !added->_wasAdded && parent->usageContext() == NodeUsageContext::NODE_DYNAMIC )
        {
            added->_state.root().ensureChild( "static" ).setValue( false );
        }

        SceneGraphNode* node = scene.addNodeFromXML( SceneNodeEntry( added->_name, info._type ),
                                                     parent,
                                                     added->_state.root(),
                                                     XMLChildLoadPath( ADDED_NODE_LOAD_PATH, _addedCount++ ) );
        if ( node == nullptr )
        {
            showMessage( Util::StringFormat( "ERROR: Couldn't add [ {} ]", added->_name ), true );
            return;
        }
        added->_nodeGUID = node->getGUID();
        added->_inScene = true;
        _lastAddedGUID = added->_nodeGUID;

        if ( !added->_wasAdded )
        {
            if ( added->_kind == NodeKind::MODEL && node->usageContext() == NodeUsageContext::NODE_STATIC )
            {
                MakeSubmeshesSolid( *node );
            }
            if ( place )
            {
                PlaceNode( *node, info._placement, position );
            }
            added->_wasAdded = true;
            registerUndo( scene, added );
        }
        else if ( added->_kind == NodeKind::MODEL )
        {
            size_t nextState = 0u;
            LoadParts( *node, added->_partStates, nextState );
        }

        if ( added->_kind == NodeKind::DIRECTIONAL_LIGHT && scene.findSun() == nullptr )
        {
            scene.setSun( node->get<DirectionalLightComponent>() );
        }
        else if ( added->_kind == NodeKind::DIRECTIONAL_LIGHT || added->_kind == NodeKind::SKY )
        {
            scene.linkSkyAndSun();
        }

        selectNode( *node );
        Attorney::EditorNodeCreator::onNodeTransformEdited( _parent, *node );
        Attorney::EditorNodeCreator::registerUnsavedSceneChanges( _parent );
        showMessage( Util::StringFormat( "Added [ {} ] to [ {} ]", added->_name, parent->name() ), false );
    }

    void NodeCreator::removeNode( Scene& scene, AddedNode& added )
    {
        if ( !added._inScene )
        {
            return;
        }

        SceneGraph& sceneGraph = *scene.sceneGraph();
        SceneGraphNode* node = sceneGraph.findNodeByGUID( added._nodeGUID );
        if ( node == nullptr )
        {
            showMessage( Util::StringFormat( "[ {} ] was already removed", added._name ), true );
            return;
        }
        if ( HasAddedChildren( *node ) )
        {
            showMessage( Util::StringFormat( "[ {} ] stays: other nodes were added to it", added._name ), true );
            return;
        }

        XML::SaveSnapshot snapshot;
        node->saveToXML( {}, snapshot );
        if ( !snapshot._files.empty() )
        {
            added._state = MOV( snapshot._files.front()._document );
            added._partStates.clear();
            for ( size_t i = 1u; i < snapshot._files.size(); ++i )
            {
                added._partStates.push_back( MOV( snapshot._files[i]._document ) );
            }
        }
        added._name = node->name();
        if ( const SceneGraphNode* parent = node->parent() )
        {
            added._parentGUID = parent->getGUID();
            added._parentName = parent->name();
        }

        if ( sceneGraph.removeNode( added._nodeGUID, true ) )
        {
            added._inScene = false;
            Attorney::EditorNodeCreator::registerUnsavedSceneChanges( _parent );
        }
    }

    void NodeCreator::registerUndo( const Scene& scene, const std::shared_ptr<AddedNode>& added )
    {
        UndoEntry<bool> undo = {};
        undo._name = Util::StringFormat( "Add {}", added->_name );
        undo._ownerGUID = scene.getGUID();
        undo._oldVal = false;
        undo._newVal = true;
        undo._dataSetter = [this, added]( const bool& inScene )
        {
            if ( inScene )
            {
                queueAdd( added );
            }
            else
            {
                _requests.push_back( { ._node = added, ._add = false } );
            }
        };
        _parent.registerUndoEntry( undo );
    }

    void NodeCreator::selectNode( SceneGraphNode& node ) const
    {
        ProjectManager* projectManager = _parent.context().kernel().projectManager().get();
        if ( projectManager->resetSelection( 0, false ) )
        {
            projectManager->setSelected( 0, { &node }, false );
            Attorney::EditorNodeCreator::clearSelectedCamera( _parent );
        }
    }

    void NodeCreator::AddGeometryBounds( const SceneGraphNode& node, const mat4<F32>& nodeMatrix, BoundingBox& boundsInOut )
    {
        const SceneNodeType type = node.getNode().type();
        // Skinned parts are drawn where their bones are
        if ( IsPrimitive( type ) || ( type == SceneNodeType::TYPE_SUBMESH && node.getNode<SubMesh>().boneCount() == 0u ) )
        {
            BoundingBox bounds = node.getNode().getBounds();
            bounds.transform( nodeMatrix );
            boundsInOut.add( bounds );
        }

        const SceneGraphNode::ChildContainer& children = node.getChildren();
        SharedLock<SharedMutex> r_lock( children._lock );
        for ( U32 i = 0u; i < children._count; ++i )
        {
            const SceneGraphNode& child = *children._data[i];
            if ( const TransformComponent* transform = child.get<TransformComponent>() )
            {
                AddGeometryBounds( child, GetMatrix( Attorney::TransformComponentNodeCreator::PendingLocalValues( *transform ) ) * nodeMatrix, boundsInOut );
            }
        }
    }

    void NodeCreator::PlaceNode( const SceneGraphNode& node, const NodePlacement placement, const float3& position )
    {
        if ( placement == NodePlacement::TEMPLATE )
        {
            return;
        }

        TransformComponent* transform = node.get<TransformComponent>();
        TransformValues values = Attorney::TransformComponentNodeCreator::PendingLocalValues( *transform );
        values._translation = position;
        if ( placement == NodePlacement::RAISED )
        {
            values._translation.y += RAISED_HEIGHT;
        }
        else if ( placement == NodePlacement::RESTING )
        {
            BoundingBox bounds;
            bounds.reset();
            AddGeometryBounds( node, GetMatrix( { ._orientation = values._orientation, ._scale = values._scale } ), bounds );
            if ( bounds._min.y <= bounds._max.y )
            {
                values._translation.y -= bounds._min.y;
            }
        }
        transform->setTransform( values );
    }

    float3 NodeCreator::viewedPoint( const Scene& scene )
    {
        const Camera* camera = Attorney::EditorNodeCreator::sceneViewCamera( _parent );
        if ( camera == nullptr )
        {
            return VECTOR3_ZERO;
        }

        const CameraSnapshot& snapshot = camera->snapshot();
        const float3 direction = Normalized( (snapshot._invViewMatrix * float4{ 0.f, 0.f, -1.f, 0.f }).xyz );

        constexpr SceneNodeType ignoredTypes[] = {
            SceneNodeType::TYPE_SKY,
            SceneNodeType::TYPE_INFINITEPLANE,
            SceneNodeType::TYPE_PARTICLE_EMITTER,
            SceneNodeType::TYPE_VEGETATION
        };
        SGNIntersectionParams params{};
        params._ray = Ray{ snapshot._eye, direction };
        params._range = { 0.f, MAX_SURFACE_DISTANCE };
        params._ignoredTypes = ignoredTypes;
        params._ignoredTypesCount = std::size( ignoredTypes );
        params._includeTransformNodes = false;

        F32 distance = MAX_SURFACE_DISTANCE;
        bool found = false;
        if ( scene.sceneGraph()->intersect( params, _rayHits, _rayScratch ) )
        {
            const auto hit = std::ranges::find_if( _rayHits, []( const SGNRayResult& result ) { return !result.inside; } );
            if ( hit != _rayHits.end() )
            {
                distance = hit->dist;
                found = true;
            }
        }

        for ( const SceneGraphNode* plane : scene.sceneGraph()->getNodesByType( SceneNodeType::TYPE_INFINITEPLANE ) )
        {
            const F32 height = plane->get<TransformComponent>()->getWorldPosition().y - snapshot._eye.y;
            const F32 planeDistance = IS_ZERO( direction.y ) ? -1.f : height / direction.y;
            if ( planeDistance > 0.f && planeDistance < distance )
            {
                distance = planeDistance;
                found = true;
            }
        }

        return snapshot._eye + direction * (found ? distance : FREE_DISTANCE);
    }

    void NodeCreator::reset()
    {
        for ( size_t i = 0u; i < _requests.size(); )
        {
            _requests[i]._node.reset();
            if ( ReleaseResource( _requests[i] ) )
            {
                _requests.erase( _requests.begin() + i );
            }
            else
            {
                ++i;
            }
        }
    }

    void NodeCreator::showMessage( const std::string_view message, const bool error ) const
    {
        _parent.showStatusMessage( message, Time::SecondsToMilliseconds<F32>( 3.f ), error );
    }
}
