// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Headers/SceneGraphNode.h"
#include "Headers/SceneGraph.h"
#include "Headers/SceneNodeNotifications.h"

#include "Core/Headers/PlatformContext.h"
#include "Core/TemplateLibraries/Headers/HashMap.h"
#include "Utility/Headers/Localization.h"
#include "Geometry/Shapes/Headers/SubMesh.h"
#include "Environment/Terrain/Headers/Terrain.h"
#include "Environment/Water/Headers/Water.h"
#include "Geometry/Material/Headers/Material.h"
#include "Managers/Headers/ProjectManager.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/RenderPackage.h"
#include "Platform/Headers/PlatformRuntime.h"
#include "Scenes/Headers/SceneState.h"
#include "Scenes/Headers/Scene.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Editor/Headers/Editor.h"

#include "ECS/Systems/Headers/ECSManager.h"

#include "ECS/Components/Headers/AnimationComponent.h"
#include "ECS/Components/Headers/BoundsComponent.h"
#include "ECS/Components/Headers/DirectionalLightComponent.h"
#include "ECS/Components/Headers/NetworkingComponent.h"
#include "ECS/Components/Headers/RigidBodyComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"
#include "ECS/Components/Headers/SelectionComponent.h"


namespace Divide {

namespace
{
    constexpr U16 BYTE_BUFFER_VERSION = 2u;

