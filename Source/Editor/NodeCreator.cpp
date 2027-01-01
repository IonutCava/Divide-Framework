// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/NodeCreator.h"

#include "Editor/Headers/Editor.h"
#include "Editor/Widgets/DockedWindows/Headers/ContentExplorerWindow.h"

#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourcePreload.h"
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
#include "Utility/Headers/Localization.h"
#include "Utility/Headers/XMLParser.h"

#include <set>

namespace Divide
{
    namespace
    {
        constexpr U64 ADDED_NODE_LOAD_PATH = _ID( "EditorAddedNodes" );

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

        struct SavedPart
        {
            SceneGraphNode* _node = nullptr;
            U32 _depth = 0u;
        };

        /// In the order in which SceneGraphNode::saveToXML writes a file for each of them
        void CollectSavedParts( const SceneGraphNode& node, const U32 depth, vector<SavedPart>& partsOut )
        {
            const SceneGraphNode::ChildContainer& children = node.getChildren();
            SharedLock<SharedMutex> r_lock( children._lock );
            for ( size_t i = 0u; i < children._data.size(); ++i )
            {
                SceneGraphNode* child = children.authoredAt( i );
                if ( child->serialize() && !child->simulationSpawned() )
                {
                    partsOut.push_back( { ._node = child, ._depth = depth } );
                    CollectSavedParts( *child, depth + 1u, partsOut );
                }
            }
        }
    }

    namespace
    {
        using SavedFiles = std::set<string, FileNameLess>;

        /// Includes nodes that gameplay removed and Stop brings back. The body can take the lock of the children
        template<typename Body>
        void ForEachChild( const SceneGraphNode& parent, const NodeSaveLocation& location, Body&& body )
        {
            vector<SceneGraphNode*> nodes;
            {
                const SceneGraphNode::ChildContainer& children = parent.getChildren();
                SharedLock<SharedMutex> r_lock( children._lock );
                nodes.reserve( children._data.size() );
                for ( size_t i = 0u; i < children._data.size(); ++i )
                {
                    nodes.push_back( children.authoredAt( i ) );
                }
            }

            hashMap<U64, U32> generatedOccurrences;
            for ( SceneGraphNode* child : nodes )
            {
                const U32 occurrence = child->generated() ? generatedOccurrences[child->nameHash()]++ : 0u;
                body( *child, location.child( child->name().c_str(), child->generated(), occurrence ) );
            }
        }

        /// "Save Changes" also writes a node that gameplay added or whose parent isn't saved, so those count too
        void CollectSavedFiles( const SceneGraphNode& parent,
                                const NodeSaveLocation& location,
                                const SceneGraphNode& skipped,
                                SavedFiles& filesOut )
        {
            const auto collect = [&skipped, &filesOut]( const SceneGraphNode& child,
                                                        const NodeSaveLocation& childLocation )
            {
                if ( &child == &skipped )
                {
                    return;
                }
                if ( child.serialize() )
                {
                    filesOut.insert( childLocation.fileName() );
                }
                CollectSavedFiles( child, childLocation, skipped, filesOut );
            };
            ForEachChild( parent, location, collect );
        }

        /// Loading finds these by the names that their model gives them
        [[nodiscard]] bool IsModelPart( const SceneGraphNode& node )
        {
            return node.generated() || node.getNode().type() == SceneNodeType::TYPE_SUBMESH;
        }

        struct ModelNames
        {
            std::string_view _old;
            std::string_view _new;
        };

        /// The name that Mesh::addSubMeshNode gives the part once its model has the new name
        [[nodiscard]] Str<64> PartName( const SceneGraphNode& part, const ModelNames& model )
        {
            const std::string_view name = part.name().c_str();
            const bool isNamedAfterModel = !part.generated() &&
                                           name.starts_with( model._old ) &&
                                           name.substr( model._old.size() ).starts_with( '_' );
            return isNamedAfterModel
                       ? Util::StringFormat<Str<64>>( "{}{}", model._new, name.substr( model._old.size() ) )
                       : part.name();
        }

        void RenameParts( const SceneGraphNode& parent, const ModelNames& model )
        {
            const auto renamePart = [&model]( SceneGraphNode& child, const NodeSaveLocation& )
            {
                if ( IsModelPart( child ) )
                {
                    child.rename( PartName( child, model ) );
                    RenameParts( child, model );
                }
            };
            ForEachChild( parent, {}, renamePart );
        }

