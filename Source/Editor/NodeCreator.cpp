// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/NodeCreator.h"
#include "Headers/NodeNames.h"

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

        /// Loading finds these by the names that their model gives them
        [[nodiscard]] bool IsModelPart( const SceneGraphNode& node )
        {
            return node.generated() || node.getNode().type() == SceneNodeType::TYPE_SUBMESH;
        }

        /// The node and those below it that the scene saves, without the parts of models
        void CollectGUIDs( const SceneGraphNode& node, vector<I64>& guidsOut )
        {
            if ( !IsModelPart( node ) && node.serialize() && !node.simulationSpawned() )
            {
                guidsOut.push_back( node.getGUID() );
            }
            const SceneGraphNode::ChildContainer& children = node.getChildren();
            SharedLock<SharedMutex> r_lock( children._lock );
            for ( size_t i = 0u; i < children._data.size(); ++i )
            {
                CollectGUIDs( *children.authoredAt( i ), guidsOut ); // Stop brings back what gameplay removed
            }
        }

        /// True for what models, skies and terrains add themselves, unless it was moved to another node
        [[nodiscard]] bool IsOwnPart( const SceneGraphNode& node )
        {
            if ( IsModelPart( node ) )
            {
                return true;
            }
            if ( node.serialize() || !node.persistOnReset() )
            {
                return false;
            }
            const SceneNodeType   type   = node.getNode().type();
            const SceneGraphNode& parent = *node.parent();
            switch ( parent.getNode().type() )
            {
                case SceneNodeType::TYPE_SKY:        return type == SceneNodeType::TYPE_SPHERE_3D;
                case SceneNodeType::TYPE_TERRAIN:    return type == SceneNodeType::TYPE_TRANSFORM && !node.HasComponents( ComponentType::UNIT );
                case SceneNodeType::TYPE_VEGETATION: return type == SceneNodeType::TYPE_MESH;
                case SceneNodeType::TYPE_TRANSFORM:  return type == SceneNodeType::TYPE_VEGETATION && !parent.serialize() &&
                                                            parent.parent()->getNode().type() == SceneNodeType::TYPE_TERRAIN;
                default:                             return false;
            }
        }

        void CollectLostChildren( const SceneGraphNode& node, const bool isSaved, vector<const SceneGraphNode*>& lostOut )
        {
            const SceneGraphNode::ChildContainer& children = node.getChildren();
            SharedLock<SharedMutex> r_lock( children._lock );
            for ( size_t i = 0u; i < children._data.size(); ++i )
            {
                const SceneGraphNode* child = children.authoredAt( i );
                const bool childIsSaved = isSaved && child->serialize() && !child->simulationSpawned();
                if ( !childIsSaved && !IsOwnPart( *child ) )
                {
                    lostOut.push_back( child );
                }
                CollectLostChildren( *child, childIsSaved, lostOut );
            }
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

        void LoadModelAsset( const std::string_view modelPath, std::atomic_uint& loadTasks, NodeAssets& assetsOut )
        {
            const Handle<Mesh> model = ContentExplorerWindow::LoadModel( string{ modelPath }, loadTasks );
            if ( model != INVALID_HANDLE<Mesh> )
            {
                assetsOut._models.push_back( model );
            }
        }

        /// The scene loads a terrain under the name of its node
        void LoadTerrainAsset( const XML::Node& state, const Str<64>& nodeName, std::atomic_uint& loadTasks, NodeAssets& assetsOut )
        {
            auto descriptor = TerrainResourceDescriptor( state, nodeName.c_str(), 0u );
            if ( !descriptor )
            {
                return;
            }
            descriptor->waitForReady( false );
            const Handle<Terrain> terrain = CreateResource( *descriptor, loadTasks );
            if ( terrain != INVALID_HANDLE<Terrain> )
            {
                assetsOut._terrains.push_back( terrain );
            }
        }

        void LoadAssets( const XML::SceneNode& captured, std::atomic_uint& loadTasks, NodeAssets& assetsOut )
        {
            const XML::Node state = captured.snapshot->_document.root();
            if ( captured.typeHash == _ID( "MESH" ) )
            {
                LoadModelAsset( state.child( "model" ).text(), loadTasks, assetsOut );
            }
            else if ( captured.typeHash == _ID( "TERRAIN" ) )
            {
                LoadTerrainAsset( state, captured.name, loadTasks, assetsOut );
            }
            for ( const XML::SceneNode& child : captured.children )
            {
                LoadAssets( child, loadTasks, assetsOut );
            }
        }

        /// Case doesn't count, as in file names on some systems
        [[nodiscard]] bool IsSameName( const string& lhs, const string& rhs )
        {
            constexpr FileNameLess less{};
            return !less( lhs, rhs ) && !less( rhs, lhs );
        }

        /// The files of generated nodes are always unique
        [[nodiscard]] bool IsSavedAs( const SceneGraphNode& node, const string& fileName )
        {
            return !node.generated() && IsSameName( node.saveFileName(), fileName );
        }

        [[nodiscard]] SceneGraphNode* FindRestored( const SceneGraphNode& parent, const XML::SceneNode& captured )
        {
            const SceneGraphNode::ChildContainer& children = parent.getChildren();
            SharedLock<SharedMutex> r_lock( children._lock );
            U32 sameNameIndex = 0u;
            for ( U32 i = 0u; i < children._count; ++i )
            {
                SceneGraphNode* child = children._data[i];
                if ( child->name() == captured.name &&
                     child->generated() == captured.generated &&
                     sameNameIndex++ == captured.sameNameIndex )
                {
                    return child;
                }
            }
            return nullptr;
        }

        [[nodiscard]] bool IsBelowOneOf( const SceneGraphNode& node, const std::span<const I64> nodeGUIDs )
        {
            const SceneGraphNode* above = node.parent();
            while ( above != nullptr && std::ranges::find( nodeGUIDs, above->getGUID() ) == nodeGUIDs.end() )
            {
                above = above->parent();
            }
            return above != nullptr;
        }

        /// Null if the scene has room for a copy of everything in the nodes.
        /// Looks from below: the caller may be drawing the hierarchy, which holds the locks of the children
        [[nodiscard]] const char* CopyLimitReason( const SceneGraph& sceneGraph, const std::span<const I64> nodeGUIDs, NodeAddContext context )
        {
            const vector<const SceneGraphNode*> nodes = sceneGraph.authoredNodes();
            for ( U8 i = 0u; i < to_base( NodeKind::COUNT ); ++i )
            {
                const NodeKind      kind = static_cast<NodeKind>( i );
                const NodeKindInfo& info = GetNodeKindInfo( kind );
                if ( info._limit == NodeKindLimit::NONE )
                {
                    continue;
                }
                for ( const SceneGraphNode* node : nodes )
                {
                    const bool isCopied = node->getNode().type() == info._type &&
                                          ( IsBelowOneOf( *node, nodeGUIDs ) ||
                                            std::ranges::find( nodeGUIDs, node->getGUID() ) != nodeGUIDs.end() );
                    if ( !isCopied )
                    {
                        continue;
                    }
                    if ( const char* reason = NodeKindBlockedReason( kind, context ) )
                    {
                        return reason;
                    }
                    context._waterBodies += info._type == SceneNodeType::TYPE_WATER ? 1u : 0u;
                }
            }
            return nullptr;
        }
    }

    namespace
    {
        using SavedFiles = std::set<string, FileNameLess>;
        using OtherNames = std::set<string, FileNameLess>;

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

        /// The node and everything below it, parents first
        [[nodiscard]] vector<SceneGraphNode*> WithAllBelow( SceneGraphNode& node )
        {
            vector<SceneGraphNode*> nodes{ &node };
            const auto addChild = [&nodes]( SceneGraphNode& child, const NodeSaveLocation& )
            {
                nodes.push_back( &child );
            };
            for ( size_t i = 0u; i < nodes.size(); ++i )
            {
                ForEachChild( *nodes[i], {}, addChild );
            }
            return nodes;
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

        struct ModelNames
        {
            std::string_view _old;
            std::string_view _new;
        };

        [[nodiscard]] Str<64> PartName( const SceneGraphNode& part, const ModelNames& model )
        {
            return part.generated() ? part.name() : RenamedPart( part.name().c_str(), model._old, model._new );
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

        /// True for the model itself too
        [[nodiscard]] bool IsPartOf( const SceneGraphNode& node, const SceneGraphNode& model )
        {
            const SceneGraphNode* owner = &node;
            while ( owner != &model && IsModelPart( *owner ) )
            {
                owner = owner->parent();
            }
            return owner == &model;
        }

        /// Models repeat the names of the nodes that they generate, so those don't count
        [[nodiscard]] bool HasTakenPartName( const SceneGraphNode& parent, const ModelNames& model, const OtherNames& others )
        {
            bool taken = false;
            const auto checkPart = [&model, &others, &taken]( const SceneGraphNode& child, const NodeSaveLocation& )
            {
                if ( !taken && IsModelPart( child ) )
                {
                    taken = ( !child.generated() && others.contains( PartName( child, model ).c_str() ) ) ||
                            HasTakenPartName( child, model, others );
                }
            };
            ForEachChild( parent, {}, checkPart );
            return taken;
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
                                        IsSameName( location.fileName(), partLocation.fileName() );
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

        void RenameNode( const SceneGraph& sceneGraph,
                         SceneGraphNode& nodeInOut,
                         const NodeSaveLocation& parentLocation,
                         const std::string_view name,
                         const SavedFiles& otherFiles )
        {
            const Str<64> oldName = nodeInOut.name();
            const std::string_view oldView = oldName.c_str();
            const SceneGraphNode& parent = *nodeInOut.parent();
            OtherNames otherNames;
            for ( const SceneGraphNode* other : sceneGraph.authoredNodes() )
            {
                if ( !IsPartOf( *other, nodeInOut ) )
                {
                    otherNames.insert( other->name().c_str() );
                }
            }
            const auto isTaken = [&sceneGraph, &nodeInOut, &parent, &parentLocation, &otherFiles, &otherNames, oldView](
                                     const std::string_view candidate )
            {
                const NodeSaveLocation location = parentLocation.child( candidate, false, 0u );
                const ModelNames names{ ._old = oldView, ._new = candidate };
                return NodeCreator::IsNameTaken( sceneGraph, parent, candidate, &nodeInOut ) ||
                       HasTakenPartName( nodeInOut, names, otherNames ) ||
                       HasTakenFile( nodeInOut, location, names, otherFiles );
            };
            const Str<64> newName = isTaken( name ) ? UniqueCopyName( name, isTaken ) : UniqueNodeName( name, isTaken );
            nodeInOut.rename( newName );
            RenameParts( nodeInOut, { ._old = oldView, ._new = newName.c_str() } );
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
                RenameNode( sceneGraph, nodeInOut, parentLocation, oldView, filesInOut );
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

    struct NodeCreator::NewNode
    {
        XML::Document _state;  ///< The template
        string        _source; ///< Model path or terrain folder
        Str<64>       _name;
        I64           _parentGUID = -1;
        NodeKind      _kind       = NodeKind::EMPTY;
    };

    struct NodeCreator::NodeGroup
    {
        struct Entry
        {
            XML::SceneNode _captured; ///< Only while the node is out of the scene
            Str<64>        _name;
            vector<I64>    _addedGUIDs; ///< The node and those below it when it was added, for Undo to compare
            I64            _nodeGUID   = -1;
            I64            _parentGUID = -1;
            bool           _inScene    = true;
        };

        vector<Entry> _entries;
        vector<I64>   _lostGUIDs; ///< What Undo can't bring back, as the user knows
        bool          _inHistory = false;
    };

    struct NodeCreator::Renaming
    {
        vector<NodeState> _states; ///< From before the change
        Str<64>           _newName;
        I64               _nodeGUID  = -1;
        bool              _inHistory = false;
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
        const vector<const SceneGraphNode*> nodes = parent.sceneGraph()->authoredNodes();
        const auto typeOf = []( const SceneGraphNode* node ) { return node->getNode().type(); };
        const auto count  = [&nodes, &typeOf]( const SceneNodeType type )
        {
            return to_size( std::ranges::count( nodes, type, typeOf ) );
        };
        return NodeAddContext
        {
            ._skies = count( SceneNodeType::TYPE_SKY ),
            ._terrains = count( SceneNodeType::TYPE_TERRAIN ),
            ._infinitePlanes = count( SceneNodeType::TYPE_INFINITEPLANE ),
            ._waterBodies = count( SceneNodeType::TYPE_WATER ),
            ._parentType = parent.getNode().type(),
            ._parentIsRoot = parent.parent() == nullptr,
            ._parentIsSaved = parent.savedWithScene(),
            ._simulationPlaying = _parent.simulationState() == SimulationState::PLAYING
        };
    }

    std::shared_ptr<NodeCreator::NewNode> NodeCreator::createFromTemplate( const NodeKind kind, const I64 parentGUID ) const
    {
        auto newNode = std::make_shared<NewNode>();
        newNode->_kind = kind;
        newNode->_parentGUID = parentGUID;

        const NodeKindInfo& info = GetNodeKindInfo( kind );
        const ResourcePath templatePath = Paths::g_nodeTemplatesLocation / (string{ info._templateName } + ".xml");
        if ( !XML::readXML( templatePath, newNode->_state ) )
        {
            showMessage( Util::StringFormat( LOCALE_TEXT( "EDITOR_ADD_NODE_ERR_READ_TEMPLATE" ), templatePath.string() ), true );
            return nullptr;
        }
        return newNode;
    }

    void NodeCreator::add( const NodeKind kind, const I64 parentGUID )
    {
        DIVIDE_ASSERT( kind != NodeKind::MODEL && kind != NodeKind::TERRAIN, "NodeCreator::add: this kind needs files, use its own function" );
        const std::shared_ptr<NewNode> newNode = createFromTemplate( kind, parentGUID );
        if ( newNode != nullptr )
        {
            queueNew( newNode );
        }
    }

    void NodeCreator::addModel( const std::string_view modelPath, const I64 parentGUID )
    {
        const std::shared_ptr<NewNode> newNode = createFromTemplate( NodeKind::MODEL, parentGUID );
        if ( newNode != nullptr )
        {
            newNode->_source = modelPath;
            newNode->_state.root().ensureChild( "model" ).setText( modelPath );
            queueNew( newNode );
            showMessage( Util::StringFormat( LOCALE_TEXT( "EDITOR_ADD_NODE_LOADING" ), modelPath ), false );
        }
    }

    void NodeCreator::addTerrain( const std::string_view folder, const std::string_view name, const I64 parentGUID )
    {
        const Scene*                   scene   = Attorney::EditorNodeCreator::activeScene( _parent );
        const std::shared_ptr<NewNode> newNode = scene != nullptr ? createFromTemplate( NodeKind::TERRAIN, parentGUID ) : nullptr;
        if ( newNode != nullptr )
        {
            const SceneGraph&     sceneGraph = *scene->sceneGraph();
            const SceneGraphNode* parent     = sceneGraph.findNodeByGUID( parentGUID );
            newNode->_source = folder;
            newNode->_name = UniqueNodeName( name, [&sceneGraph, parent]( const std::string_view taken )
            {
                return IsNameTaken( sceneGraph, parent != nullptr ? *parent : *sceneGraph.getRoot(), taken );
            } );
            newNode->_state.root().ensureChild( "descriptor" ).setText( folder );
            queueNew( newNode );
            showMessage( Util::StringFormat( LOCALE_TEXT( "EDITOR_ADD_NODE_LOADING" ), folder ), false );
        }
    }

    void NodeCreator::queueNew( const std::shared_ptr<NewNode>& newNode )
    {
        using AssetState = RequestQueue::AssetState;
        const bool needsAsset = newNode->_kind == NodeKind::MODEL || newNode->_kind == NodeKind::TERRAIN;
        _requests.push( { ._node       = { ._newNode = newNode },
                          ._assetState = needsAsset ? AssetState::NOT_REQUESTED : AssetState::READY } );
    }

    void NodeCreator::queueGroup( const std::shared_ptr<NodeGroup>& group, const bool inScene )
    {
        using AssetState = RequestQueue::AssetState;
        _requests.push( { ._node        = { ._group = group },
                          ._assetState  = inScene ? AssetState::NOT_REQUESTED : AssetState::READY,
                          ._add         = inScene,
                          ._inOrder     = true } );
    }

    void NodeCreator::queueRenaming( const std::shared_ptr<Renaming>& renaming, const bool isUndo )
    {
        _requests.push( { ._node = { ._renaming = renaming }, ._add = !isUndo, ._inOrder = true } );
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

        const auto load = [this]( const Change& change )
        {
            NodeAssets assets;
            if ( change._group != nullptr )
            {
                for ( const NodeGroup::Entry& entry : change._group->_entries )
                {
                    if ( !entry._inScene )
                    {
                        LoadAssets( entry._captured, _loadTasks, assets );
                    }
                }
            }
            else if ( change._newNode->_kind == NodeKind::MODEL )
            {
                LoadModelAsset( change._newNode->_source, _loadTasks, assets );
            }
            else
            {
                LoadTerrainAsset( change._newNode->_state.root(), change._newNode->_name, _loadTasks, assets );
            }
            return assets;
        };
        const auto inspect = [this]( const NodeAssets& assets )
        {
            bool loading = false, failed = false;
            const auto check = [this, &loading, &failed]( const auto handle )
            {
                const PreloadState state = GetPreloadState( handle, _loadTasks );
                loading = loading || state == PreloadState::LOADING;
                failed = failed || state == PreloadState::FAILED;
            };
            std::ranges::for_each( assets._models, check );
            std::ranges::for_each( assets._terrains, check );
            return loading ? RequestQueue::AssetState::LOADING
                 : failed  ? RequestQueue::AssetState::FAILED
                           : RequestQueue::AssetState::READY;
        };
        const auto apply = [this, scene]( const RequestQueue::Request& request )
        {
            applyRequest( *scene, request );
        };
        const auto release = []( NodeAssets& assets )
        {
            for ( Handle<Mesh>& model : assets._models )
            {
                DestroyResource( model );
            }
            for ( Handle<Terrain>& terrain : assets._terrains )
            {
                DestroyResource( terrain );
            }
        };
        _requests.process( canApply, load, inspect, apply, release );
    }

    const char* NodeCreator::undoBlockedReason() const
    {
        return _requests.waitsInOrder() ? LOCALE_TEXT( "EDITOR_NODES_BLOCKED_BUSY" ) : nullptr;
    }

    void NodeCreator::applyRequest( Scene& scene, const RequestQueue::Request& request )
    {
        if ( !request._node._copiedGUIDs.empty() )
        {
            copyNodes( scene, request._node._copiedGUIDs );
            return;
        }
        if ( request._node._renaming != nullptr )
        {
            renameNode( scene, request._node._renaming, !request._add );
            return;
        }
        if ( request._node._group != nullptr )
        {
            if ( request._add )
            {
                // Whether or not everything loaded: the other nodes can still come back
                restoreNodes( scene, *request._node._group );
            }
            else
            {
                removeNodes( scene, request._node._group );
            }
            return;
        }

        NewNode& newNode = *request._node._newNode;
        if ( request._assetState == RequestQueue::AssetState::FAILED )
        {
            showMessage( Util::StringFormat( LOCALE_TEXT( "EDITOR_ADD_NODE_ERR_LOAD" ), newNode._source ), true );
            return;
        }
        if ( newNode._kind == NodeKind::MODEL )
        {
            newNode._state.root().ensureChild( "static" ).setValue( Get( request._assets._models.front() )->animationCount() == 0u );
        }
        addNode( scene, newNode );
    }

    void NodeCreator::addNode( Scene& scene, NewNode& newNode )
    {
        const SceneGraph& sceneGraph = *scene.sceneGraph();
        const NodeKindInfo& info = GetNodeKindInfo( newNode._kind );
        SceneGraphNode* parent = sceneGraph.findNodeByGUID( currentGUID( newNode._parentGUID ) );
        if ( parent == nullptr )
        {
            showMessage( LOCALE_TEXT( "EDITOR_ADD_NODE_PARENT_GONE" ), true );
            return;
        }
        if ( const char* reason = NodeKindBlockedReason( newNode._kind, addContext( *parent ) ) )
        {
            showMessage( reason, true );
            return;
        }

        // The new node must not be in the way of its own placement
        const bool place = parent->parent() == nullptr;
        const float3 position = place ? viewedPoint( scene ) : VECTOR3_ZERO;

        string baseName = newNode._name.empty() ? info._nodeName : newNode._name.c_str();
        if ( newNode._name.empty() && newNode._kind == NodeKind::MODEL )
        {
            baseName = ResourcePath{ newNode._source }.fileSystemPath().stem().string();
        }
        const Str<64> name = UniqueNodeName( baseName, [&sceneGraph, parent]( const std::string_view taken )
        {
            return IsNameTaken( sceneGraph, *parent, taken );
        } );
        if ( parent->usageContext() == NodeUsageContext::NODE_DYNAMIC )
        {
            newNode._state.root().ensureChild( "static" ).setValue( false );
        }

        SceneGraphNode* node = scene.addNodeFromXML( SceneNodeEntry( name, info._type ),
                                                     parent,
                                                     newNode._state.root(),
                                                     XMLChildLoadPath( ADDED_NODE_LOAD_PATH, _addedCount++ ) );
        if ( node == nullptr )
        {
            showMessage( Util::StringFormat( LOCALE_TEXT( "EDITOR_ADD_NODE_ERR_ADD" ), name ), true );
            return;
        }
        _lastAddedGUID = node->getGUID();

        if ( newNode._kind == NodeKind::MODEL && node->usageContext() == NodeUsageContext::NODE_STATIC )
        {
            MakeSubmeshesSolid( *node );
        }
        if ( place )
        {
            PlaceNode( *node, info._placement, position );
        }
        if ( newNode._kind == NodeKind::DIRECTIONAL_LIGHT && scene.findSun() == nullptr )
        {
            scene.setSun( node->get<DirectionalLightComponent>() );
        }
        else if ( newNode._kind == NodeKind::DIRECTIONAL_LIGHT || newNode._kind == NodeKind::SKY )
        {
            scene.linkSkyAndSun();
        }

        const auto group = std::make_shared<NodeGroup>();
        group->_entries.push_back( { ._name = name, ._nodeGUID = node->getGUID(), ._parentGUID = parent->getGUID() } );
        registerUndo( scene, group, Util::StringFormat( LOCALE_TEXT( "EDITOR_ADD_NODE_UNDO_ADD" ), name ), true );

        selectNodes( { node } );
        Attorney::EditorNodeCreator::onNodeTransformEdited( _parent, *node );
        Attorney::EditorNodeCreator::registerUnsavedSceneChanges( _parent );
        showMessage( Util::StringFormat( LOCALE_TEXT( "EDITOR_ADD_NODE_ADDED" ), name, parent->name() ), false );
    }

    NodeCreator::NodeSet NodeCreator::checkRemoval( const std::span<const I64> nodeGUIDs ) const
    {
        return collectNodes( nodeGUIDs, { ._root      = LOCALE_TEXT( "EDITOR_SE_TIP_REMOVE_ROOT" ),
                                          ._generated = LOCALE_TEXT( "EDITOR_SE_TIP_REMOVE_GENERATED" ),
                                          ._playing   = LOCALE_TEXT( "EDITOR_SE_TIP_REMOVE_SIM_PLAYING" ) } );
    }

    NodeCreator::NodeSet NodeCreator::checkDuplication( const std::span<const I64> nodeGUIDs ) const
    {
        NodeSet ret = collectNodes( nodeGUIDs, { ._root      = LOCALE_TEXT( "EDITOR_SE_TIP_DUPLICATE_ROOT" ),
                                                 ._generated = LOCALE_TEXT( "EDITOR_SE_TIP_DUPLICATE_GENERATED" ),
                                                 ._unsaved   = LOCALE_TEXT( "EDITOR_SE_TIP_DUPLICATE_UNSAVED" ),
                                                 ._playing   = LOCALE_TEXT( "EDITOR_ADD_NODE_BLOCKED_PLAYING" ) } );
        if ( ret._blockedReason == nullptr && !ret._nodeGUIDs.empty() )
        {
            const SceneGraph& sceneGraph = *Attorney::EditorNodeCreator::activeScene( _parent )->sceneGraph();
            // A copy of a node above it would leave it out
            const bool leavesNodeOut = std::ranges::any_of( nodeGUIDs, [&sceneGraph]( const I64 guid )
            {
                const SceneGraphNode* node = sceneGraph.findNodeByGUID( guid );
                while ( node != nullptr && IsOwnPart( *node ) )
                {
                    node = node->parent();
                }
                return node != nullptr && !node->savedWithScene();
            } );
            ret._blockedReason = leavesNodeOut ? LOCALE_TEXT( "EDITOR_SE_TIP_DUPLICATE_UNSAVED" )
                                               : CopyLimitReason( sceneGraph, ret._nodeGUIDs, addContext( *sceneGraph.getRoot() ) );
        }
        return ret;
    }

    NodeCreator::NodeSet NodeCreator::collectNodes( const std::span<const I64> nodeGUIDs, const BlockedReasons& reasons ) const
    {
        NodeSet ret;
        const Scene* scene = Attorney::EditorNodeCreator::activeScene( _parent );
        if ( scene == nullptr )
        {
            return ret;
        }

        for ( const I64 guid : nodeGUIDs )
        {
            const SceneGraphNode* node = scene->sceneGraph()->findNodeByGUID( guid );
            if ( node == nullptr )
            {
                continue;
            }
            if ( ret._blockedReason == nullptr && node->hasFlag( SceneGraphNode::Flags::SELECTION_LOCKED ) )
            {
                ret._blockedReason = LOCALE_TEXT( "EDITOR_SE_TIP_SELECTION_LOCKED" );
            }
            if ( IsBelowOneOf( *node, nodeGUIDs ) )
            {
                continue;
            }

            ret._nodeGUIDs.push_back( guid );
            if ( ret._blockedReason == nullptr )
            {
                ret._blockedReason = node->parent() == nullptr ? reasons._root
                                     : IsModelPart( *node )    ? reasons._generated
                                     : node->savedWithScene()  ? nullptr
                                                               : reasons._unsaved;
            }
        }
        if ( ret._blockedReason == nullptr && _parent.simulationState() == SimulationState::PLAYING )
        {
            ret._blockedReason = reasons._playing;
        }
        return ret;
    }

    vector<const SceneGraphNode*> NodeCreator::FindLostNodes( const SceneGraphNode& node )
    {
        vector<const SceneGraphNode*> ret;
        const bool isSaved = node.savedWithScene();
        if ( !isSaved )
        {
            ret.push_back( &node );
        }
        CollectLostChildren( node, isSaved, ret );
        return ret;
    }

    void NodeCreator::remove( const NodeSet& nodes )
    {
        if ( nodes._blockedReason != nullptr || nodes._nodeGUIDs.empty() )
        {
            return;
        }

        const auto group = std::make_shared<NodeGroup>();
        group->_lostGUIDs = nodes._lostGUIDs;
        for ( const I64 guid : nodes._nodeGUIDs )
        {
            group->_entries.push_back( { ._nodeGUID = guid } );
        }
        queueGroup( group, false );
    }

    void NodeCreator::duplicate( const NodeSet& nodes )
    {
        if ( nodes._blockedReason == nullptr && !nodes._nodeGUIDs.empty() )
        {
            _requests.push( { ._node = { ._copiedGUIDs = nodes._nodeGUIDs }, ._inOrder = true } );
        }
    }

    NodeCreator::NodeSet NodeCreator::checkRenaming( const std::span<const I64> nodeGUIDs ) const
    {
        NodeSet ret = collectNodes( nodeGUIDs, { ._root      = LOCALE_TEXT( "EDITOR_SE_TIP_RENAME_ROOT" ),
                                                 ._generated = LOCALE_TEXT( "EDITOR_SE_TIP_RENAME_GENERATED" ),
                                                 ._unsaved   = LOCALE_TEXT( "EDITOR_SE_TIP_RENAME_UNSAVED" ),
                                                 ._playing   = LOCALE_TEXT( "EDITOR_SE_TIP_RENAME_SIM_PLAYING" ) } );
        if ( nodeGUIDs.size() > 1u )
        {
            ret._blockedReason = LOCALE_TEXT( "EDITOR_SE_TIP_RENAME_SEVERAL" );
        }
        return ret;
    }

    void NodeCreator::rename( const I64 nodeGUID, const std::string_view name )
    {
        const auto renaming = std::make_shared<Renaming>();
        renaming->_newName  = Str<64>( name.data(), name.size() );
        renaming->_nodeGUID = nodeGUID;
        queueRenaming( renaming, false );
    }

    void NodeCreator::renameNode( const Scene& scene, const std::shared_ptr<Renaming>& renaming, const bool isUndo )
    {
        const SceneGraph& sceneGraph = *scene.sceneGraph();
        const Str<64>     wantedName = isUndo ? renaming->_states.front()._name : renaming->_newName;
        SceneGraphNode*   node       = sceneGraph.findAuthoredNode( currentGUID( renaming->_nodeGUID ) );
        if ( node == nullptr )
        {
            showMessage( Util::StringFormat( LOCALE_TEXT( "EDITOR_ADD_NODE_GONE" ), wantedName ), true );
            return;
        }
        if ( !renaming->_inHistory )
        {
            // The scene can have changed since the request
            const NodeSet nodes = checkRenaming( std::array{ node->getGUID() } );
            if ( nodes._blockedReason != nullptr )
            {
                showMessage( nodes._blockedReason, true );
                return;
            }
        }

        const Str<64> oldName = node->name();
        if ( isUndo )
        {
            restoreStates( sceneGraph, renaming->_states );
            SeparateSavedFiles( sceneGraph, *node );
        }
        else
        {
            renaming->_states = CaptureStates( *node );
            Rename( sceneGraph, *node, wantedName.c_str() );
        }
        const Str<64> newName = node->name();
        if ( newName != wantedName )
        {
            showMessage( Util::StringFormat( LOCALE_TEXT( "EDITOR_RENAME_NODE_TAKEN" ), wantedName, newName ), false );
        }
        if ( newName == oldName )
        {
            return;
        }

        Attorney::EditorNodeCreator::registerUnsavedSceneChanges( _parent );
        if ( std::exchange( renaming->_inHistory, true ) )
        {
            return;
        }
        if ( newName == wantedName )
        {
            showMessage( Util::StringFormat( LOCALE_TEXT( "EDITOR_RENAME_NODE_DONE" ), oldName, newName ), false );
        }
        renaming->_newName = newName;
        UndoEntry<bool> undo = {};
        undo._name = Util::StringFormat( LOCALE_TEXT( "EDITOR_RENAME_NODE_UNDO" ), oldName, newName );
        undo._ownerGUID = scene.getGUID();
        undo._oldVal = false;
        undo._newVal = true;
        undo._dataSetter = [this, renaming]( const bool& renamed )
        {
            queueRenaming( renaming, !renamed );
        };
        _parent.registerUndoEntry( undo );
    }

    void NodeCreator::restoreStates( const SceneGraph& sceneGraph, vector<NodeState>& statesInOut ) const
    {
        for ( NodeState& state : statesInOut )
        {
            state._nodeGUID = currentGUID( state._nodeGUID );
        }
        RestoreStates( sceneGraph, statesInOut );
    }

    void NodeCreator::removeNodes( Scene& scene, const std::shared_ptr<NodeGroup>& group )
    {
        SceneGraph& sceneGraph = *scene.sceneGraph();
        vector<I64> nodeGUIDs;
        for ( const NodeGroup::Entry& entry : group->_entries )
        {
            if ( entry._inScene )
            {
                nodeGUIDs.push_back( currentGUID( entry._nodeGUID ) );
            }
        }

        // The scene can have changed since the request
        const string blockedReason = group->_inHistory ? removalBlockedReason( *group )
                                                       : newRemovalBlockedReason( sceneGraph, nodeGUIDs, group->_lostGUIDs );
        if ( !blockedReason.empty() )
        {
            showMessage( blockedReason, true );
            return;
        }

        const auto findNode = [this, &sceneGraph]( const NodeGroup::Entry& entry ) -> const SceneGraphNode*
        {
            return entry._inScene ? sceneGraph.findNodeByGUID( currentGUID( entry._nodeGUID ) ) : nullptr;
        };
        // From now on, a node that got below another one after an Undo leaves and comes back with that one
        dvd_erase_if( group->_entries, [&findNode, &nodeGUIDs]( const NodeGroup::Entry& entry )
        {
            const SceneGraphNode* node = findNode( entry );
            return node != nullptr && IsBelowOneOf( *node, nodeGUIDs );
        } );

        string removedName;
        U32 removedCount = 0u;
        for ( NodeGroup::Entry& entry : group->_entries )
        {
            const SceneGraphNode* node = findNode( entry );
            if ( node == nullptr )
            {
                if ( group->_inHistory && entry._inScene )
                {
                    showMessage( Util::StringFormat( LOCALE_TEXT( "EDITOR_ADD_NODE_GONE" ), entry._name ), true );
                }
                continue;
            }

            XML::SceneNode captured = node->savedWithScene() ? SceneGraph::CaptureNode( *node ) : XML::SceneNode{};
            entry._name       = node->name();
            entry._nodeGUID   = node->getGUID();
            entry._parentGUID = node->parent()->getGUID();
            if ( sceneGraph.removeNode( entry._nodeGUID, true ) )
            {
                entry._captured = MOV( captured );
                entry._inScene  = false;
                removedName     = entry._name.c_str();
                ++removedCount;
            }
        }
        if ( removedCount == 0u )
        {
            return;
        }

        Attorney::EditorNodeCreator::registerUnsavedSceneChanges( _parent );
        if ( group->_inHistory )
        {
            return;
        }

        if ( removedCount > 1u )
        {
            removedName = Util::StringFormat( LOCALE_TEXT( "EDITOR_SE_NODE_COUNT" ), removedCount );
        }
        showMessage( Util::StringFormat( LOCALE_TEXT( "EDITOR_REMOVE_NODE_REMOVED" ), removedName ), false );
        dvd_erase_if( group->_entries, []( const NodeGroup::Entry& entry ) { return entry._captured.snapshot == nullptr; } );
        if ( !group->_entries.empty() )
        {
            registerUndo( scene, group, Util::StringFormat( LOCALE_TEXT( "EDITOR_REMOVE_NODE_UNDO" ), removedName ), false );
        }
    }

    void NodeCreator::copyNodes( Scene& scene, const vector<I64>& nodeGUIDs )
    {
        const SceneGraph& sceneGraph = *scene.sceneGraph();
        vector<I64> currentGUIDs = nodeGUIDs;
        for ( I64& guid : currentGUIDs )
        {
            guid = currentGUID( guid );
        }
        // The scene can have changed since the request
        const NodeSet nodes = checkDuplication( currentGUIDs );
        if ( nodes._blockedReason != nullptr )
        {
            showMessage( nodes._blockedReason, true );
            return;
        }

        const auto group = std::make_shared<NodeGroup>();
        NodeNames  names{ sceneGraph };
        string     copiedName;
        for ( const I64 guid : nodes._nodeGUIDs )
        {
            const SceneGraphNode* node   = sceneGraph.findNodeByGUID( guid );
            const SceneGraphNode* parent = node->parent();
            XML::SceneNode copy = SceneGraph::CaptureNode( *node );
            names.takeForCopy( copy, parent->saveLocation() );
            const Str<64> name = copy.name;
            group->_entries.push_back( { ._captured = MOV( copy ), ._name = name, ._parentGUID = parent->getGUID(), ._inScene = false } );
            copiedName = node->name().c_str();
        }
        restoreNodes( scene, *group );
        dvd_erase_if( group->_entries, []( const NodeGroup::Entry& entry ) { return !entry._inScene; } );
        if ( group->_entries.empty() )
        {
            return;
        }

        if ( group->_entries.size() > 1u )
        {
            copiedName = Util::StringFormat( LOCALE_TEXT( "EDITOR_SE_NODE_COUNT" ), group->_entries.size() );
        }
        registerUndo( scene, group, Util::StringFormat( LOCALE_TEXT( "EDITOR_DUPLICATE_NODE_UNDO" ), copiedName ), true );
        showMessage( Util::StringFormat( LOCALE_TEXT( "EDITOR_DUPLICATE_NODE_DONE" ), copiedName ), false );
    }

    void NodeCreator::restoreNodes( Scene& scene, NodeGroup& group )
    {
        const SceneGraph& sceneGraph = *scene.sceneGraph();
        std::optional<NodeNames> names;
        if ( group._inHistory )
        {
            names.emplace( sceneGraph ); // Other nodes can have taken theirs in the meantime
        }
        NodeGroup missing;
        vector<SceneGraphNode*> restored;
        for ( NodeGroup::Entry& entry : group._entries )
        {
            if ( entry._inScene )
            {
                continue;
            }

            SceneGraphNode* parent = sceneGraph.findNodeByGUID( currentGUID( entry._parentGUID ) );
            if ( parent == nullptr )
            {
                showMessage( LOCALE_TEXT( "EDITOR_ADD_NODE_PARENT_GONE" ), true );
                continue;
            }
            if ( !parent->savedWithScene() )
            {
                showMessage( Util::StringFormat( LOCALE_TEXT( "EDITOR_ADD_NODE_PARENT_NOT_SAVED" ), entry._name, parent->name() ), true );
                continue;
            }

            if ( names )
            {
                names->take( entry._captured, parent->saveLocation() );
            }
            entry._name = entry._captured.name;
            SceneGraphNode* node = scene.addCapturedNode( entry._captured, *parent, XMLChildLoadPath( ADDED_NODE_LOAD_PATH, _addedCount++ ) );
            if ( node == nullptr )
            {
                showMessage( Util::StringFormat( LOCALE_TEXT( "EDITOR_ADD_NODE_ERR_ADD" ), entry._name ), true );
                continue;
            }
            if ( !onRestored( entry._captured, *node, !group._inHistory, missing ) )
            {
                const char* text = group._inHistory ? LOCALE_TEXT( "EDITOR_ADD_NODE_ERR_RESTORED_PARTLY" )
                                                    : LOCALE_TEXT( "EDITOR_DUPLICATE_NODE_ERR_PARTLY" );
                showMessage( Util::StringFormat( text, entry._name ), true );
            }
            entry._captured = {};
            entry._nodeGUID = node->getGUID();
            entry._inScene  = true;
            _lastAddedGUID  = entry._nodeGUID;
            restored.push_back( node );
        }
        std::ranges::move( missing._entries, std::back_inserter( group._entries ) );
        for ( const NodeGroup::Entry& entry : group._entries )
        {
            if ( entry._inScene && sceneGraph.findNodeByGUID( currentGUID( entry._nodeGUID ) ) == nullptr )
            {
                showMessage( Util::StringFormat( LOCALE_TEXT( "EDITOR_ADD_NODE_DELETED_CANNOT_READD" ), entry._name ), true );
            }
        }
        if ( restored.empty() )
        {
            return;
        }

        scene.linkSkyAndSun();
        selectNodes( restored );
        Attorney::EditorNodeCreator::registerUnsavedSceneChanges( _parent );
    }

    bool NodeCreator::onRestored( const XML::SceneNode& captured, const SceneGraphNode& node, const bool isCopy, NodeGroup& missingOut )
    {
        if ( !isCopy )
        {
            _replacedGUIDs.emplace_back( captured.snapshot->_nodeGUID, node.getGUID() );
        }
        DirectionalLightComponent* copiedLight = isCopy ? node.get<DirectionalLightComponent>() : nullptr;
        if ( copiedLight != nullptr && copiedLight->tag() == Scene::SUN_LIGHT_TAG )
        {
            copiedLight->tag( 0u ); // The original stays the sun
        }
        Attorney::EditorNodeCreator::onNodeTransformEdited( _parent, node );

        bool complete = true;
        for ( const XML::SceneNode& child : captured.children )
        {
            const SceneGraphNode* restoredChild = FindRestored( node, child );
            if ( restoredChild == nullptr && !child.generated ) // The scene has already moved up what was below a generated node
            {
                missingOut._entries.push_back( { ._captured = child, ._name = child.name, ._parentGUID = node.getGUID(), ._inScene = false } );
            }
            const bool restored = restoredChild != nullptr && onRestored( child, *restoredChild, isCopy, missingOut );
            complete = complete && restored;
        }
        return complete;
    }

    bool NodeCreator::IsNameTaken( const SceneGraph& sceneGraph,
                                   const SceneGraphNode& parent,
                                   const std::string_view name,
                                   const SceneGraphNode* skipped )
    {
        const string wantedName{ name };
        const string fileName = parent.saveLocation().child( name, false, 0u ).fileName();
        return std::ranges::any_of( sceneGraph.authoredNodes(), [&wantedName, &fileName, skipped]( const SceneGraphNode* node )
        {
            return node != skipped && ( IsSameName( node->name().c_str(), wantedName ) || IsSavedAs( *node, fileName ) );
        } );
    }

    vector<NodeCreator::NodeState> NodeCreator::CaptureStates( SceneGraphNode& node )
    {
        vector<NodeState> states;
        for ( const SceneGraphNode* current : WithAllBelow( node ) )
        {
            states.push_back( { ._name = current->name(), ._nodeGUID = current->getGUID() } );
        }
        return states;
    }

    void NodeCreator::RestoreStates( const SceneGraph& sceneGraph, const std::span<const NodeState> states )
    {
        const std::array top{ states.front()._nodeGUID };
        for ( const NodeState& state : states )
        {
            SceneGraphNode* node = sceneGraph.findAuthoredNode( state._nodeGUID );
            // One that was moved out has its name from there
            if ( node != nullptr && ( state._nodeGUID == top.front() || IsBelowOneOf( *node, top ) ) )
            {
                node->rename( state._name );
            }
        }
    }

    void NodeCreator::Rename( const SceneGraph& sceneGraph, SceneGraphNode& nodeInOut, const std::string_view name )
    {
        const SceneGraphNode& root = *sceneGraph.getRoot();
        SavedFiles files;
        CollectSavedFiles( root, root.saveLocation(), nodeInOut, files );
        const NodeSaveLocation parentLocation = nodeInOut.parent()->saveLocation();
        RenameNode( sceneGraph, nodeInOut, parentLocation, name, files );
        // The files of the nodes below it start with its name
        SeparateFiles( sceneGraph, nodeInOut, parentLocation, nodeInOut.saveLocation(), files );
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

    void NodeCreator::registerUndo( const Scene& scene, const std::shared_ptr<NodeGroup>& group, string name, const bool added )
    {
        group->_inHistory = true;

        UndoEntry<bool> undo = {};
        undo._name = MOV( name );
        undo._ownerGUID = scene.getGUID();
        undo._oldVal = !added;
        undo._newVal = added;
        undo._dataSetter = [this, group]( const bool& inScene )
        {
            queueGroup( group, inScene );
        };
        if ( added )
        {
            for ( NodeGroup::Entry& entry : group->_entries )
            {
                CollectGUIDs( *scene.sceneGraph()->findNodeByGUID( entry._nodeGUID ), entry._addedGUIDs );
            }
        }
        undo._blockedReason = [this, group]()
        {
            return removalBlockedReason( *group );
        };
        _parent.registerUndoEntry( undo );
    }

    string NodeCreator::newRemovalBlockedReason( const SceneGraph& sceneGraph, const std::span<const I64> nodeGUIDs, const std::span<const I64> knownLostGUIDs ) const
    {
        const NodeSet removal = checkRemoval( nodeGUIDs );
        if ( removal._blockedReason != nullptr )
        {
            return removal._blockedReason;
        }

        for ( const I64 guid : removal._nodeGUIDs )
        {
            for ( const SceneGraphNode* lostNode : FindLostNodes( *sceneGraph.findNodeByGUID( guid ) ) )
            {
                const bool isKnown = std::ranges::any_of( knownLostGUIDs, [this, lostNode]( const I64 lostGUID )
                {
                    return currentGUID( lostGUID ) == lostNode->getGUID();
                } );
                if ( !isKnown )
                {
                    return Util::StringFormat( LOCALE_TEXT( "EDITOR_REMOVE_NODE_CHANGED" ), lostNode->name() );
                }
            }
        }
        return {};
    }

    string NodeCreator::removalBlockedReason( const NodeGroup& group ) const
    {
        const Scene* scene = Attorney::EditorNodeCreator::activeScene( _parent );
        if ( scene == nullptr )
        {
            return {};
        }

        const SceneGraph& sceneGraph = *scene->sceneGraph();
        for ( const NodeGroup::Entry& entry : group._entries )
        {
            const SceneGraphNode* node = entry._inScene ? sceneGraph.findAuthoredNode( currentGUID( entry._nodeGUID ) ) : nullptr;
            if ( node == nullptr )
            {
                continue;
            }
            if ( node->simulationRemoved() )
            {
                return Util::StringFormat( LOCALE_TEXT( "EDITOR_REMOVE_NODE_SIM_REMOVED" ), node->name() );
            }
            if ( const vector<const SceneGraphNode*> lostNodes = FindLostNodes( *node ); !lostNodes.empty() )
            {
                return Util::StringFormat( LOCALE_TEXT( "EDITOR_REMOVE_NODE_NOT_SAVED" ), lostNodes.front()->name() );
            }
            if ( entry._addedGUIDs.empty() )
            {
                continue;
            }

            vector<I64> addedGUIDs = entry._addedGUIDs;
            for ( I64& addedGUID : addedGUIDs )
            {
                addedGUID = currentGUID( addedGUID );
            }
            // Redo couldn't bring these back, for example a model without its file
            dvd_erase_if( addedGUIDs, [&sceneGraph]( const I64 addedGUID ) { return sceneGraph.findAuthoredNode( addedGUID ) == nullptr; } );
            vector<I64> guids;
            CollectGUIDs( *node, guids );
            if ( !std::ranges::is_permutation( guids, addedGUIDs ) )
            {
                return Util::StringFormat( LOCALE_TEXT( "EDITOR_ADD_NODE_UNDO_BLOCKED_MOVED" ), node->name() );
            }
        }
        return {};
    }

    void NodeCreator::selectNodes( const vector<SceneGraphNode*>& nodes ) const
    {
        ProjectManager* projectManager = _parent.context().kernel().projectManager().get();
        if ( projectManager->resetSelection( 0, false ) )
        {
            projectManager->setSelected( 0, nodes, false );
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
        _replacedGUIDs.clear();
    }

    void NodeCreator::showMessage( const std::string_view message, const bool error ) const
    {
        _parent.showStatusMessage( message, Time::SecondsToMilliseconds<F32>( 3.f ), error );
    }
}