    FORCE_INLINE bool PropagateFlagToChildren(const SceneGraphNode::Flags flag) noexcept
    {
        return flag == SceneGraphNode::Flags::SELECTED || 
               flag == SceneGraphNode::Flags::HOVERED ||
               flag == SceneGraphNode::Flags::ACTIVE ||
               flag == SceneGraphNode::Flags::VISIBILITY_LOCKED ||
               flag == SceneGraphNode::Flags::SHADOW_AT_ANY_SIZE;
    }
};

ECS::ECSEngine& SceneGraphNode::GetECSEngine() const noexcept
{
    return _sceneGraph->GetECSEngine();
}

void SceneGraphNode::AddComponents(const U32 componentMask, const bool allowDuplicates)
{
    for (auto i = 1u; i < to_base(ComponentType::COUNT) + 1; ++i)
    {
        const U32 componentBit = 1 << i;

        // Only add new components;
        if ((componentMask & componentBit) && (allowDuplicates || !(_componentMask & componentBit)))
        {
            _componentMask |= componentBit;
            SGNComponent::construct(static_cast<ComponentType>(componentBit), this);
        }
    };
}

void SceneGraphNode::AddSGNComponentInternal(SGNComponent* comp)
{
    Hacks._components.emplace_back(comp);

    _componentMask |= to_U32(comp->type());
    if (_sceneGraph != nullptr)
    {
        _sceneGraph->invalidateStructure();
    }

    if (comp->type() == ComponentType::TRANSFORM)
    {
        Hacks._transformComponentCache = (TransformComponent*)comp;
    }
    if (comp->type() == ComponentType::BOUNDS)
    {
        Hacks._boundsComponentCache = (BoundsComponent*)comp;
    }
    if (comp->type() == ComponentType::RENDERING)
    {
        Hacks._renderingComponent = (RenderingComponent*)comp;
    }
    if (comp->type() == ComponentType::BOUNDS || comp->type() == ComponentType::RIGID_BODY)
    {
        if (_sceneGraph != nullptr)
        {
            Attorney::SceneGraphSGN::onNodeCollisionStateChanged(_sceneGraph, *this);
        }
    }
    if (comp->type() == ComponentType::ANIMATION || comp->type() == ComponentType::RENDERING)
    {
        invalidateWorldAO();
    }
}

void SceneGraphNode::RemoveSGNComponentInternal(SGNComponent* comp)
{
    if (comp == nullptr)
    {
        return;
    }

    if (comp->type() == ComponentType::ANIMATION || comp->type() == ComponentType::RENDERING)
    {
        invalidateWorldAO();
    }

    dvd_erase_if(Hacks._components, [comp](const SGNComponent* it) noexcept { return it == comp; });

    _componentMask &= ~to_U32(comp->type());
    if (_sceneGraph != nullptr)
    {
        _sceneGraph->invalidateStructure();
    }

    if (comp->type() == ComponentType::TRANSFORM)
    {
        Hacks._transformComponentCache = nullptr;
    }
    if (comp->type() == ComponentType::BOUNDS)
    {
        Hacks._boundsComponentCache = nullptr;
    }
    if (comp->type() == ComponentType::RENDERING)
    {
        Hacks._renderingComponent = nullptr;
        if (_sceneGraph != nullptr)
        {
            _sceneGraph->setNodeDrawsViews(this, NodeViews::NONE);
        }
    }
    if (comp->type() == ComponentType::BOUNDS)
    {
        if (_sceneGraph != nullptr)
        {
            Attorney::SceneGraphSGN::onNodeCollisionStateChanged(_sceneGraph, *this);
        }
    }
    else if (comp->type() == ComponentType::RIGID_BODY)
    {
        if (_sceneGraph != nullptr)
        {
            Attorney::SceneGraphSGN::onNodeCollisionRemoved(_sceneGraph, getGUID());
        }
    }
    else if (comp->type() == ComponentType::DIRECTIONAL_LIGHT)
    {
        if (_sceneGraph != nullptr)
        {
            _sceneGraph->parentScene().onSunRemoved(*this);
        }
    }
}

void SceneGraphNode::RemoveComponents(const U32 componentMask)
{
    constexpr U32 DRAWN_COMPONENTS = to_base(ComponentType::RENDERING) | to_base(ComponentType::ANIMATION);
    const BoundsComponent* bounds = get<BoundsComponent>();
    if (_sceneGraph != nullptr && bounds != nullptr && (componentMask & DRAWN_COMPONENTS) != 0u)
    {
        _sceneGraph->invalidateShadowBounds(*this, bounds->getBoundingSphere(), usageContext() == NodeUsageContext::NODE_STATIC);
    }

    for (auto i = 1u; i < to_base(ComponentType::COUNT) + 1; ++i)
    {
        const U32 componentBit = 1 << i;
        if ((componentMask & componentBit) && (_componentMask & componentBit))
        {
            SGNComponent::destruct(static_cast<ComponentType>(componentBit), this);
        }
    }
}

bool SceneGraphNode::HasComponents(const ComponentType componentType) const
{
    return HasComponents(to_base(componentType));
}

bool SceneGraphNode::HasComponents(const U32 componentMaskIn) const
{
    return componentMask() & componentMaskIn;
}

SceneGraphNode::SceneGraphNode( PlatformContext& context, SceneGraph* sceneGraph, const SceneGraphNodeDescriptor& descriptor )
    : PlatformContextComponent( context )
    , _relationshipCache( this )
    , _sceneGraph( sceneGraph )
    , _name( descriptor._name )
    , _instanceCount( to_U32( descriptor._instanceCount ) )
    , _serialize( descriptor._serialize )
    , _usageContext( descriptor._usageContext )
    , _descriptor( descriptor )
{
    DIVIDE_ASSERT( descriptor._nodeHandle._handle != INVALID_HANDLE<SceneNode> );
    _node = descriptor._nodeHandle._nodePtr;
    DIVIDE_ASSERT( _node != nullptr );

    if ( _name.empty() )
    {
        if ( _node->resourceName().empty() )
        {
            Util::StringFormatTo( _name, "{}_SGN", getGUID() );
        }
        else
        {
            Util::StringFormatTo( _name, "{}_SGN", _node->resourceName().c_str() );
        }
    }

    _nameHash = _ID( _name );

    setFlag( Flags::ACTIVE );
    clearFlag( Flags::VISIBILITY_LOCKED );

    const U32 dynamicNodeComponents = to_base( ComponentType::ANIMATION ) |
                                      to_base( ComponentType::INVERSE_KINEMATICS ) |
                                      to_base( ComponentType::RAGDOLL );

    if ( descriptor._componentMask & dynamicNodeComponents )
    {
        _usageContext = NodeUsageContext::NODE_DYNAMIC;
    }

    AddComponents( descriptor._componentMask, false );
    AddComponents( _node->requiredComponentMask(), false );
    if ( IsTransformNode( _descriptor._nodeHandle._type ) )
    {
        setFlag( Flags::IS_CONTAINER );
    }
}

SceneGraphNode::~SceneGraphNode()
{
    Console::printfn( LOCALE_STR( "REMOVE_SCENEGRAPH_NODE" ), name().c_str(), _node->resourceName().c_str() );

    if ( _sceneGraph != nullptr )
    {
        Attorney::SceneGraphSGN::onNodeDestroyed( _sceneGraph, this );
        // Bottom up
        {
            LockGuard<SharedMutex> w_lock( _children._lock );
            for ( SceneGraphNode*& child : _children._data )
            {
                _sceneGraph->destroySceneGraphNode( child );
            }
            _children._data.clear();
        }
    }

    if( _descriptor._nodeHandle._deleter )
    {
        _descriptor._nodeHandle._deleter();
    }
    else
    {
        DIVIDE_UNEXPECTED_CALL();
    }

    RemoveAllComponents();
}

void SceneGraphNode::invalidateWorldAO( const bool previouslyCastShadows ) const noexcept
{
    if (_sceneGraph != nullptr && !isDetached())
    {
        _sceneGraph->invalidateWorldAO();
        _sceneGraph->invalidateStaticShadows( *this, false, previouslyCastShadows );
    }
}

void SceneGraphNode::replaceNode( SceneNodeHandle nodeHandle )
{
    DIVIDE_ASSERT( nodeHandle._type == _descriptor._nodeHandle._type );
    DIVIDE_ASSERT( nodeHandle._nodePtr != nullptr && nodeHandle._nodePtr->getState() == ResourceState::RES_LOADED );

    std::swap( _descriptor._nodeHandle, nodeHandle );
    _node = _descriptor._nodeHandle._nodePtr;

    if ( BoundsComponent* bounds = get<BoundsComponent>() )
    {
        bounds->onNodeReplaced();
    }
    if ( RenderingComponent* rendering = get<RenderingComponent>() )
    {
        rendering->onNodeReplaced();
    }
    invalidateWorldAO();
    PostLoad( _node, this );
    nodeHandle._deleter();
}

void SceneGraphNode::changeUsageContext(const NodeUsageContext& newContext)
{
    if (_usageContext != newContext)
    {
        const bool previousStatic = _usageContext == NodeUsageContext::NODE_STATIC;
        _usageContext = newContext;
        if (_sceneGraph != nullptr)
        {
            Attorney::SceneGraphSGN::onNodeCollisionUsageChanged(_sceneGraph, getGUID(), _usageContext == NodeUsageContext::NODE_STATIC);
        }
        _sceneGraph->invalidateStaticGeometryBounds(*this, previousStatic);
        const BoundsComponent* bounds = get<BoundsComponent>();
        if (bounds != nullptr)
        {
            _sceneGraph->invalidateShadowBounds(*this, bounds->getBoundingSphere(), previousStatic);
        }
    }

    TransformComponent* tComp = get<TransformComponent>();
    if (tComp)
    {
        Attorney::TransformComponentSGN::onParentUsageChanged(*tComp, _usageContext);
    }

    const RenderingComponent* rComp = get<RenderingComponent>();
    if (rComp)
    {
        Attorney::RenderingComponentSGN::onParentUsageChanged(*rComp, _usageContext);
    }
}

void SceneGraphNode::ChildContainer::append( SceneGraphNode* child )
{
    _data.insert( _data.begin() + _count, child );
    ++_count;
}

void SceneGraphNode::ChildContainer::suspend( SceneGraphNode* child )
{
    const auto end = _data.begin() + _count;
    const auto it  = std::find( _data.begin(), end, child );
    DIVIDE_ASSERT( it != end );
    if ( it == end )
    {
        return;
    }
    child->_removedIndex = to_U32( it - _data.begin() );
    std::rotate( it, it + 1, end );
    --_count;
}

void SceneGraphNode::ChildContainer::erased( size_t index )
{
    // Replay pending insertions from newest to oldest, tracking the erased sibling's rank.
    for ( size_t i = _count; i < _data.size(); ++i )
    {
        U32& insertion = _data[i]->_removedIndex;
        if ( index < insertion )
        {
            --insertion;
        }
        else
        {
            ++index;
        }
    }
}

SceneGraphNode* SceneGraphNode::ChildContainer::authoredAt( size_t index ) const
{
    DIVIDE_ASSERT( index < _data.size() );
    // Undo the insertions in reverse order until the requested rank belongs to a live child.
    for ( size_t i = _data.size(); i > _count; --i )
    {
        SceneGraphNode* child = _data[i - 1u];
        if ( index == child->_removedIndex )
        {
            return child;
        }
        if ( index > child->_removedIndex )
        {
            --index;
        }
    }
    return _data[index];
}

void SceneGraphNode::ChildContainer::restore()
{
    while ( _count < _data.size() )
    {
        const U32 index = std::min( _count.load(), _data[_count]->_removedIndex );
        std::rotate( _data.begin() + index, _data.begin() + _count, _data.begin() + _count + 1 );
        ++_count;
    }
}

void SceneGraphNode::setParent( SceneGraphNode* parent, const bool defer, const bool rebaseSimulationDefault )
{
    if (parent == nullptr)
    {
        Console::errorfn(LOCALE_STR( "ERROR_SCENEGRAPH_CANNOT_REPARENT_SCENE_NODE_NULL_PARENT" ), name().c_str());
        return;
    }
    // Detached roots have no GUID registration for deferred parent lookup.
    if ( isDetached() != parent->isDetached() || ( isDetached() && defer ) )
    {
        return;
    }
    _queuedNewParent = parent->getGUID();
    _rebaseSimulationDefaultOnParentChange = rebaseSimulationDefault;
    if (!defer)
    {
        setParentInternal( isDetached() ? parent : nullptr );
    }
    else
    {
        Attorney::SceneGraphSGN::onNodeParentChange(sceneGraph(), this);
    }
}

void SceneGraphNode::setParentInternal( SceneGraphNode* immediateParent )
{
    if (_queuedNewParent == -1)
    {
        return;
    }

    const bool rebaseSimulationDefault     = _rebaseSimulationDefaultOnParentChange;
    _rebaseSimulationDefaultOnParentChange = false;

    SceneGraphNode* newParent = immediateParent != nullptr ? immediateParent : sceneGraph()->findNode( _queuedNewParent );
    _queuedNewParent = -1;

    if (newParent == nullptr)
    {
        Console::warnfn(LOCALE_STR( "WARN_SCENEGRAPH_CANNOT_REPARENT_SCENE_NODE_REQUESTED_PARENT" ), name().c_str());
        return;
    }

    for (const SceneGraphNode* ancestor = newParent; ancestor != nullptr; ancestor = ancestor->parent())
    {
        if (ancestor == this)
        {
            Console::errorfn(LOCALE_STR( "ERROR_SCENEGRAPH_CANNOT_REPARENT_SCENE_NODE_ITSELF_OR" ), name().c_str());
            return;
        }
    }
    if ( _parent == newParent || simulationRemoved() || newParent->simulationRemoved() )
    {
        return;
    }

    TransformComponent* transform = get<TransformComponent>();
    TransformValues localTransform;
    const bool preserveTransform = Attorney::TransformComponentSGN::prepareParentChange(
        *transform, _parent, newParent, localTransform);
    if (!preserveTransform)
    {
        if (_parent != nullptr)
        {
            Console::errorfn(LOCALE_STR( "ERROR_SCENEGRAPH_CANNOT_PRESERVE_TRANSFORM_SCENE_NODE_UNDER" ),
                             name().c_str(), newParent->name().c_str());
            return;
        }
        Console::warnfn(LOCALE_STR( "WARN_SCENEGRAPH_CANNOT_PRESERVE_INITIAL_TRANSFORM_SCENE_NODE" ),
                        name().c_str(), newParent->name().c_str());
    }

    AuthoredTransform authoredTransform{};
    if ( rebaseSimulationDefault && !sceneGraph()->parentScene().tryReparentAuthoredTransform( *this, *newParent, authoredTransform ) )
    {
        Console::errorfn(LOCALE_STR( "ERROR_SCENEGRAPH_CANNOT_PRESERVE_AUTHORED_TRANSFORM_SCENE_NODE" ),
                         name().c_str(), newParent->name().c_str());
        return;
    }

    SceneGraphNode* oldParent = _parent;
    if ( oldParent == nullptr )
    {
        _simulationSpawned =
            newParent->simulationSpawned() || ( !_descriptor._persistOnReset && !generated() &&
                                                sceneGraph()->parentScene().simulationBaseline().active() );
    }
    else if ( !_simulationSpawned && newParent->simulationSpawned() )
    {
        Console::warnfn( LOCALE_STR( "WARN_SCENEGRAPH_CANNOT_MOVE_AUTHORED_NODE_UNDER_TEMPORARY" ) );
        return;
    }
    if (oldParent != nullptr && !oldParent->removeChildNode(this, false, false))
    {
        Console::errorfn(LOCALE_STR( "ERROR_SCENEGRAPH_CANNOT_REPARENT_SCENE_NODE_ITS_CURRENT" ), name().c_str());
        return;
    }
    _parent = newParent;
    
    {// Add ourselves in the new parent's children map
        {
            LockGuard<SharedMutex> w_lock(_parent->_children._lock);
            _parent->_children.append( this );
        }
        Attorney::SceneGraphSGN::onNodeAdd(_sceneGraph, this, oldParent != nullptr);
        _parent->invalidateAggregateBounds();
        // That's it. Parent Transforms will be updated in the next render pass;
        _parent->invalidateRelationshipCache();
    }
    {// Carry over new parent's flags and settings
        constexpr Flags flags[] = { Flags::SELECTED, Flags::HOVERED, Flags::ACTIVE, Flags::VISIBILITY_LOCKED,
                                    Flags::SHADOW_AT_ANY_SIZE };
        for (const Flags flag : flags)
        {
            if (_parent->hasFlag(flag))
            {
                setFlag(flag);
            }
            else
            {
                clearFlag(flag);
            }
        }

        // Dynamic > Static. Not the other way around (e.g. Root is static. Terrain is static, etc)
        if (_parent->usageContext() == NodeUsageContext::NODE_DYNAMIC)
        {
            changeUsageContext(_parent->usageContext());
        }
    }
    if (preserveTransform)
    {
        transform->setTransform(localTransform);
    }
    if ( rebaseSimulationDefault )
    {
        sceneGraph()->parentScene().onNodeReparented( *this, authoredTransform );
    }
}

SceneGraphNode* SceneGraphNode::addChildNode( SceneGraphNode* sgn)
{
    if ( simulationRemoved() || sgn->simulationRemoved() )
    {
        return nullptr;
    }
    sgn->setParent( this );
    if ( sgn->HasComponents( ComponentType::RENDERING ) && !sgn->savedWithScene() )
    {
        sgn->get<RenderingComponent>()->copyParentRenderOptions();
    }

    if ( sgn->_node->getState() == ResourceState::RES_LOADED)
    {
        PostLoad( sgn->_node, sgn );
    }
    else if ( sgn->_node->getState() == ResourceState::RES_LOADING)
    {
        setFlag(Flags::LOADING);
    }

    return sgn;
}

bool SceneGraphNode::savedWithScene() const noexcept
{
    const SceneGraphNode* node = this;
    while ( node != nullptr && node->serialize() && !node->simulationSpawned() )
    {
        node = node->parent();
    }
    return node == nullptr;
}

void SceneGraphNode::PostLoad(SceneNode* sceneNode, SceneGraphNode* sgn)
{
    Attorney::SceneNodeSceneGraph::postLoad(sceneNode, sgn);

    if (!sgn->_relationshipCache.isValid())
    {
        sgn->_relationshipCache.rebuild();
    }
}

bool SceneGraphNode::removeNodesByType(SceneNodeType nodeType)
{
    // Bottom-up pattern
    U32 removalCount = 0, childRemovalCount = 0;

    SharedLock<SharedMutex> r_lock(_children._lock);
    for (U32 i = 0u; i < _children._count; ++i)
    {
        if (_children._data[i]->removeNodesByType(nodeType))
        {
            ++childRemovalCount;
        }
    }

    for (U32 i = 0u; i < _children._count; ++i)
    {
        if (_children._data[i]->getNode().type() == nodeType)
        {
            _sceneGraph->addToDeleteQueue(_children._data[i]->getGUID());
            ++removalCount;
        }
    }

    if (removalCount > 0)
    {
        return true;
    }

    return childRemovalCount > 0;
}

bool SceneGraphNode::removeChildNode(const SceneGraphNode* node, const bool recursive, bool deleteNode)
{
    if (node == nullptr)
    {
        return false;
    }

    const I64 targetGUID = node->getGUID();
    if (deleteNode)
    {
        SharedLock<SharedMutex> r_lock(_children._lock);
        for ( SceneGraphNode* child : std::span{ _children._data.data(), _children._count } )
        {
            if (child->getGUID() == targetGUID)
            {
                _sceneGraph->addToDeleteQueue(targetGUID);
                return true;
            }
        }
    }
    else
    {
        bool removed = false;
        {
            LockGuard<SharedMutex> w_lock(_children._lock);
            const auto             end = _children._data.begin() + _children._count;
            for ( auto it = _children._data.begin(); it != end; ++it )
            {
                if ((*it)->getGUID() == targetGUID)
                {
                    const size_t index = to_size( it - _children._data.begin() );
                    _children._data.erase( it );
                    --_children._count;
                    _children.erased( index );
                    removed = true;
                    break;
                }
            }
        }
        if (removed)
        {
            Attorney::SceneGraphSGN::onNodeCollisionSubtreeRemoved(_sceneGraph, *node);
            invalidateAggregateBounds();
            invalidateRelationshipCache();
            return true;
        }
    }

    if (recursive)
    {
        SharedLock<SharedMutex> r_lock(_children._lock);
        for (U32 i = 0u; i < _children._count; ++i)
        {
            if ( _children._data[i]->removeChildNode( node, true, deleteNode ) )
            {
                return true;
            }
        }
    }

    return false;
}

void SceneGraphNode::postLoad()
{
    SendEvent(
    {
        ._type = ECS::CustomEvent::Type::EntityPostLoad
    });
}

bool SceneGraphNode::isRelated(const SceneGraphNode* target) const
{
    // We also ignore grandparents as this will usually be the root;
    if (_relationshipCache.isValid())
    {
        return _relationshipCache.classifyNode( target->getGUID() ) != SGNRelationshipCache::RelationshipType::COUNT;
    }

    return false;
}

bool SceneGraphNode::isRelated( const SceneGraphNode* target, const SGNRelationshipCache::RelationshipType relationship ) const
{
    // We also ignore grandparents as this will usually be the root;
    if ( _relationshipCache.isValid() )
    {
        return _relationshipCache.validateRelationship( target->getGUID(), relationship );
    }

    return false;
}

bool SceneGraphNode::isChild(const SceneGraphNode* target, const bool recursive) const
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