        [[nodiscard]] bool IsSameFile( const string& lhs, const string& rhs )
        {
            constexpr FileNameLess less{};
            return !less( lhs, rhs ) && !less( rhs, lhs );
        }

        /// Whether another node has the file that would save the node, or a part of it if it is a model
        [[nodiscard]] bool HasTakenFile( const SceneGraphNode& node,
                                         const NodeSaveLocation& location,
                                         const ModelNames& model,
                                         const SavedFiles& files )
        {
            bool taken = node.serialize() && files.contains( location.fileName() );
            const auto checkPart = [&node, &location, &model, &files, &taken]( const SceneGraphNode& child,
                                                                               const NodeSaveLocation& childLocation )
            {
                if ( taken || !IsModelPart( child ) )
                {
                    return;
                }
                const Str<64> name = PartName( child, model );
                const NodeSaveLocation partLocation = child.generated() ? childLocation
                                                                        : location.child( name.c_str(), false, 0u );
                const bool sharesFile = node.serialize() && child.serialize() &&
                                        IsSameFile( location.fileName(), partLocation.fileName() );
                taken = sharesFile || HasTakenFile( child, partLocation, model, files );
            };
            ForEachChild( node, location, checkPart );
            return taken;
        }

        /// Takes the files of the node and of its parts if it is a model
        void ReserveFiles( const SceneGraphNode& node, const NodeSaveLocation& location, SavedFiles& filesInOut )
        {
            if ( node.serialize() )
            {
                filesInOut.insert( location.fileName() );
            }
            const auto reservePart = [&filesInOut]( const SceneGraphNode& child, const NodeSaveLocation& childLocation )
            {
                if ( IsModelPart( child ) )
                {
                    ReserveFiles( child, childLocation, filesInOut );
                }
            };
            ForEachChild( node, location, reservePart );
        }

        /// The files of a model part are reserved with its model
        void SeparateFiles( const SceneGraph& sceneGraph,
                            SceneGraphNode& nodeInOut,
                            const NodeSaveLocation& parentLocation,
                            NodeSaveLocation location,
                            SavedFiles& filesInOut )
        {
            const Str<64> oldName = nodeInOut.name();
            const std::string_view oldView = oldName.c_str();
            if ( !IsModelPart( nodeInOut ) &&
                 HasTakenFile( nodeInOut, location, { ._old = oldView, ._new = oldView }, filesInOut ) )
            {
                const SceneGraphNode& parent = *nodeInOut.parent();
                const auto isTaken = [&sceneGraph, &nodeInOut, &parent, &parentLocation, &filesInOut, oldView](
                                         const std::string_view name )
                {
                    const NodeSaveLocation renamed = parentLocation.child( name, false, 0u );
                    return NodeCreator::IsNameTaken( sceneGraph, parent, name ) ||
                           HasTakenFile( nodeInOut, renamed, { ._old = oldView, ._new = name }, filesInOut );
                };
                const Str<64> newName = UniqueNodeName( oldView, isTaken );
                nodeInOut.rename( newName );
                RenameParts( nodeInOut, { ._old = oldView, ._new = newName.c_str() } );
                location = parentLocation.child( nodeInOut.name().c_str(), false, 0u );
            }

            if ( !IsModelPart( nodeInOut ) )
            {
                ReserveFiles( nodeInOut, location, filesInOut );
            }
            const auto separate = [&sceneGraph, &location, &filesInOut]( SceneGraphNode& child,
                                                                         const NodeSaveLocation& childLocation )
            {
                SeparateFiles( sceneGraph, child, location, childLocation, filesInOut );
            };
            ForEachChild( nodeInOut, location, separate );
        }
    }

    struct NodeCreator::AddedNode
    {
        struct Part
        {
            XML::Document _state;
            Str<64> _name;
            I64 _nodeGUID = -1;
            U32 _depth = 0u;
        };

        XML::Document _state; ///< A node file: the template, or what Undo took out of the scene
        vector<Part> _parts; ///< Models only, filled by Undo
        string _source; ///< Model path or terrain folder
        Str<64> _name;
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