    const I64 targetGUID = target->getGUID();

    const SGNRelationshipCache::RelationshipType type = _relationshipCache.classifyNode(targetGUID);
    if (type == SGNRelationshipCache::RelationshipType::GRANDCHILD && recursive)
    {
        return true;
    }

    return type == SGNRelationshipCache::RelationshipType::CHILD;
}

SceneGraphNode* SceneGraphNode::findChild(const U64 nameHash, const bool sceneNodeName, const bool recursive) const
{
    return sceneNodeName ? findChildBySceneNodeName(nameHash, recursive)
                         : findChildByGraphNodeName(nameHash, recursive);
}

SceneGraphNode* SceneGraphNode::findChild(const I64 GUID, const bool sceneNodeGuid, const bool recursive) const
{
    return sceneNodeGuid ? findChildBySceneNodeGUID(GUID, recursive)
                         : findChildByGraphNodeGUID(GUID, recursive);
}

SceneGraphNode* SceneGraphNode::findGeneratedChild( const U64 nameHash, const U32 occurrence ) const
{
    SharedLock<SharedMutex> r_lock( _children._lock );
    U32 matches = 0u;
    for ( U32 i = 0u; i < _children._count; ++i )
    {
        SceneGraphNode* child = _children._data[i];
        if ( child->generated() && child->nameHash() == nameHash && matches++ == occurrence )
        {
            return child;
        }
    }

    return nullptr;
}

U32 SceneGraphNode::generatedOccurrence() const
{
    if ( !generated() || parent() == nullptr )
    {
        return 0u;
    }

    SharedLock<SharedMutex> r_lock( parent()->_children._lock );
    U32 matches = 0u;
    for ( U32 i = 0u; i < parent()->_children._count; ++i )
    {
        const SceneGraphNode* sibling = parent()->_children._data[i];
        if ( sibling == this )
        {
            break;
        }
        if ( sibling->generated() && sibling->nameHash() == nameHash() )
        {
            ++matches;
        }
    }

    return matches;
}

void SceneGraphNode::rename( const Str<64>& name )
{
    _name = name;
    _nameHash = _ID( _name );
}

NodeSaveLocation SceneGraphNode::saveLocation() const
{
    if ( parent() == nullptr )
    {
        return NodeSaveLocation::Root( name().c_str() );
    }

    return parent()->saveLocation().child( name().c_str(), generated(), generatedOccurrence() );
}

string SceneGraphNode::saveFileName() const
{
    return saveLocation().fileName();
}

NodeSaveLocation NodeSaveLocation::Root( const std::string_view name ) noexcept
{
    return NodeSaveLocation
    {
        ._name = name,
        ._pathHash = _ID( name )
    };
}

NodeSaveLocation NodeSaveLocation::child( const std::string_view name, const bool generated, const U32 sameNameIndex ) const noexcept
{
    NodeSaveLocation ret
    {
        ._name = name,
        ._parentName = _name,
        ._pathHash = _pathHash,
        ._generatedPath = _generatedPath || generated
    };

    Util::Hash_combine( ret._pathHash, _ID( name ), generated ? 1u : 0u, generated ? sameNameIndex : 0u );
    return ret;
}

string NodeSaveLocation::fileName() const
{
    string ret = Util::MakeFileNameSafe( Util::StringFormat( "{}_{}", _parentName, _name ) );
    if ( _generatedPath )
    {
        ret.append( Util::StringFormat( "_{:016x}", _pathHash ) );
    }
    return ret;
}

SceneGraphNode* SceneGraphNode::findChildBySceneNodeName(const U64 nameHash, const bool recursive) const
{
    if (nameHash != 0u)
    {
        SharedLock<SharedMutex> r_lock(_children._lock);

        for ( SceneGraphNode* child : std::span{ _children._data.data(), _children._count } )
        {
            const U64 cmpHash = _ID(child->getNode().resourceName().c_str());
            if (cmpHash == nameHash)
            {
                return child;
            }

            if (recursive)
            {
                SceneGraphNode* recChild = child->findChildBySceneNodeName(nameHash, true);

                if (recChild != nullptr)
                {
                    return recChild;
                }
            }
        }
    }

    return nullptr;
}

SceneGraphNode* SceneGraphNode::findChildBySceneNodeGUID(const I64 GUID, const bool recursive) const
{
    if (GUID != -1)
    {
        SharedLock<SharedMutex> r_lock(_children._lock);
        for ( SceneGraphNode* child : std::span{ _children._data.data(), _children._count } )
        {
            if (child->getNode().getGUID() == GUID)
            {
                return child;
            }

            if (recursive)
            {
                SceneGraphNode* recChild = child->findChildBySceneNodeGUID(GUID, true);
                if (recChild != nullptr)
                {
                    return recChild;
                }
            }
        }
    }

    return nullptr;
}

SceneGraphNode* SceneGraphNode::findChildByGraphNodeName(const U64 nameHash, const bool recursive) const
{
    if (nameHash != 0u)
    {
        SharedLock<SharedMutex> r_lock(_children._lock);

        for ( SceneGraphNode* child : std::span{ _children._data.data(), _children._count } )
        {
            if (child->nameHash() == nameHash)
            {
                return child;
            }

            if (recursive)
            {
                SceneGraphNode* recChild = child->findChildByGraphNodeName(nameHash, true);

                if (recChild != nullptr)
                {
                    return recChild;
                }
            }
        }
    }

    return nullptr;
}

SceneGraphNode* SceneGraphNode::findChildByGraphNodeGUID(const I64 GUID, const bool recursive) const
{
    if (GUID != -1)
    {
        SharedLock<SharedMutex> r_lock(_children._lock);
        for ( SceneGraphNode* child : std::span{ _children._data.data(), _children._count } )
        {
            if (child->getGUID() == GUID)
            {
                return child;
            }

            if (recursive)
            {
                SceneGraphNode* recChild = child->findChildByGraphNodeGUID(GUID, true);
                if (recChild != nullptr)
                {
                    return recChild;
                }
            }
        }
    }

    return nullptr;
}


namespace
{
    /// Tests the hit volumes of a mesh's submeshes, including those under intermediate transform nodes.
    /// Returns true if it has any, and keeps the nearest hit in hitOut.
    bool IntersectSubMeshHitVolumes( const SceneGraphNode& node, const IntersectionRay& ray, const float2 range, SGNRayResult& hitOut )
    {
        bool hasHitVolumes = false;

        const SceneGraphNode::ChildContainer& children = node.getChildren();
        SharedLock<SharedMutex> r_lock( children._lock );
        for ( U32 i = 0u; i < children._count; ++i )
        {
            const SceneGraphNode& child = *children._data[i];
            const SceneNodeType type = child.getNode().type();
            if ( type == SceneNodeType::TYPE_TRANSFORM )
            {
                hasHitVolumes = IntersectSubMeshHitVolumes( child, ray, range, hitOut ) || hasHitVolumes;
                continue;
            }

            const AnimationComponent* const animation = type == SceneNodeType::TYPE_SUBMESH ? child.get<AnimationComponent>() : nullptr;
            if ( animation == nullptr || !animation->hasHitVolumes() )
            {
                continue;
            }

            hasHitVolumes = true;
            SGNRayResult hit = hitOut;
            if ( animation->intersectHitVolumes( ray, child.get<TransformComponent>()->getWorldMatrix(), range, hit ) && hit.dist < hitOut.dist )
            {
                hitOut = hit;
            }
        }

        return hasHitVolumes;
    }
} // namespace

bool SceneGraphNode::intersect(const IntersectionRay& ray, const float2 range, const bool includeActiveColliders, vector<SGNRayResult>& intersections) const
{
    // Root has its own intersection routine, so we ignore it
    if (_sceneGraph->getRoot()->getGUID() == this->getGUID())
    {
        SharedLock<SharedMutex> r_lock(_children._lock);
        const U32 childCount = _children._count;
        for (U32 i = 0u; i < childCount; ++i)
        {
            _children._data[i]->intersect(ray, range, includeActiveColliders, intersections);
        }
    }
    else
    {
        // The bounds of a view-attached node are in view space, so a world space ray says nothing about it.
        // Nodes below it can still be in the world.
        const RenderingComponent* rendering = get<RenderingComponent>();
        const bool viewAttached = rendering != nullptr && rendering->viewAttachment().attached();
        const BoundsComponent* bounds = viewAttached ? nullptr : get<BoundsComponent>();
        const bool traverseChildren = bounds == nullptr ||
                                      bounds->getBoundingSphere().intersect(ray, 0.f, range.max).hit;

        // If we hit a bounding sphere, we proceed to the more expensive OBB test
        if (bounds != nullptr && traverseChildren)
        {
            const RigidBodyComponent* body = get<RigidBodyComponent>();
            if ( body == nullptr || body->isPickedByBounds( includeActiveColliders ) )
            {
                SGNRayResult hit{ .sgnGUID = getGUID(), .dist = F32_MAX, .name = name().c_str() };

                const AnimationComponent* const animation = get<AnimationComponent>();
                const bool isPosed = animation != nullptr && animation->hasHitVolumes();
                if ( isPosed )
                {
                    DIVIDE_UNUSED( animation->intersectHitVolumes( ray, get<TransformComponent>()->getWorldMatrix(), range, hit ) );
                }
                // A character's mesh answers for its submeshes. Its own bounds would hide the hit volumes inside them.
                else if ( getNode().type() != SceneNodeType::TYPE_MESH || !IntersectSubMeshHitVolumes( *this, ray, range, hit ) )
                {
                    const RayResult result = bounds->getOBB().intersect( ray, range.min, range.max );
                    if ( result.hit )
                    {
                        hit.dist   = result.dist;
                        hit.inside = result.inside;
                    }
                }

                if ( hit.dist < F32_MAX )
                {
                    intersections.push_back( hit );
                }
            }
        }

        if (traverseChildren)
        {
            SharedLock<SharedMutex> r_lock(_children._lock);
            const U32 childCount = _children._count;
            for (U32 i = 0u; i < childCount; ++i)
            {
                _children._data[i]->intersect(ray, range, includeActiveColliders, intersections);
            }
        }
    }

    return !intersections.empty();
}