    SceneGraphNode* NodeCreator::selectedNode() const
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
        return selected != nullptr && selected->parent() != nullptr ? selected : nullptr;
    }

    SceneGraphNode* NodeCreator::targetParent() const
    {
        if ( SceneGraphNode* selected = _addToRoot ? nullptr : selectedNode() )
        {
            return selected;
        }
        Scene* scene = Attorney::EditorNodeCreator::activeScene( _parent );
        return scene != nullptr ? scene->sceneGraph()->getRoot() : nullptr;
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
            ._parentIsSaved = parent.savedWithScene(),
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
            showMessage( Util::StringFormat( LOCALE_TEXT( "EDITOR_ADD_NODE_ERR_READ_TEMPLATE" ), templatePath.string() ), true );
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
            showMessage( Util::StringFormat( LOCALE_TEXT( "EDITOR_ADD_NODE_LOADING" ), modelPath ), false );
        }
    }

    void NodeCreator::addTerrain( const std::string_view folder, const std::string_view name, const I64 parentGUID )
    {
        const Scene*                     scene = Attorney::EditorNodeCreator::activeScene( _parent );
        const std::shared_ptr<AddedNode> added = scene != nullptr ? createFromTemplate( NodeKind::TERRAIN, parentGUID ) : nullptr;
        if ( added != nullptr )
        {
            const SceneGraph&     sceneGraph = *scene->sceneGraph();
            const SceneGraphNode* parent     = sceneGraph.findNodeByGUID( parentGUID );
            added->_source = folder;
            added->_name = UniqueNodeName( name, [&sceneGraph, parent]( const std::string_view taken )
            {
                return IsNameTaken( sceneGraph, parent != nullptr ? *parent : *sceneGraph.getRoot(), taken );
            } );
            added->_state.root().ensureChild( "descriptor" ).setText( folder );
            queueAdd( added );
            showMessage( Util::StringFormat( LOCALE_TEXT( "EDITOR_ADD_NODE_LOADING" ), folder ), false );
        }
    }

    void NodeCreator::queueAdd( const std::shared_ptr<AddedNode>& added )
    {
        using AssetState = RequestQueue::AssetState;
        const bool needsAsset = added->_kind == NodeKind::MODEL || added->_kind == NodeKind::TERRAIN;
        _requests.push( { ._node        = added,
                          ._assetState  = needsAsset ? AssetState::NOT_REQUESTED : AssetState::READY,
                          ._fromHistory = added->_wasAdded } );
    }

    void NodeCreator::processRequests()
    {
        if ( _requests.empty() )
        {
            return;
        }

        Scene* scene = Attorney::EditorNodeCreator::activeScene( _parent );
        // Nodes wait while the editor is hidden or a dialog needs the selected node
        const bool canApply = scene != nullptr &&
                              _parent.running() &&
                              scene->getState() == ResourceState::RES_LOADED &&
                              _parent.simulationState() != SimulationState::PLAYING &&
                              !Attorney::EditorNodeCreator::needsSelection( _parent );

        const auto load = [this]( const std::shared_ptr<AddedNode>& added ) -> NodeAsset
        {
            if ( added->_kind == NodeKind::MODEL )
            {
                return { ._model = ContentExplorerWindow::LoadModel( added->_source, _loadTasks ) };
            }
            // The scene loads the terrain under the name of its node
            auto descriptor = TerrainResourceDescriptor( added->_state.root(), added->_name.c_str(), 0u );
            if ( !descriptor )
            {
                return {};
            }
            descriptor->waitForReady( false );
            return { ._terrain = CreateResource( *descriptor, _loadTasks ) };
        };
        const auto inspect = [this]( const NodeAsset& asset )
        {
            const bool isModel = asset._model != INVALID_HANDLE<Mesh>;
            switch ( isModel ? GetPreloadState( asset._model, _loadTasks ) : GetPreloadState( asset._terrain, _loadTasks ) )
            {
                case PreloadState::LOADING: return RequestQueue::AssetState::LOADING;
                case PreloadState::READY:   return RequestQueue::AssetState::READY;
                case PreloadState::FAILED:  break;
            }
            return RequestQueue::AssetState::FAILED;
        };
        const auto apply = [this, scene]( const RequestQueue::Request& request )
        {
            applyRequest( *scene, request );
        };
        const auto release = []( NodeAsset& asset )
        {
            DestroyResource( asset._model );
            DestroyResource( asset._terrain );
        };
        _requests.process( canApply, load, inspect, apply, release );
    }

    void NodeCreator::applyRequest( Scene& scene, const RequestQueue::Request& request )
    {
        AddedNode& added = *request._node;
        if ( !request._add )
        {
            removeNode( scene, added );
            return;
        }
        if ( request._assetState == RequestQueue::AssetState::FAILED )
        {
            showMessage( Util::StringFormat( LOCALE_TEXT( "EDITOR_ADD_NODE_ERR_LOAD" ), added._source ), true );
            return;
        }

        if ( added._kind == NodeKind::MODEL && !added._wasAdded )
        {
            added._state.root().ensureChild( "static" ).setValue( Get( request._asset._model )->animationCount() == 0u );
        }
        addNode( scene, request._node );
    }

    void NodeCreator::addNode( Scene& scene, const std::shared_ptr<AddedNode>& added )
    {
        const SceneGraph& sceneGraph = *scene.sceneGraph();
        if ( added->_inScene )
        {
            if ( sceneGraph.findNodeByGUID( added->_nodeGUID ) == nullptr )
            {
                showMessage( Util::StringFormat( LOCALE_TEXT( "EDITOR_ADD_NODE_DELETED_CANNOT_READD" ), added->_name ), true );
            }
            return;
        }

        const NodeKindInfo& info = GetNodeKindInfo( added->_kind );
        SceneGraphNode* parent = sceneGraph.findNodeByGUID( currentGUID( added->_parentGUID ) );
        if ( parent == nullptr )
        {
            showMessage( LOCALE_TEXT( "EDITOR_ADD_NODE_PARENT_GONE" ), true );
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
        added->_name = UniqueNodeName( baseName, [&sceneGraph, parent]( const std::string_view name )
        {
            return IsNameTaken( sceneGraph, *parent, name );
        } );
        added->_parentGUID = parent->getGUID();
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
            showMessage( Util::StringFormat( LOCALE_TEXT( "EDITOR_ADD_NODE_ERR_ADD" ), added->_name ), true );
            return;
        }
        if ( added->_wasAdded )
        {
            _replacedGUIDs.emplace_back( added->_nodeGUID, node->getGUID() );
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
            vector<SavedPart> parts;
            CollectSavedParts( *node, 0u, parts );
            const auto samePart = []( const SavedPart& part, const AddedNode::Part& saved )
            {
                return part._depth == saved._depth && part._node->name() == saved._name;
            };
            if ( std::ranges::equal( parts, added->_parts, samePart ) )
            {
                for ( size_t i = 0u; i < parts.size(); ++i )
                {
                    parts[i]._node->loadFromXML( added->_parts[i]._state.root() );
                    _replacedGUIDs.emplace_back( added->_parts[i]._nodeGUID, parts[i]._node->getGUID() );
                }
            }
            else
            {
                Console::warnfn( LOCALE_STR( "WARN_SCENE_REDONE_MODEL_CHANGED" ), added->_source );
            }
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
        showMessage( Util::StringFormat( LOCALE_TEXT( "EDITOR_ADD_NODE_ADDED" ), added->_name, parent->name() ), false );
    }

    void NodeCreator::removeNode( Scene& scene, AddedNode& added )
    {
        SceneGraph& sceneGraph = *scene.sceneGraph();
        SceneGraphNode* node = added._inScene ? sceneGraph.findNodeByGUID( added._nodeGUID ) : nullptr;
        if ( node == nullptr )
        {
            showMessage( Util::StringFormat( LOCALE_TEXT( "EDITOR_ADD_NODE_GONE" ), added._name ), true );
            return;
        }
        if ( HasAddedChildren( *node ) )
        {
            showMessage( Util::StringFormat( LOCALE_TEXT( "EDITOR_ADD_NODE_HAS_CHILDREN" ), added._name ), true );
            return;
        }

        XML::SaveSnapshot snapshot;
        node->saveToXML( {}, snapshot );
        if ( !snapshot._files.empty() )
        {
            added._state = MOV( snapshot._files.front()._document );
            added._parts.clear();
            vector<SavedPart> parts;
            CollectSavedParts( *node, 0u, parts );
            for ( size_t i = 1u; i < snapshot._files.size() && i <= parts.size(); ++i )
            {
                const SavedPart& part = parts[i - 1u];
                added._parts.push_back( { ._state    = MOV( snapshot._files[i]._document ),
                                          ._name     = part._node->name(),
                                          ._nodeGUID = part._node->getGUID(),
                                          ._depth    = part._depth } );
            }
        }
        added._name = node->name();
        if ( const SceneGraphNode* parent = node->parent() )
        {
            added._parentGUID = parent->getGUID();
        }

        if ( sceneGraph.removeNode( added._nodeGUID, true ) )
        {
            added._inScene = false;
            Attorney::EditorNodeCreator::registerUnsavedSceneChanges( _parent );
        }
    }

    bool NodeCreator::IsNameTaken( const SceneGraph& sceneGraph, const SceneGraphNode& parent, const std::string_view name )
    {
        const string fileName = parent.saveLocation().child( name, false, 0u ).fileName();
        // File names ignore case on some systems. Those of generated nodes are always unique
        const auto isTakenBy = [name, &fileName]( const SceneGraphNode* node )
        {
            return Util::CompareIgnoreCase( node->name().c_str(), name ) ||
                   ( !node->generated() && Util::CompareIgnoreCase( node->saveFileName(), fileName ) );
        };

        for ( U16 i = 0u; i < to_base( SceneNodeType::COUNT ); ++i )
        {
            if ( std::ranges::any_of( sceneGraph.getNodesByType( static_cast<SceneNodeType>( i ) ), isTakenBy ) )
            {
                return true;
            }
        }
        return false;
    }

    void NodeCreator::SeparateSavedFiles( const SceneGraph& sceneGraph, SceneGraphNode& movedInOut )
    {
        const SceneGraphNode& root = *sceneGraph.getRoot();
        SavedFiles files;
        CollectSavedFiles( root, root.saveLocation(), movedInOut, files );
        const NodeSaveLocation location = movedInOut.saveLocation();
        if ( IsModelPart( movedInOut ) )
        {
            ReserveFiles( movedInOut, location, files );
        }
        SeparateFiles( sceneGraph, movedInOut, movedInOut.parent()->saveLocation(), location, files );
    }

    I64 NodeCreator::currentGUID( I64 nodeGUID ) const noexcept
    {
        for ( const auto& [oldGUID, newGUID] : _replacedGUIDs )
        {
            nodeGUID = nodeGUID == oldGUID ? newGUID : nodeGUID;
        }
        return nodeGUID;
    }

    void NodeCreator::registerUndo( const Scene& scene, const std::shared_ptr<AddedNode>& added )
    {
        UndoEntry<bool> undo = {};
        undo._name = Util::StringFormat( LOCALE_TEXT( "EDITOR_ADD_NODE_UNDO_ADD" ), added->_name );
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
                _requests.push( { ._node = added, ._add = false, ._fromHistory = true } );
            }
        };
        undo._undoBlockedReason = [this, added]() -> string
        {
            const Scene* activeScene = Attorney::EditorNodeCreator::activeScene( _parent );
            const SceneGraphNode* node = activeScene != nullptr ? activeScene->sceneGraph()->findNodeByGUID( added->_nodeGUID ) : nullptr;
            return node != nullptr && HasAddedChildren( *node ) ? Util::StringFormat( LOCALE_TEXT( "EDITOR_ADD_NODE_UNDO_BLOCKED_CHILDREN" ), node->name() ) : string{};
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
            values._translation.y += Config::Editor::NEW_NODE_RAISED_HEIGHT;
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
        params._range = { 0.f, Config::Editor::NEW_NODE_MAX_DISTANCE };
        params._ignoredTypes = ignoredTypes;
        params._ignoredTypesCount = std::size( ignoredTypes );
        params._includeTransformNodes = false;

        F32 distance = Config::Editor::NEW_NODE_MAX_DISTANCE;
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

        return snapshot._eye + direction * (found ? distance : Config::Editor::NEW_NODE_FREE_DISTANCE);
    }

    void NodeCreator::cancel() noexcept
    {
        _requests.cancel();
    }

    void NodeCreator::showMessage( const std::string_view message, const bool error ) const
    {
        _parent.showStatusMessage( message, Time::SecondsToMilliseconds<F32>( 3.f ), error );
    }
}