void SceneGraphNode::getAllNodes(vector<SceneGraphNode*>& nodeList)
{
    // Compute from leaf to root to ensure proper calculations
    {
        SharedLock<SharedMutex> r_lock(_children._lock);
        const U32 childCount = _children._count;
        for (U32 i = 0u; i < childCount; ++i)
        {
            _children._data[i]->getAllNodes(nodeList);
        }
    }

    nodeList.push_back(this);
}

void SceneGraphNode::destroyChild(const I64 guid)
{
    SceneGraphNode* child = nullptr;
    size_t childIndex = 0u;
    {
        LockGuard<SharedMutex> w_lock(_children._lock);
        for ( size_t i = 0u; i < _children._count; ++i )
        {
            if (_children._data[i]->getGUID() == guid)
            {
                child = _children._data[i];
                childIndex = i;
                _children._data.erase(_children._data.begin() + childIndex);
                --_children._count;
                break;
            }
        }
    }
    if (child == nullptr)
    {
        return;
    }

    // Destroyed outside the lock: destruction callbacks, such as the selection reset, read this node's children
    SceneGraphNode* const detached = child;
    _sceneGraph->destroySceneGraphNode(child);
    if (child != nullptr)
    {
        LockGuard<SharedMutex> w_lock(_children._lock);
        _children._data.insert(_children._data.begin() + std::min(childIndex, _children._data.size()), detached);
        ++_children._count;
        return;
    }

    {
        LockGuard<SharedMutex> lock( _children._lock );
        _children.erased( childIndex );
    }
    invalidateAggregateBounds();
    invalidateRelationshipCache();
}

void SceneGraphNode::invalidateAggregateBounds()
{
    MarkAncestorBoundsChanged(this,
        [](SceneGraphNode& node) { return node.parent(); },
        [](SceneGraphNode& node) { Attorney::SceneNodeBoundsSystem::setBoundsChanged(node.getNode()); });
}

// Runs on worker threads: SceneGraph::sceneUpdate calls this for many nodes in parallel.
void SceneGraphNode::sceneUpdate(const U64 deltaTimeUS, SceneState& sceneState)
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

    if (hasFlag(Flags::ACTIVE))
    {
        PROFILE_SCOPE_AUTO(Profiler::Category::GameLogic);
        Attorney::SceneNodeSceneGraph::sceneUpdate(_node, deltaTimeUS, this, sceneState);
    }
    else if (hasFlag(Flags::LOADING))
    {
        if (_node->getState() == ResourceState::RES_LOADED)
        {
            PostLoad( _node, this );
            clearFlag( Flags::LOADING );
        }
    }
}

void SceneGraphNode::processEvents()
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

    // Every event of this node is drained here, so notifications that would repeat (several shader stages
    // becoming ready, bounds and transform changing together) are applied once after the drain.
    NodeNotifications notifications;
    _events.drain([this, &notifications](const ECS::CustomEvent& evt)
    {
        notifications.add(evt);
        switch (evt._type)
        {
            case ECS::CustomEvent::Type::RelationshipCacheInvalidated:
            {
                PROFILE_SCOPE("RelationshipCacheInvalidated", Profiler::Category::Scene );
                if (!_relationshipCache.isValid()) {
                    _relationshipCache.rebuild();
                }
            } break;
            case ECS::CustomEvent::Type::EntityFlagChanged:
            {
                PROFILE_SCOPE("EntityFlagChanged", Profiler::Category::Scene );
                if ( static_cast<Flags>(evt._flag) == Flags::VEGETATION_TREE ||
                     static_cast<Flags>(evt._flag) == Flags::IS_CONTAINER )
                {
                    invalidateWorldAO();
                }
                else if ( static_cast<Flags>(evt._flag) == Flags::ACTIVE ||
                          static_cast<Flags>(evt._flag) == Flags::LOADING )
                {
                    invalidateWorldAO();
                }
                else if ( static_cast<Flags>(evt._flag) == Flags::SHADOW_AT_ANY_SIZE ||
                          static_cast<Flags>(evt._flag) == Flags::VISIBILITY_LOCKED )
                {
                    if ( const BoundsComponent* bounds = get<BoundsComponent>(); bounds != nullptr )
                    {
                        const bool isStatic = usageContext() == NodeUsageContext::NODE_STATIC;
                        sceneGraph()->invalidateShadowBounds( *this, bounds->getBoundingSphere(), isStatic );
                    }
                }
                if (static_cast<Flags>(evt._flag) == Flags::SELECTED)
                {
                    // A recursive selection sends every node below this one its own event
                    SelectionComponent::RefreshSelectionWidget( *this );
                }
            } break;
            case ECS::CustomEvent::Type::NewShaderReady:
            {
                PROFILE_SCOPE("NewShaderReady", Profiler::Category::Scene );
                if ( sceneGraph()->measuringUpdateStats() ) [[unlikely]]
                {
                    sceneGraph()->updateStats()._shaderReadyEvents.fetch_add( 1u, std::memory_order_relaxed );
                }
            } break;
            case ECS::CustomEvent::Type::AnimationChanged:
            case ECS::CustomEvent::Type::AnimationReSync:
            {
                if (getNode().type() == SceneNodeType::TYPE_SUBMESH)
                {
                    if ( evt._type == ECS::CustomEvent::Type::AnimationChanged)
                    {
                        Attorney::SubMeshMeshSceneGraphNode::onAnimationChange(getNode<SubMesh>(), this, evt._flag, evt._dataPair._first == 1u, evt._dataPair._second == 1u);
                    }
                    else
                    {
                        Attorney::SubMeshMeshSceneGraphNode::onAnimationSync(getNode<SubMesh>(), this, evt._flag, evt._data == 1u);
                    }
                }
            } break;
            default: break;
        }
        {
            PROFILE_SCOPE("PassDataToAllComponents", Profiler::Category::Scene );
            PassDataToAllComponents(evt);
        }
    });

    if ( notifications._mask == to_base( NodeNotification::NONE ) )
    {
        return;
    }

    PROFILE_SCOPE( "NodeNotifications", Profiler::Category::Scene );
    SceneGraph* graph = sceneGraph();
    if ( notifications.has( NodeNotification::MOVED ) )
    {
        Attorney::SceneGraphSGN::onNodeMoved( graph, *this );
    }
    if ( notifications.has( NodeNotification::SHADER_READY ) )
    {
        Attorney::SceneGraphSGN::onNodeShaderReady( graph, *this );
    }
    if ( notifications.has( NodeNotification::SPATIAL_CHANGED ) )
    {
        if ( graph->measuringUpdateStats() ) [[unlikely]]
        {
            graph->updateStats()._spatialRequests.fetch_add( notifications._spatialRequests, std::memory_order_relaxed );
        }
        Attorney::SceneGraphSGN::onNodeSpatialChange( graph, *this, notifications.has( NodeNotification::POSE_INTERPOLATES ) );
    }
}

void SceneGraphNode::prepareRender( RenderingComponent& rComp,
                                    RenderPackage& pkg,
                                    GFX::MemoryBarrierCommand& postDrawMemCmd,
                                    const RenderStagePass& renderStagePass,
                                    const CameraSnapshot& cameraSnapshot,
                                    const bool refreshData)
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

    if (HasComponents(ComponentType::ANIMATION))
    {
        ShaderBuffer* boneBuffer = get<AnimationComponent>()->getBoneBuffer();
        // We always bind a bone buffer if we have animation data available as the shaders will expect the data to be there
        if(boneBuffer != nullptr)
        {
            DescriptorSet& set = pkg.descriptorSetCmd()._set;

            DescriptorSetBinding *boneEntry = nullptr;
            for ( U8 i = 0u; i < set._bindingCount; ++i )
            {
                DescriptorSetBinding& entry = set._bindings[i];

                if ( entry._slot == to_base( PerDrawSlot::SSBO_0 ) )
                {
                    boneEntry = &entry;
                    break;
                }
            }

            if (!boneEntry)
            {
                boneEntry = &AddBinding( set, PerDrawSlot::SSBO_0, ShaderStageVisibility::VERTEX );
            }

            Set(boneEntry->_data, boneBuffer, {0u, boneBuffer->getPrimitiveCount()});
        }
    }

    _node->prepareRender(this, rComp, pkg, postDrawMemCmd, renderStagePass, cameraSnapshot, refreshData);
}

void SceneGraphNode::onNetworkSend(U32 frameCount) const
{
    {
        SharedLock<SharedMutex> r_lock(_children._lock);
        const U32 childCount = _children._count;
        for (U32 i = 0u; i < childCount; ++i)
        {
            _children._data[i]->onNetworkSend(frameCount);
        }
    }
    NetworkingComponent* net = get<NetworkingComponent>();
    if (net)
    {
        net->onNetworkSend(frameCount);
    }
}

bool SceneGraphNode::canDraw(const RenderStagePass& stagePass) const
{
    RenderingComponent* rComp = get<RenderingComponent>();
    return rComp != nullptr && rComp->canDraw(stagePass);
}

namespace
{
    [[nodiscard]] bool FilterCheck(const U32 renderFilter, const SceneNode& node) noexcept
    {
        if ( renderFilter == 0u )
        {
            return true;
        }

        bool ret = true;

        if ( (renderFilter & to_base(RenderPassCuller::EntityFilter::PRIMITIVES)) && IsPrimitive( node.type() ))
        {
            ret = false;
        }
        if ( (renderFilter & to_base(RenderPassCuller::EntityFilter::MESHES)) && IsMesh( node.type() ) )
        {
            ret = false;
        }

        if ( ret )
        {
            switch ( node.type() )
            {
                default: break;
                case SceneNodeType::TYPE_TERRAIN:
                {
                    if ( renderFilter & to_base(RenderPassCuller::EntityFilter::TERRAIN ) )
                    {
                        ret = false;
                    }

                } break;
                case SceneNodeType::TYPE_WATER:
                {
                    if ( renderFilter & to_base(RenderPassCuller::EntityFilter::WATER ) )
                    {
                        ret = false;
                    }
                } break;
                case SceneNodeType::TYPE_PARTICLE_EMITTER:
                {
                    if ( renderFilter & to_base(RenderPassCuller::EntityFilter::PARTICLES ) )
                    {
                        ret = false;
                    }
                } break;
                case SceneNodeType::TYPE_SKY:
                {
                    if ( renderFilter & to_base(RenderPassCuller::EntityFilter::SKY ) )
                    {
                        ret = false;
                    }
                } break;
                case SceneNodeType::TYPE_INFINITEPLANE:
                {
                    if ( renderFilter & to_base(RenderPassCuller::EntityFilter::PRIMITIVES ) )
                    {
                        ret = false;
                    }
                } break;
                case SceneNodeType::TYPE_VEGETATION:
                {
                    if ( renderFilter & to_base(RenderPassCuller::EntityFilter::VEGETATION ) )
                    {
                        ret = false;
                    }
                } break;
            }
        }

        return ret;
    }
}

/// Add a new SceneGraphNode to the current node's child list based on a SceneNode
SceneGraphNode* SceneGraphNode::addChildNode( const SceneGraphNodeDescriptor& descriptor )
{
    if ( simulationRemoved() )
    {
        return nullptr;
    }

    if ( isDetached() ) [[unlikely]]
    {
        SceneGraphNodeDescriptor child = descriptor;
        child._isDetached     = true;
        child._persistOnReset = true;
        child._componentMask &= to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::BOUNDS ) |
                                to_base( ComponentType::RENDERING ) | to_base( ComponentType::ANIMATION );
        child._serialize      = false;
        child._usageContext   = NodeUsageContext::NODE_DYNAMIC;
        return addChildNode( _sceneGraph->createSceneGraphNode( _context, _sceneGraph, child ) );
    }

    // If we did not supply a custom name use the SceneNode's name
    SceneGraphNode* sceneGraphNode = _sceneGraph->createSceneGraphNode( _context, _sceneGraph, descriptor );
    DIVIDE_ASSERT( sceneGraphNode != nullptr && sceneGraphNode->_node->getState() != ResourceState::RES_CREATED );
    return addChildNode( sceneGraphNode );
}


FrustumCollision SceneGraphNode::stateCullNode(const NodeCullParams& params,
                                               const U16 cullFlags,
                                               const U32 filterMask,
                                               const F32 distanceToClosestPointSQ) const
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

    if ( simulationRemoved() || !hasFlag( SceneGraphNode::Flags::ACTIVE ) )
    {
        return FrustumCollision::FRUSTUM_OUT;
    }

    // If the node is still loading, DO NOT RENDER IT. Bad things happen :D
    if (hasFlag(Flags::LOADING))
    {
        return FrustumCollision::FRUSTUM_OUT;
    }

    if ( !FilterCheck( filterMask, *_node ) )
    {
        return FrustumCollision::FRUSTUM_OUT;
    }

    const RenderingComponent* rendering = get<RenderingComponent>();
    if ( rendering != nullptr &&
         !DrawsInView( rendering->viewAttachment()._player, rendering->hiddenFromPlayer(), params._viewPlayer, params._eyePlayer ) )
    {
        return FrustumCollision::FRUSTUM_OUT;
    }

    if (params._stagePass._stage == RenderStage::SHADOW &&
        (rendering == nullptr || !IsShadowCaster(_node->type(),
            rendering->renderOptionEnabled(RenderingComponent::RenderOptions::CAST_SHADOWS))))
    {
        return FrustumCollision::FRUSTUM_OUT;
    }

    const bool translucent = (cullFlags & to_base(CullOptions::CULL_TRANSLUCENT_NODES)) != 0u &&
                             rendering != nullptr && rendering->hasTransparency();
    const bool defaultDrawState = !RenderPassCuller::CullGeometryCategory( cullFlags,
        _node->type() == SceneNodeType::TYPE_VEGETATION || hasFlag(Flags::VEGETATION_TREE),
        HasComponents(ComponentType::ANIMATION), _node->type() == SceneNodeType::TYPE_TERRAIN, translucent,
        hasFlag(Flags::VEGETATION_TREE) );
    if ( rendering != nullptr ? !rendering->drawState(params._stagePass, defaultDrawState)
                              : !_node->renderState().drawState(params._stagePass, defaultDrawState) )
    {
        return FrustumCollision::FRUSTUM_OUT;
    }

    if ( _node->type() == SceneNodeType::TYPE_SKY )
    {
        return FrustumCollision::FRUSTUM_IN;
    }

    if ( RenderPassCuller::CullReflectionCategory( cullFlags,
                                                    _node->type() == SceneNodeType::TYPE_VEGETATION,
                                                    hasFlag( Flags::VEGETATION_TREE ),
                                                    usageContext() == NodeUsageContext::NODE_DYNAMIC ) )
    {
        return FrustumCollision::FRUSTUM_OUT;
    }

    if (usageContext() == NodeUsageContext::NODE_STATIC)
    {
        if (cullFlags & to_base(CullOptions::CULL_STATIC_NODES))
        {
            return FrustumCollision::FRUSTUM_OUT;
        }
    }
    else
    {
        if (cullFlags & to_base(CullOptions::CULL_DYNAMIC_NODES))
        {
            return FrustumCollision::FRUSTUM_OUT;
        }
    }

    if ((cullFlags & to_base(CullOptions::CULL_AGAINST_LOD)) && !hasFlag(Flags::IS_CONTAINER))
    {
        PROFILE_SCOPE("cullNode - LoD check", Profiler::Category::Scene );

        RenderingComponent* rComp = get<RenderingComponent>();
        const float2 renderRange = rComp->renderRange();
        const F32 minDistanceSQ = SQUARED(renderRange.min) * (renderRange.min < 0.f ? -1.f : 1.f); //Keep the sign. Might need it for rays or shadows.
        const F32 maxDistanceSQ = SQUARED(renderRange.max);

        F32 rangeDistanceSQ = distanceToClosestPointSQ;
        if ( params._rangeCameraEyePos != params._cameraEyePos && !hasFlag( Flags::VISIBILITY_LOCKED ) )
        {
            const BoundsComponent* bComp = get<BoundsComponent>();
            if ( bComp != nullptr )
            {
                rangeDistanceSQ = bComp->getBoundingBox().nearestPoint( params._rangeCameraEyePos ).distanceSquared( params._rangeCameraEyePos );
            }
        }
        // Vegetation ranges are horizontal, as in its cull shader.
        if ( _node->type() == SceneNodeType::TYPE_VEGETATION || hasFlag( Flags::VEGETATION_TREE ) )
        {
            const float3 closest = get<BoundsComponent>()->getBoundingBox().nearestPoint( params._rangeCameraEyePos );
            rangeDistanceSQ = SQUARED( closest.x - params._rangeCameraEyePos.x ) +
                              SQUARED( closest.z - params._rangeCameraEyePos.z );
        }

        // The bounds are in view space, so their distance to the eye means nothing
        const bool viewAttached = rComp->viewAttachment().attached();
        if ( viewAttached )
        {
            rangeDistanceSQ = 0.f;
        }

        if (!viewAttached && !IS_IN_RANGE_INCLUSIVE(rangeDistanceSQ, minDistanceSQ, maxDistanceSQ))
        {
            return FrustumCollision::FRUSTUM_OUT;
        }

        // We are in range, so proceed to LoD checks
        const U8 LoDLevel = rComp->getLoDLevel(rangeDistanceSQ, params._stagePass._stage, params._lodThresholds);
        if ((params._maxLoD > -1 && LoDLevel > params._maxLoD) || 
            LoDLevel > _node->renderState().maxLodLevel())
        {
            return FrustumCollision::FRUSTUM_OUT;
        }
    }

    return FrustumCollision::FRUSTUM_IN;
}

FrustumCollision SceneGraphNode::clippingCullNode(const NodeCullParams& params) const
{
    PROFILE_SCOPE("cullNode - Bounding Sphere - Clipping Planes Test", Profiler::Category::Scene );
    const BoundsComponent* bComp = get<BoundsComponent>();
    if (bComp)
    {
        auto& planes = params._clippingPlanes.planes();
        auto& states = params._clippingPlanes.planeState();
        const BoundingSphere& boundingSphere = bComp->getBoundingSphere();
        for (U8 i = 0u; i < to_U8(ClipPlaneIndex::COUNT); ++i) {
            if (!states[i])
            {
                continue;
            }

            if (PlaneBoundingSphereIntersect(planes[i], boundingSphere) == FrustumCollision::FRUSTUM_OUT)
            {
                // Fails the clipping plane test
                return FrustumCollision::FRUSTUM_OUT;
            }
        }
    }

    // We got here, so we insist on this node being parsed, even if we are missing a BoundsComponent
    // It will always pass clipping plane culling as it has no volume
    return FrustumCollision::FRUSTUM_IN;
}

namespace
{
    /// A pass can drop nodes that are too small to matter to it. An animated submesh is one part of a character, and its
    /// box is only as large as its current pose, so the whole character's size decides for all of its parts.
    /// An attachment that is a model of its own, such as a weapon, goes by its own size.
    [[nodiscard]] bool IsBelowSizeLimit( const SceneGraphNode& node, const BoundingBox& bounds, const F32 minExtent ) noexcept
    {
        if ( bounds.getExtent().maxComponent() >= std::max( minExtent, 0.f ) )
        {
            return false;
        }

        // A model's transform nodes can hold animated parts, and dropping one drops everything below it
        const SceneNodeType type = node.getNode().type();
        const bool isAnimatedPart = type == SceneNodeType::TYPE_SUBMESH && node.HasComponents( ComponentType::ANIMATION );
        if ( !isAnimatedPart && type != SceneNodeType::TYPE_TRANSFORM )
        {
            return true;
        }

        const SceneGraphNode* const model = AnimationComponent::CharacterRoot( node.parent() );
        if ( model == nullptr || model->getNode().type() != SceneNodeType::TYPE_MESH )
        {
            return true;
        }

        const BoundsComponent* const modelBounds = model->get<BoundsComponent>();
        return modelBounds == nullptr || modelBounds->getBoundingBox().getExtent().maxComponent() < minExtent;
    }
} // namespace

FrustumCollision SceneGraphNode::frustumCullNode(const NodeCullParams& params,
                                                 const U16 cullFlags,
                                                 F32& distanceToClosestPointSQ) const
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

    // Early-outs must not pass a previous node's distance to the render-range cull.
    distanceToClosestPointSQ = 0.f;

    const F32 maxDistanceSQ = SQUARED(params._cullMaxDistance);
    const BoundsComponent* bComp = get<BoundsComponent>();
    // We may also not have a BoundsComponent for whatever reason
    if ( bComp == nullptr )
    {
        return FrustumCollision::FRUSTUM_IN;
    }

    if ( const RenderingComponent* rendering = get<RenderingComponent>(); rendering != nullptr && rendering->viewAttachment().attached() )
    {
        return FrustumCollision::FRUSTUM_IN;
    }

    // We may also wish to always render this node for whatever reason (e.g. to preload shaders)
    // We may also wish to keep the sky always visible (e.g. for dynamic cubemaps)
    if ( hasFlag( Flags::VISIBILITY_LOCKED ) || _node->type() == SceneNodeType::TYPE_SKY )
    {
        return FrustumCollision::FRUSTUM_IN;
    }

    const BoundingBox& bounds = bComp->getBoundingBox();
    distanceToClosestPointSQ = bounds.nearestPoint( params._cameraEyePos ).distanceSquared( params._cameraEyePos );
    const F32 rangeDistanceSQ = params._rangeCameraEyePos == params._cameraEyePos
                                    ? distanceToClosestPointSQ
                                    : bounds.nearestPoint( params._rangeCameraEyePos ).distanceSquared( params._rangeCameraEyePos );
    if (rangeDistanceSQ > maxDistanceSQ)
    {
        return FrustumCollision::FRUSTUM_OUT;
    }

    if ( !RenderPassCuller::KeepAnySize( cullFlags, hasFlag( Flags::SHADOW_AT_ANY_SIZE ), hasFlag( Flags::IS_CONTAINER ) ) &&
         IsBelowSizeLimit( *this, bounds, params._minExtents.maxComponent() ) )
    {
        // Node is too small for the current render pass
        return FrustumCollision::FRUSTUM_OUT;
    }

    FrustumCollision collisionType = FrustumCollision::FRUSTUM_IN;
    if (cullFlags & to_base(CullOptions::CULL_AGAINST_FRUSTUM))
    {
        PROFILE_SCOPE("cullNode - Bounding Sphere & Box Frustum Test", Profiler::Category::Scene );
        // Sphere is in range, so check bounds primitives against the frustum
        if (bounds.containsPoint(params._cameraEyePos))
        {
            // We are inside the AABB, so INTERSECT is correct
            collisionType = FrustumCollision::FRUSTUM_INTERSECT;
        }
        else
        {
            I8 frustPlaneCache = params._stagePass._stage == RenderStage::DISPLAY
                               ? _frustPlaneCache.load( std::memory_order_relaxed ) : -1;

            // Check if the bounding sphere is in the frustum, as Frustum <-> Sphere check is fast
            collisionType = params._frustum->ContainsSphere(bComp->getBoundingSphere(), frustPlaneCache);
            if (collisionType == FrustumCollision::FRUSTUM_INTERSECT)
            {
                // If the sphere is not completely in the frustum, check the AABB
                collisionType = params._frustum->ContainsBoundingBox(bounds, frustPlaneCache);
            }
            if (params._stagePass._stage == RenderStage::DISPLAY)
            {
                _frustPlaneCache.store( frustPlaneCache, std::memory_order_relaxed );
            }
        }
    }

    return collisionType;
}

void SceneGraphNode::invalidateRelationshipCache(SceneGraphNode* source)
{
    if (source == this || !_relationshipCache.isValid())
    {
        return;
    }

    SendEvent(
    {
        ._type = ECS::CustomEvent::Type::RelationshipCacheInvalidated
    });

    _relationshipCache.invalidate();

    if (_parent && _parent->parent())
    {
        _parent->invalidateRelationshipCache(this);

        SharedLock<SharedMutex> r_lock(_children._lock);
        const U32 childCount = _children._count;
        for (U32 i = 0u; i < childCount; ++i)
        {
            if (!source || _children._data[i]->getGUID() != source->getGUID())
            {
                _children._data[i]->invalidateRelationshipCache(this);
            }
        }
    }
}

bool SceneGraphNode::saveCache(ByteBuffer& outputBuffer) const
{
    outputBuffer << BYTE_BUFFER_VERSION;

    const size_t block = outputBuffer.beginBlock();
    const bool nodeSaved = getNode().saveCache(outputBuffer);
    outputBuffer.endBlock(block);

    // loadCache always reads both parts
    const bool componentsSaved = _sceneGraph->GetECSManager().saveCache(this, outputBuffer);
    return nodeSaved && componentsSaved;
}

bool SceneGraphNode::loadCache(ByteBuffer& inputBuffer)
{
    auto tempVer = decltype(BYTE_BUFFER_VERSION){0};
    inputBuffer >> tempVer;

    size_t blockEnd = 0u;
    if (tempVer != BYTE_BUFFER_VERSION || !inputBuffer.readBlock(blockEnd) || !getNode().loadCache(inputBuffer))
    {
        return false;
    }
    DIVIDE_UNUSED(inputBuffer.rpos(blockEnd));

    return _sceneGraph->GetECSManager().loadCache(this, inputBuffer);
}

bool SceneGraphNode::DropSavedTransformEdit( const ECSManager& ecsManager, ByteBuffer& bufferInOut )
{
    auto version = decltype( BYTE_BUFFER_VERSION ){ 0 };
    bufferInOut >> version;

    size_t blockEnd = 0u;
    if ( version != BYTE_BUFFER_VERSION || !bufferInOut.readBlock( blockEnd ) )
    {
        return false;
    }
    DIVIDE_UNUSED( bufferInOut.rpos( blockEnd ) );

    return ecsManager.dropSavedTransformEdit( bufferInOut );
}

void SceneGraphNode::saveToXML(const ResourcePath& sceneLocation, XML::SaveSnapshot& snapshotOut) const
{
    saveToXML(sceneLocation, saveLocation(), snapshotOut);
}

void SceneGraphNode::saveToXML(const ResourcePath& sceneLocation, const NodeSaveLocation& location, XML::SaveSnapshot& snapshotOut) const
{
    if (!serialize())
    {
        return;
    }

    XML::FileSnapshot& file = snapshotOut._files.emplace_back();
    file._folder = sceneLocation / Paths::g_nodesSaveLocation;
    file._fileName = (location.fileName() + ".xml").c_str();
    file._progressMessage = Util::StringFormat("Saving node [ {} ] ...", name().c_str()).c_str();
    file._nodeGUID = getGUID();
    const XML::Node root = file._document.root();
    root.appendChild("static").setValue(usageContext() == NodeUsageContext::NODE_STATIC);

    getNode().saveToXML(root);

    for (const SGNComponent* component : Hacks._components)
    {
        component->saveToXML(root);
    }
    if (const TransformComponent* transform = get<TransformComponent>())
    {
        file._transformFileID = Attorney::TransformComponentSGN::pendingFileID(*transform);
        file._transformEdited = Attorney::TransformComponentSGN::edited(*transform);
    }

    saveChildSnapshots(sceneLocation, location, snapshotOut);
}

void SceneGraphNode::saveChildSnapshots(const ResourcePath& sceneLocation, const NodeSaveLocation& location, XML::SaveSnapshot& snapshotOut) const
{
    hashMap<U64, U32> generatedOccurrences;
    SharedLock<SharedMutex> r_lock(_children._lock);
    for ( size_t i = 0u; i < _children._data.size(); ++i )
    {
        const SceneGraphNode* child = _children.authoredAt( i );
        if ( child->simulationSpawned() )
        {
            continue;
        }
        const bool generated = child->generated();
        const U32 occurrence = generated ? generatedOccurrences[child->nameHash()]++ : 0u;
        const NodeSaveLocation childLocation = location.child(child->name().c_str(), generated, occurrence);
        child->saveToXML(sceneLocation, childLocation, snapshotOut);
    }
}

NodeLoadResult SceneGraphNode::loadFromXML( const ResourcePath& sceneLocation, bool& transformLoadedOut )
{
    transformLoadedOut = false;

    const ResourcePath targetFile{ saveFileName() + ".xml" };
    const ResourcePath savePath = sceneLocation / Paths::g_nodesSaveLocation / targetFile;

    XML::Document document;
    if ( !XML::readXML( savePath, document ) )
    {
        return NodeLoadResult::FAILED;
    }

    const XML::Node root      = document.root();
    SceneNode&      sceneNode = getNode();
    NodeLoadResult  result    = NodeLoadResult::COMPLETE;
    if ( serialize() && sceneNode.type() != SceneNodeType::TYPE_PARTICLE_EMITTER )
    {
        if ( sceneNode.matchesXML( root ) )
        {
            sceneNode.loadFromXML( root );
        }
        else
        {
            Console::errorfn( LOCALE_STR( "ERROR_SCENEGRAPH_FILE_SCENE_NODE_SAVED_ANOTHER_TYPE" ), name().c_str() );
            result = NodeLoadResult::COMPONENTS_ONLY;
        }
    }
    loadFromXML( root );
    // Same guard as EditorComponent::loadFromXML: an empty component element loads nothing
    transformLoadedOut =
        serialize() && get<TransformComponent>() != nullptr &&
        root.child( TypeUtil::ComponentTypeToString( ComponentType::TRANSFORM ) ).firstChild().valid();
    return result;
}

void SceneGraphNode::loadFromXML(const XML::Node& pt)
{
    if (!serialize())
    {
        return;
    }

    if (getNode().type() == SceneNodeType::TYPE_PARTICLE_EMITTER)
    {
        getNode().loadFromXML(pt);
    }

    U32 componentsToLoad = 0;
    for (auto i = 1u; i < to_base(ComponentType::COUNT) + 1; ++i)
    {
        const U32 componentBit = 1 << i;
        const ComponentType type = static_cast<ComponentType>(componentBit);
        if (pt.child(TypeUtil::ComponentTypeToString(type)).valid())
        {
            componentsToLoad |= componentBit;
        }
    }

    if (componentsToLoad != 0)
    {
        if (getNode().type() == SceneNodeType::TYPE_PARTICLE_EMITTER)
        {
            componentsToLoad &= ~to_base(ComponentType::NETWORKING);
        }
        AddComponents(componentsToLoad, false);
    }

    for (SGNComponent* component : Hacks._components)
    {
        component->loadFromXML(pt);
    }

    changeUsageContext(pt.child("static").value(false) ? NodeUsageContext::NODE_STATIC : NodeUsageContext::NODE_DYNAMIC);
}

void SceneGraphNode::setFlag(const Flags flag, const bool recursive)
{
    if (!hasFlag(flag))
    {
        _nodeFlags |= to_base(flag);
        ECS::CustomEvent evt
        {
           ._type = ECS::CustomEvent::Type::EntityFlagChanged,
           ._sourceCmp = nullptr,
           ._flag = to_U32(flag)
        };
        evt._dataPair._first = 1u;
        evt._dataPair._second = recursive ? 1u : 0u;

        SendEvent(MOV(evt));
    }

    if (recursive && PropagateFlagToChildren(flag))
    {
        SharedLock<SharedMutex> r_lock(_children._lock);
        const U32 childCount = _children._count;
        for (U32 i = 0u; i < childCount; ++i)
        {
            _children._data[i]->setFlag(flag, true);
        }
    }
}

void SceneGraphNode::clearFlag(const Flags flag, const bool recursive)
{
    if (hasFlag(flag))
    {
        _nodeFlags &= ~to_U32(flag);
        ECS::CustomEvent evt
        {
            ._type = ECS::CustomEvent::Type::EntityFlagChanged,
            ._sourceCmp = nullptr,
            ._flag = to_U32(flag)
        };
        evt._dataPair._first = 0u;
        evt._dataPair._second = recursive ? 1u : 0u;

        SendEvent(MOV(evt));
    }

    if (recursive && PropagateFlagToChildren(flag))
    {
        SharedLock<SharedMutex> r_lock(_children._lock);
        const U32 childCount = _children._count;
        for (U32 i = 0u; i < childCount; ++i)
        {
            _children._data[i]->clearFlag(flag, true);
        }
    }
}

void SceneGraphNode::SendEvent(ECS::CustomEvent&& event)
{
    if (_sceneGraph != nullptr)
    {
        _events.push(MOV(event));
        if (_events.requestDrain())
        {
            Attorney::SceneGraphSGN::onNodeEvent(_sceneGraph, this);
        }
    }
}

} //namespace Divide
