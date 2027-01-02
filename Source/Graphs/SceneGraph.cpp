// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/SceneGraph.h"
#include "Headers/SceneGraphIntersection.h"
#include "Headers/SceneStateCache.h"

#include "Core/Headers/Kernel.h"
#include "Core/Headers/RenderSmokeTest.h"
#include "Core/Headers/ByteBuffer.h"
#include "Core/Resources/Headers/ResourceCache.h"

#include "Geometry/Material/Headers/Material.h"
#include "Managers/Headers/FrameListenerManager.h"
#include "Managers/Headers/ProjectManager.h"
#include "Utility/Headers/Localization.h"
#include "Scenes/Headers/SceneEnvironmentProbePool.h"
#include "Geometry/Shapes/Headers/Object3D.h"
#include "Physics/Headers/PXDevice.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "Rendering/Lighting/Headers/LightPool.h"
#include "Platform/File/Headers/FileManagement.h"

#include "ECS/Systems/Headers/ECSManager.h"
#include "ECS/Systems/Headers/BoundsSystem.h"
#include "ECS/Systems/Headers/TransformSystem.h"
#include "ECS/Systems/Headers/RigidBodySystem.h"
#include "ECS/Systems/Headers/CharacterControllerSystem.h"
#include "ECS/Components/Headers/BoundsComponent.h"
#include "ECS/Components/Headers/CharacterControllerComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"
#include "ECS/Components/Headers/RigidBodyComponent.h"
#include "ECS/Components/Headers/RenderingComponent.h"

#include <ECS/SystemManager.h>

#include <ECS/EntityManager.h>

namespace Divide
{

    namespace
    {
        constexpr U16 BYTE_BUFFER_VERSION = 2u;
        constexpr U32 g_nodesPerPartition = 32u;
        thread_local const SceneGraph* g_processingEventGraph = nullptr;

        [[nodiscard]] bool IsShadowCaster( const SceneGraphNode& node, const bool previouslyCastShadows = false ) noexcept
        {
            const RenderingComponent* rendering = node.get<RenderingComponent>();
            return rendering != nullptr &&
                   Divide::IsShadowCaster(node.getNode().type(), previouslyCastShadows ||
                       rendering->renderOptionEnabled(RenderingComponent::RenderOptions::CAST_SHADOWS));
        }

        // The size test of SceneGraphNode::frustumCullNode
        [[nodiscard]] CasterSizeCull ShadowSizeCull( const SceneGraphNode& node ) noexcept
        {
            if ( node.hasFlag( SceneGraphNode::Flags::VISIBILITY_LOCKED ) )
            {
                return CasterSizeCull::NONE;
            }
            return node.hasFlag( SceneGraphNode::Flags::SHADOW_AT_ANY_SIZE ) ? CasterSizeCull::UNMARKED_BANDS : CasterSizeCull::ALL_BANDS;
        }

        // Everything that makes a node static geometry except its current usage context.
        [[nodiscard]] bool IsStaticGeometryCandidate( const SceneGraphNode& node ) noexcept
        {
            const SceneNodeType type = node.getNode().type();
            if ( node.hasFlag( SceneGraphNode::Flags::VEGETATION_TREE ) ||
                 !(IsPrimitive( type ) || type == SceneNodeType::TYPE_SUBMESH ||
                   type == SceneNodeType::TYPE_TERRAIN || type == SceneNodeType::TYPE_VEGETATION) )
            {
                return false;
            }

            for ( const SceneGraphNode* parent = node.parent(); parent != nullptr; parent = parent->parent() )
            {
                if ( parent->getNode().type() == SceneNodeType::TYPE_SKY )
                {
                    return false;
                }
            }
            return true;
        }

        [[nodiscard]] bool IsStaticGeometry( const SceneGraphNode& node ) noexcept
        {
            return node.usageContext() == NodeUsageContext::NODE_STATIC && IsStaticGeometryCandidate( node );
        }

        [[nodiscard]] bool ValidBounds( const BoundingBox& bounds ) noexcept
        {
            return std::isfinite( bounds._min.x ) && std::isfinite( bounds._min.y ) && std::isfinite( bounds._min.z ) &&
                   std::isfinite( bounds._max.x ) && std::isfinite( bounds._max.y ) && std::isfinite( bounds._max.z ) &&
                   bounds._min.x <= bounds._max.x && bounds._min.y <= bounds._max.y && bounds._min.z <= bounds._max.z;
        }
    };

    BoundingSphere SceneGraph::GetBounds( const SceneGraphNode* sgn )
    {
        if ( sgn != nullptr )
        {
            const BoundsComponent* bComp = sgn->get<BoundsComponent>();
            if ( bComp != nullptr )
            {
                return bComp->getBoundingSphere();
            }

            const TransformComponent* tComp = sgn->get<TransformComponent>();
            if ( tComp != nullptr )
            {
                return BoundingSphere{ tComp->getWorldPosition() , std::max(tComp->getLocalScale().maxComponent() * 2.f, 1.f) };
            }
        }

        return BoundingSphere{ VECTOR3_ZERO , EPSILON_F32 };;
    }

    SceneGraph::SceneGraph( Scene& parentScene )
        : FrameListener( "SceneGraph", parentScene.context().kernel().frameListenerMgr(), 1 )
        , SceneComponent( parentScene )
    {
        _ecsManager = std::make_unique<ECSManager>( parentScene.context(), GetECSEngine() );
    }

    SceneGraph::~SceneGraph()
    {
        DIVIDE_ASSERT(_root == nullptr);
    }

    SceneGraphNode* SceneGraph::createSceneGraphNode( PlatformContext& context, SceneGraph* sceneGraph, const SceneGraphNodeDescriptor& descriptor )
    {   
        LockGuard<Mutex> u_lock( _nodeCreateMutex );
        const ECS::EntityId nodeID = GetEntityManager()->CreateEntity<SceneGraphNode>( context, sceneGraph, descriptor );
        return static_cast<SceneGraphNode*>(GetEntityManager()->GetEntity( nodeID ));
    }

    SceneGraphNode* SceneGraph::createDetachedNode( SceneGraphNodeDescriptor& descriptorInOut )
    {
        descriptorInOut._isDetached   = true;
        descriptorInOut._serialize    = false;
        descriptorInOut._usageContext = NodeUsageContext::NODE_DYNAMIC;
        SceneGraphNode* const node = createSceneGraphNode( parentScene().context(), this, descriptorInOut );
        if ( node != nullptr )
        {
            Attorney::SceneGraphNodeSceneGraph::PostLoadDetached( node );
        }
        return node;
    }

    void SceneGraph::load()
    {
        DIVIDE_ASSERT( _root == nullptr );
        _hasStaticGeometryBounds = false;
        _computedStaticGeometryRevision = 0u;
        _staticGeometryRevision.fetch_add( 1u, std::memory_order_relaxed );

        ResourceDescriptor<TransformNode> nodeDescriptor{"ROOT"};
        
        SceneGraphNodeDescriptor rootDescriptor = {};
        rootDescriptor._name = "ROOT";
        rootDescriptor._nodeHandle = FromHandle(CreateResource(  nodeDescriptor ));
        rootDescriptor._componentMask = to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::BOUNDS );
        rootDescriptor._usageContext = NodeUsageContext::NODE_STATIC;

       _root = createSceneGraphNode( parentScene().context(), this, rootDescriptor );
        onNodeAdd( _root );
    }

    void SceneGraph::unload()
    {
        Console::d_printfn( LOCALE_STR( "DELETE_SCENEGRAPH" ) );

        _unloading = true;
        destroySceneGraphNode( _root );
        _unloading = false;
        DIVIDE_ASSERT( _root == nullptr );

        _pendingDeletion.clear();
        _collisionBroadphase.clear();
        _hasStaticGeometryBounds = false;
    }

    void SceneGraph::invalidateStaticGeometryBounds() noexcept
    {
        _staticGeometryRevision.fetch_add( 1u, std::memory_order_relaxed );
    }

    void SceneGraph::invalidateWorldAO( const SceneGraphNode& node, const bool previouslyStatic,
                                        const bool previouslyCastShadows ) noexcept
    {
        const RenderingComponent* rendering = node.get<RenderingComponent>();
        if (rendering != nullptr && rendering->affectsWorldAO())
        {
            invalidateWorldAO();
        }
        invalidateStaticShadows( node, previouslyStatic, previouslyCastShadows );
    }

    void SceneGraph::invalidateStaticShadows( const SceneGraphNode& node, const bool previouslyStatic,
                                              const bool previouslyCastShadows ) noexcept
    {
        const bool isStatic = previouslyStatic || node.usageContext() == NodeUsageContext::NODE_STATIC;
        if ( isStatic && IsShadowCaster( node, previouslyCastShadows ) )
        {
            _staticShadowRevision.fetch_add( 1u, std::memory_order_relaxed );
        }
    }

    void SceneGraph::invalidateStaticGeometryBounds( const SceneGraphNode& node ) noexcept
    {
        if ( IsStaticGeometry( node ) )
        {
            invalidateStaticGeometryBounds();
        }
    }

    void SceneGraph::invalidateStaticGeometryBounds( const SceneGraphNode& node, const bool previouslyStatic ) noexcept
    {
        if ( (previouslyStatic || node.usageContext() == NodeUsageContext::NODE_STATIC) && IsStaticGeometryCandidate( node ) )
        {
            invalidateStaticGeometryBounds();
        }
    }

    void SceneGraph::invalidateShadowBounds( const SceneGraphNode& node, const BoundingSphere& previous,
                                             const bool previousStatic, const bool previouslyCastShadows )
    {
        if ( node.isDetached() ) [[unlikely]]
        {
            return;
        }
        invalidateWorldAO( node, previousStatic, previouslyCastShadows );
        const BoundsComponent* bounds = node.get<BoundsComponent>();
        if ( bounds != nullptr && IsShadowCaster(node, previouslyCastShadows) )
        {
            LightPool* pool = Attorney::SceneGraph::getLightPool( &parentScene() );
            pool->onVolumeChanged( previous, previousStatic, bounds->getBoundingSphere(),
                                   node.usageContext() == NodeUsageContext::NODE_STATIC,
                                   ShadowSizeCull( node ) );
        }
    }

    void SceneGraph::updateStaticGeometryBounds()
    {
        const U64 revision = _staticGeometryRevision.load( std::memory_order_relaxed );
        if ( revision == _computedStaticGeometryRevision ) [[likely]]
        {
            return;
        }

        BoundingBox bounds{};
        bool hasBounds = false;
        constexpr SceneNodeType types[]
        {
            SceneNodeType::TYPE_SPHERE_3D,
            SceneNodeType::TYPE_BOX_3D,
            SceneNodeType::TYPE_QUAD_3D,
            SceneNodeType::TYPE_SUBMESH,
            SceneNodeType::TYPE_TERRAIN,
            SceneNodeType::TYPE_VEGETATION
        };
        SharedLock<SharedMutex> r_lock( _nodesByTypeLock );
        for ( const SceneNodeType type : types )
        {
            for ( const SceneGraphNode* node : _nodesByType[to_base( type )] )
            {
                if ( !IsStaticGeometry( *node ) || node->getNode().getState() != ResourceState::RES_LOADED )
                {
                    continue;
                }

                const SceneNode& source = node->getNode();
                const BoundingBox localBounds = source.getBounds();
                BoundingBox worldBounds = localBounds;
                if ( !ValidBounds( worldBounds ) ) [[unlikely]]
                {
                    Console::errorfn( LOCALE_STR( "ERROR_SCENEGRAPH_INVALID_STATIC_GEOMETRY_BOUNDS_SCENE_NODE" ), node->name().c_str() );
                    continue;
                }
                if ( !source.boundsInWorldSpace() )
                {
                    const TransformComponent* transform = node->get<TransformComponent>();
                    if ( transform == nullptr ) [[unlikely]]
                    {
                        Console::errorfn( LOCALE_STR( "ERROR_SCENEGRAPH_STATIC_SCENE_NODE_HAS_NO_TRANSFORM" ), node->name().c_str() );
                        continue;
                    }
                    worldBounds.transform( localBounds, transform->getWorldMatrix() );
                }
                if ( !ValidBounds( worldBounds ) ) [[unlikely]]
                {
                    Console::errorfn( LOCALE_STR( "ERROR_SCENEGRAPH_INVALID_TRANSFORMED_STATIC_GEOMETRY_BOUNDS_SCEN" ), node->name().c_str() );
                    continue;
                }

                if ( hasBounds )
                {
                    bounds.add( worldBounds );
                }
                else
                {
                    bounds = worldBounds;
                    hasBounds = true;
                }
            }
        }

        _staticGeometryBounds = bounds;
        _hasStaticGeometryBounds = hasBounds;
        _computedStaticGeometryRevision = revision;
        if ( hasBounds )
        {
            Console::d_printfn( LOCALE_STR( "LOG_SCENEGRAPH_SCENE_STATIC_GEOMETRY_HEIGHT_RANGE" ),
                                parentScene().resourceName().c_str(), bounds._min.y, bounds._max.y );
        }
        else
        {
            Console::warnfn( LOCALE_STR( "WARN_SCENEGRAPH_SCENE_HAS_NO_LOADED_STATIC_GEOMETRY" ),
                             parentScene().resourceName().c_str() );
        }
    }

    bool SceneGraph::staticGeometryBounds( BoundingBox& boundsOut ) const noexcept
    {
        if ( !_hasStaticGeometryBounds )
        {
            return false;
        }
        boundsOut = _staticGeometryBounds;
        return true;
    }

    void SceneGraph::addToDeleteQueue( const I64 guid )
    {
        _pendingDeletion.push( guid );
    }

    void SceneGraph::onNodeUpdated( const SceneGraphNode& node )
    {
        if ( node.isDetached() ) [[unlikely]]
        {
            return;
        }
        invalidateWorldAO(node);
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        //ToDo: Maybe add particles too? -Ionut
        if ( Is3DObject( node.getNode().type() ) )
        {
            SceneEnvironmentProbePool* probes = Attorney::SceneGraph::getEnvProbes( &parentScene() );
            probes->onNodeUpdated( node );
        }
        else if ( node.getNode().type() == SceneNodeType::TYPE_SKY )
        {
            SceneEnvironmentProbePool::SkyLightNeedsRefresh( true );
        }
    }

    void SceneGraph::onNodeShaderReady( const SceneGraphNode& node )
    {
        if ( node.isDetached() ) [[unlikely]]
        {
            return;
        }
        onNodeUpdated( node );

        // A caster whose shadow shader just became ready starts drawing into shadow maps that were built without it
        const BoundsComponent* bComp = node.get<BoundsComponent>();
        if ( bComp != nullptr && IsShadowCaster( node ) )
        {
            LightPool* pool = Attorney::SceneGraph::getLightPool( &parentScene() );
            pool->onVolumeMoved( bComp->getBoundingSphere(),
                                 node.usageContext() == NodeUsageContext::NODE_STATIC,
                                 ShadowSizeCull( node ) );
        }
    }

    void SceneGraph::onNodePosed( const SceneGraphNode& node, const bool poseInterpolates )
    {
        if ( node.isDetached() ) [[unlikely]]
        {
            return;
        }
        invalidateWorldAO( node );
        const BoundsComponent* const bounds = node.get<BoundsComponent>();
        if ( bounds != nullptr && IsShadowCaster( node ) )
        {
            // The event drain reports either a spatial change or a pose change for this node.
            _movedShadowCasters.add(
            {
                ._volume           = bounds->getBoundingSphere(),
                ._sizeCull         = ShadowSizeCull( node ),
                ._isStatic         = node.usageContext() == NodeUsageContext::NODE_STATIC,
                ._poseInterpolates = poseInterpolates
            } );
        }
    }

    void SceneGraph::onNodeSpatialChange( const SceneGraphNode& node, const bool poseInterpolates )
    {
        if ( node.isDetached() ) [[unlikely]]
        {
            return;
        }
        if ( _measureUpdateStats ) [[unlikely]]
        {
            _updateStats._spatialProcessed.fetch_add( 1u, std::memory_order_relaxed );
        }
        invalidateWorldAO(node);
        BoundsComponent* bComp = node.get<BoundsComponent>();
        if ( bComp != nullptr )
        {
            PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

            // Taken even if nothing casts a shadow, so a node that starts to cast one later does not report an old place
            const std::optional<BoundingSphere> previousVolume = bComp->_previousBounds.take();
            if ( IsShadowCaster(node) )
            {
                // Only the event drain gets here, at most once per node, and it made room for every node
                _movedShadowCasters.add(
                {
                    ._volume           = bComp->getBoundingSphere(),
                    ._previousVolume   = previousVolume,
                    ._sizeCull         = ShadowSizeCull( node ),
                    ._isStatic         = node.usageContext() == NodeUsageContext::NODE_STATIC,
                    ._poseInterpolates = poseInterpolates
                } );
            }

            // HandleIntersection needs a collision callback on at least one of the two rigid bodies.
            // Static nodes never initiate queries, so simultaneous
            // static/dynamic SPATIAL_CHANGED drains do not emit duplicate onCollision callbacks.
            if ( !node.simulationRemoved() &&
                 _collisionBroadphase.hasListeners() &&
                 node.usageContext() != NodeUsageContext::NODE_STATIC &&
                 bComp->collisionsEnabled() &&
                 node.get<RigidBodyComponent>() != nullptr )
            {
                const U32 visited = updateCollisions( node, *bComp );
                if ( _measureUpdateStats ) [[unlikely]]
                {
                    _updateStats._collisionWalks.fetch_add( 1u, std::memory_order_relaxed );
                    _updateStats._collisionNodesVisited.fetch_add( visited, std::memory_order_relaxed );
                }
            }
        }

        Attorney::SceneGraph::onNodeSpatialChange(&parentScene(), node);
    }

    U32 SceneGraph::updateCollisions( const SceneGraphNode& node, BoundsComponent& boundsA )
    {
        const RigidBodyComponent* rigidBody = node.get<RigidBodyComponent>();

        fixed_vector<BoundsComponent*, 16u, true> hits;
        const U32 visited = _collisionBroadphase.query(
            node.getGUID(),                                       //queryGuid
            boundsA.getBoundingSphere(),                          //querySphere
            boundsA.getBoundingBox(),                             //queryBox
            node.usageContext() == NodeUsageContext::NODE_STATIC, //queryIsStatic
            rigidBody != nullptr && rigidBody->hasCollisionCbk(), //queryHasListener
            hits );                                               //hitsOut

        if ( !hits.empty() )
        {
            LockGuard<Mutex> w_lock( _intersectionsLock );
            for ( BoundsComponent* boundsB : hits )
            {
                IntersectionRecord& ir = _intersectionsCache.emplace_back();
                ir._intersectedObject1 = &boundsA;
                ir._intersectedObject2 = boundsB;
                ir._hasHit = true;
            }
        }

        return visited;
    }

    namespace
    {
        [[nodiscard]] bool IsCollisionPathEnabled( const SceneGraphNode& node )
        {
            for ( const SceneGraphNode* curr = &node; curr != nullptr; curr = curr->parent() )
            {
                const BoundsComponent* bComp = curr->get<BoundsComponent>();
                if ( curr->simulationRemoved() || bComp == nullptr || !bComp->collisionsEnabled() )
                {
                    return false;
                }
            }
            return true;
        }

        [[nodiscard]] bool IsAncestorOrDescendant( const SceneGraphNode* a, const SceneGraphNode* b ) noexcept
        {
            if ( a == nullptr || b == nullptr )
            {
                return false;
            }

            for ( const SceneGraphNode* curr = b->parent(); curr != nullptr; curr = curr->parent() )
            {
                if ( curr == a )
                {
                    return true;
                }
            }

            for ( const SceneGraphNode* curr = a->parent(); curr != nullptr; curr = curr->parent() )
            {
                if ( curr == b )
                {
                    return true;
                }
            }

            return false;
        }
    }

    void SceneGraph::updateCollisionRegistration( const SceneGraphNode& node )
    {
        const bool pathEnabled = IsCollisionPathEnabled( node );
        BoundsComponent* bComp = node.get<BoundsComponent>();
        const RigidBodyComponent* rigidBody = node.get<RigidBodyComponent>();
        if ( pathEnabled && bComp != nullptr && rigidBody != nullptr )
        {
            _collisionBroadphase.registerOrUpdate( node.getGUID(),
                                                   bComp,
                                                   node.usageContext() == NodeUsageContext::NODE_STATIC,
                                                   rigidBody->hasCollisionCbk() );
        }
        else
        {
            _collisionBroadphase.unregister( node.getGUID() );
        }

        const auto& children = node.getChildren();
        SharedLock<SharedMutex> r_lock( children._lock );
        for ( U32 i = 0u; i < children._count; ++i )
        {
            if ( const SceneGraphNode* child = children._data[i] )
            {
                updateCollisionRegistration( *child );
            }
        }
    }

    void SceneGraph::unregisterCollisionNode( const I64 guid )
    {
        _collisionBroadphase.unregister( guid );
    }

    void SceneGraph::unregisterCollisionSubtree( const SceneGraphNode& node )
    {
        _collisionBroadphase.unregister( node.getGUID() );
        node.visitDescendants( [this]( const SceneGraphNode& child )
        {
            _collisionBroadphase.unregister( child.getGUID() );
            return SceneGraphNode::VisitResult::CONTINUE;
        } );
    }

    void SceneGraph::updateCollisionListener( const I64 guid, const bool hasListener )
    {
        _collisionBroadphase.updateListener( guid, hasListener );
    }

    void SceneGraph::updateCollisionUsageContext( const I64 guid, const bool isStatic )
    {
        _collisionBroadphase.updateStaticState( guid, isStatic );
    }

    void SceneGraph::onNodeMoved( const SceneGraphNode& node )
    {
        if ( node.isDetached() ) [[unlikely]]
        {
            return;
        }
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );
        invalidateStaticGeometryBounds( node );
        onNodeUpdated( node );
        Attorney::SceneGraph::onNodeMoved( &parentScene(), node );
    }

    void SceneGraph::onNodeDestroy( SceneGraphNode* oldNode )
    {
        if ( oldNode->isDetached() ) [[unlikely]]
        {
            return;
        }
        invalidateWorldAO( *oldNode );
        Camera::ReleaseTarget( oldNode->get<TransformComponent>() );
        if ( oldNode == _root )
        {
            return;
        }

        if ( !_unloading )
        {
            const BoundsComponent* bounds = oldNode->get<BoundsComponent>();
            if ( bounds != nullptr && IsShadowCaster( *oldNode ) )
            {
                LightPool* pool = Attorney::SceneGraph::getLightPool( &parentScene() );
                pool->onVolumeMoved( bounds->getBoundingSphere(),
                                     oldNode->usageContext() == NodeUsageContext::NODE_STATIC,
                                     ShadowSizeCull( *oldNode ) );
            }
        }

        Attorney::SceneGraph::onNodeDestroy( &parentScene(), oldNode );
    }

    void SceneGraph::onNodeDestroyed( SceneGraphNode* oldNode )
    {
        if ( oldNode->isDetached() ) [[unlikely]]
        {
            LockGuard<RecursiveMutex> lifetimeLock( _nodeEventLifetimeLock );
            LockGuard<Mutex> eventLock( _nodeEventLock );
            erase_if( _nodeEventQueue, [oldNode]( const SceneGraphNode* node ) noexcept
            {
                return node == oldNode;
            } );
            return;
        }
        invalidateStructure();
        const I64 guid = oldNode->getGUID();
        const bool isRoot = oldNode == _root;

        _collisionBroadphase.unregister( guid );

        {
            LockGuard<SharedMutex> w_lock( _nodesByTypeLock );
            erase_if( _nodesByType[to_base( oldNode->getNode().type() )],
                      [guid]( SceneGraphNode* node )-> bool
                      {
                          return node && node->getGUID() == guid;
                      } );
            _nodesByGUID.erase( guid );
            erase( _nodesDrawingViews, oldNode );
            erase( _mirrorNodes, oldNode );
        }
        if ( !isRoot )
        {
            invalidateStaticGeometryBounds( *oldNode );
        }
        {
            LockGuard<RecursiveMutex> lifetimeLock( _nodeEventLifetimeLock );
            LockGuard<Mutex> w_lock( _nodeEventLock );
            erase_if( _nodeEventQueue,
                      [oldNode]( const SceneGraphNode* node )-> bool
                      {
                          return node == oldNode;
                      } );
        }
        if ( isRoot )
        {
            return;
        }
        {
            LockGuard<Mutex> w_lock( _nodeParentChangeLock );
            erase_if( _nodeParentChangeQueue,
                      [guid]( SceneGraphNode* node )-> bool
                      {
                          return node && node->getGUID() == guid;
                      } );
        }

        _nodeListChanged = true;
    }

    void SceneGraph::onNodeAdd( SceneGraphNode* newNode, const bool reparented )
    {
        if ( newNode->isDetached() ) [[unlikely]]
        {
            return;
        }
        invalidateWorldAO(*newNode);
        updateCollisionRegistration( *newNode );
        if ( reparented )
        {
            newNode->invalidateWorldAO();
            invalidateStaticGeometryBounds();
        }
        else
        {
            LockGuard<SharedMutex> w_lock( _nodesByTypeLock );
            _nodesByType[to_base( newNode->getNode().type() )].push_back( newNode );
            _nodesByGUID.emplace( newNode->getGUID(), newNode );
            invalidateStaticGeometryBounds( *newNode );
        }

        Attorney::SceneGraph::onNodeAdd( &parentScene(), newNode, reparented );
        _nodeListChanged = true;
    }

    bool SceneGraph::removeNodesByType( const SceneNodeType nodeType )
    {
        return _root != nullptr && getRoot()->removeNodesByType( nodeType );
    }

    bool SceneGraph::removeNode( const I64 guid, const bool permanent )
    {
        SceneGraphNode* node = findNode( guid );
        if ( !removeNode( node ) )
        {
            return false;
        }
        if ( permanent )
        {
            Attorney::SceneGraphNodeSceneGraph::MarkPermanentRemoval( *node );
        }
        return true;
    }

    bool SceneGraph::removeNode( SceneGraphNode* node )
    {
        if ( node && !node->generated() )
        {
            SceneGraphNode* parent = node->parent();
            if ( parent )
            {
                if ( !parent->removeChildNode( node, true ) )
                {
                    return false;
                }
            }

            return true;
        }

        return false;
    }

    bool SceneGraph::frameStarted( [[maybe_unused]] const FrameEvent& evt )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        // A scene that is still loading on a loader thread owns its graph and ECS engine until the main thread activates it
        if ( parentScene().getState() != ResourceState::RES_LOADED )
        {
            return true;
        }

        // Gather all nodes at the start of the frame only if we added/removed any of them
        if ( _nodeListChanged.exchange( false ) )
        {
            // Very rarely called
            _nodeList.clear();
            Attorney::SceneGraphNodeSceneGraph::getAllNodes( _root, _nodeList );
        }

        {
            PROFILE_SCOPE( "ECS::OnFrameStart", Profiler::Category::Scene );
            GetECSEngine().OnFrameStart();
        }
        return true;
    }

    void SceneGraph::tickPhysics( const U64 gameTickUS )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Physics );

        ECS::SystemManager* systems = GetECSEngine().GetSystemManager();
        if ( systems == nullptr )
        {
            return;
        }

        RigidBodySystem* rigidBodies = systems->GetSystem<RigidBodySystem>();
        CharacterControllerSystem* characters = systems->GetSystem<CharacterControllerSystem>();
        const bool hasBodies = rigidBodies != nullptr && rigidBodies->hasComponents();
        const bool hasCharacters = characters != nullptr && characters->hasComponents();
        if ( !hasBodies && !hasCharacters )
        {
            return;
        }

        PXDevice& pfx = parentScene().context().pfx();
        const U64 simulatedStepUS = pfx.simulatedTickUS( gameTickUS );
        if ( hasBodies )
        {
            rigidBodies->syncExistingBodies( simulatedStepUS );
        }
        if ( hasCharacters )
        {
            characters->syncExistingCharacters();
        }
        pfx.fixedUpdate( simulatedStepUS );
    }

    void SceneGraph::logUpdateStats()
    {
        if ( ++_statsPresents < Config::SmokeCapture::SCENE_GRAPH_STATS_INTERVAL_PRESENTS )
        {
            return;
        }

        const U32 eventNodes = _updateStats._eventNodes.exchange( 0u, std::memory_order_relaxed );
        const U32 shaderReady = _updateStats._shaderReadyEvents.exchange( 0u, std::memory_order_relaxed );
        const U32 spatialRequests = _updateStats._spatialRequests.exchange( 0u, std::memory_order_relaxed );
        const U32 spatialProcessed = _updateStats._spatialProcessed.exchange( 0u, std::memory_order_relaxed );
        const U32 collisionWalks = _updateStats._collisionWalks.exchange( 0u, std::memory_order_relaxed );
        const U32 collisionVisited = _updateStats._collisionNodesVisited.exchange( 0u, std::memory_order_relaxed );
        if ( eventNodes > 0u )
        {
            Console::printfn( "[PerfMetrics] sceneGraph presents={} updates={} eventNodes={} shaderReady={} spatialRequests={} spatialProcessed={} collisionWalks={} collisionNodesVisited={} eventQueueMS total={:.3f} max={:.3f}",
                              _statsPresents, _statsUpdates, eventNodes, shaderReady, spatialRequests, spatialProcessed, collisionWalks, collisionVisited,
                              Time::MicrosecondsToMilliseconds<D64>( _statsEventQueueUS ),
                              Time::MicrosecondsToMilliseconds<D64>( _statsEventQueueMaxUS ) );
        }
        _statsEventQueueUS = 0u;
        _statsEventQueueMaxUS = 0u;
        _statsUpdates = 0u;
        _statsPresents = 0u;
    }

    bool SceneGraph::frameEnded( [[maybe_unused]] const FrameEvent& evt )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        if ( parentScene().getState() != ResourceState::RES_LOADED )
        {
            return true;
        }

        if ( RenderSmokeTest::PerfModeRequested() ) [[unlikely]]
        {
            logUpdateStats();
        }

        {
            PROFILE_SCOPE( "ECS::OnFrameEnd", Profiler::Category::Scene );
            GetECSEngine().OnFrameEnd();
        }
        {
            PROFILE_SCOPE( "Process parent change queue", Profiler::Category::Scene );
            LockGuard<Mutex> w_lock( _nodeParentChangeLock );
            for ( SceneGraphNode* node : _nodeParentChangeQueue )
            {
                Attorney::SceneGraphNodeSceneGraph::changeParent( node );
            }
            _nodeParentChangeQueue.clear();
        }
        processRemovals();
        return true;
    }

    void SceneGraph::processRemovals()
    {
        LockGuard<RecursiveMutex> lifetimeLock( _nodeEventLifetimeLock );
        _pendingDeletion.drain(
            [this]( const I64 guid )
            {
                return findNodeByGUID( guid );
            },
            [this]( SceneGraphNode& node )
            {
                if ( SceneGraphNode* parent = node.parent() )
                {
                    if ( parentScene().simulationBaseline().active() &&
                         Attorney::SceneGraphNodeSceneGraph::RetainOnRemoval( node ) )
                    {
                        auto& children = parent->getChildren();
                        {
                            LockGuard<SharedMutex> lock( children._lock );
                            children.suspend( &node );
                        }
                        setSubtreeRemoved( node, true );
                        Attorney::SceneGraphNodeSceneGraph::ChildrenChanged( *parent );
                        GetECSManager().invalidateComponentCaches();
                    }
                    else
                    {
                        Attorney::SceneGraphNodeSceneGraph::destroyChild( parent, node.getGUID() );
                    }
                }
            } );
    }

    void SceneGraph::setSubtreeRemoved( SceneGraphNode& node, const bool removed )
    {
        if ( removed )
        {
            node.clearFlag( SceneGraphNode::Flags::SELECTED, false );
            node.clearFlag( SceneGraphNode::Flags::HOVERED, false );
        }
        Attorney::SceneGraphNodeSceneGraph::SetRemoved( node, removed );
        onNodeShaderReady( node );
        {
            LockGuard<SharedMutex> lock( _nodesByTypeLock );
            auto&                  nodes = _nodesByType[to_base( node.getNode().type() )];
            if ( removed )
            {
                erase_if( nodes,
                          [&node]( const SceneGraphNode* current )
                          {
                              return current == &node;
                          } );
            }
            else
            {
                nodes.push_back( &node );
            }
        }
        if ( RigidBodyComponent* body = node.get<RigidBodyComponent>() )
        {
            RigidBodyComponent::Attorney::SetSimulationActive( *body, !removed );
        }
        if ( removed )
        {
            _collisionBroadphase.unregister( node.getGUID() );
            if ( auto* controller = node.get<CharacterControllerComponent>() )
            {
                CharacterControllerComponent::Attorney::character( *controller, nullptr );
            }
            Attorney::SceneGraph::OnNodeRemoved( &parentScene(), &node );
        }
        else
        {
            Attorney::SceneGraph::onNodeAdd( &parentScene(), &node, false );
        }
        invalidateStructure();
        node.invalidateWorldAO();
        invalidateStaticGeometryBounds();
        _nodeListChanged = true;

        const auto& children = node.getChildren();
        for ( U32 i = 0u; i < children._count; ++i )
        {
            setSubtreeRemoved( *children._data[i], removed );
        }
    }

    void SceneGraph::restoreChildren( SceneGraphNode& parent )
    {
        auto& children = parent.getChildren();
        if ( children._count < children._data.size() )
        {
            for ( size_t i = children._count; i < children._data.size(); ++i )
            {
                SceneGraphNode& child = *children._data[i];
                setSubtreeRemoved( child, false );
                updateCollisionRegistration( child );
            }
            {
                LockGuard<SharedMutex> lock( children._lock );
                children.restore();
            }
            Attorney::SceneGraphNodeSceneGraph::ChildrenChanged( parent );
            GetECSManager().invalidateComponentCaches();
        }

        for ( U32 i = children._count; i > 0u; --i )
        {
            SceneGraphNode& child = *children._data[i - 1u];
            if ( child.simulationSpawned() )
            {
                Attorney::SceneGraphNodeSceneGraph::destroyChild( &parent, child.getGUID() );
            }
            else
            {
                restoreChildren( child );
            }
        }
    }

    void SceneGraph::restoreSimulationNodes()
    {
        processRemovals();
        if ( _root != nullptr )
        {
            restoreChildren( *_root );
        }
    }

    void SceneGraph::sceneUpdate( const U64 deltaTimeUS, SceneState& sceneState )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        const F32 msTime = Time::MicrosecondsToMilliseconds<F32>( deltaTimeUS );

        TaskPool& threadPool = parentScene().context().taskPool(TaskPoolType::HIGH_PRIORITY);

        {
            PROFILE_SCOPE( "ECS::PreUpdate", Profiler::Category::Scene );
            GetECSEngine().PreUpdate( msTime );
        }
        {
            PROFILE_SCOPE( "ECS::Update", Profiler::Category::Scene );
            const auto& emitters = getNodesByType(SceneNodeType::TYPE_PARTICLE_EMITTER);
            BoundsSystem* bounds = nullptr;
            struct ParticleTick
            {
                const vector<SceneGraphNode*>& _emitters;
                TaskPool& _pool;
                SceneState& _state;
                U64 _deltaUS;
            } particleTick{emitters, threadPool, sceneState, deltaTimeUS};
            if (!emitters.empty())
            {
                bounds = GetECSEngine().GetSystemManager()->GetSystem<BoundsSystem>();
                // Local transforms are current. Resolve world values before emission so moving emitters spawn in place.
                Attorney::BoundsSystemSceneGraph::beforeBoundsUpdate(*bounds, [](void* context)
                {
                    ParticleTick& tick = *static_cast<ParticleTick*>(context);
                    if (TransformSystem* transforms = tick._emitters.front()->sceneGraph()->GetECSEngine().GetSystemManager()->GetSystem<TransformSystem>())
                    {
                        transforms->resolveWorldTransforms({tick._emitters.data(), tick._emitters.size()});
                    }
                    Parallel_For(tick._pool,
                                 ParallelForDescriptor{._iterCount = to_U32(tick._emitters.size()),
                                                       ._partitionSize = g_nodesPerPartition},
                                 [&tick](const U32 start, const U32 end)
                    {
                        for (U32 i = start; i < end; ++i)
                        {
                            SceneGraphNode* emitter = tick._emitters[i];
                            if (emitter->hasFlag(SceneGraphNode::Flags::ACTIVE))
                            {
                                emitter->sceneUpdate(tick._deltaUS, tick._state);
                            }
                        }
                    });
                }, &particleTick);
            }
            GetECSEngine().Update( msTime );
            if (bounds != nullptr)
            {
                Attorney::BoundsSystemSceneGraph::beforeBoundsUpdate(*bounds, nullptr, nullptr);
            }
        }
        {
            PROFILE_SCOPE( "ECS::PostUpdate", Profiler::Category::Scene );
            GetECSEngine().PostUpdate( msTime );
        }
        {
            PROFILE_SCOPE( "Process node scene update", Profiler::Category::Scene );
            Parallel_For
            (
                threadPool,
                ParallelForDescriptor
                {
                    ._iterCount = to_U32(_nodeList.size()),
                    ._partitionSize = g_nodesPerPartition
                },
                [&]( const U32 start, const U32 end )
                {
                    for ( U32 i = start; i < end; ++i )
                    {
                        SceneGraphNode* node = _nodeList[i];
                        if (node->getNode().type() != SceneNodeType::TYPE_PARTICLE_EMITTER ||
                            !node->hasFlag(SceneGraphNode::Flags::ACTIVE))
                        {
                            node->sceneUpdate(deltaTimeUS, sceneState);
                        }
                    }
                }
            );
        
        }
        {
            PROFILE_SCOPE( "Process event queue", Profiler::Category::Scene );
            LockGuard<RecursiveMutex> lifetimeLock( _nodeEventLifetimeLock );
            {
                // Copy instead of swap(): the inline buffers exceed EASTL_MAX_STACK_USAGE, so swap() heap-allocates a temporary.
                LockGuard<Mutex> w_lock( _nodeEventLock );
                _processingNodeEvents.assign( _nodeEventQueue.begin(), _nodeEventQueue.end() );
                _nodeEventQueue.clear();
            }
            _processingNodeEventsActive = true;
            SCOPE_EXIT
            {
                _processingNodeEventsActive = false;
            };
            _measureUpdateStats = RenderSmokeTest::PerfModeRequested();
            const bool measureStats = _measureUpdateStats;
            const auto eventQueueStart = measureStats ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
            if ( measureStats ) [[unlikely]]
            {
                _updateStats._eventNodes.fetch_add( to_U32( _processingNodeEvents.size() ), std::memory_order_relaxed );
            }
            _movedShadowCasters.beginFill( _processingNodeEvents.size() );
            Parallel_For
            ( 
                threadPool,
                ParallelForDescriptor
                {
                    ._iterCount = to_U32(_processingNodeEvents.size()),
                    ._partitionSize = g_nodesPerPartition
                }, 
                [this]( const U32 start, const U32 end )
                {
                    const SceneGraph* previousGraph = g_processingEventGraph;
                    g_processingEventGraph = this;
                    SCOPE_EXIT
                    {
                        g_processingEventGraph = previousGraph;
                    };
                    for ( U32 i = start; i < end; ++i )
                    {
                        Attorney::SceneGraphNodeSceneGraph::processEvents( _processingNodeEvents[i] );
                    }
                }
            );

            Attorney::SceneGraph::getLightPool( &parentScene() )->onVolumesMoved( _movedShadowCasters.casters() );

            _processingNodeEvents.clear();
            if ( measureStats ) [[unlikely]]
            {
                const U64 eventQueueUS = to_U64( std::chrono::duration_cast<std::chrono::microseconds>( std::chrono::steady_clock::now() - eventQueueStart ).count() );
                _statsEventQueueUS += eventQueueUS;
                _statsEventQueueMaxUS = std::max( _statsEventQueueMaxUS, eventQueueUS );
                ++_statsUpdates;
            }
        }

        {
            PROFILE_SCOPE( "Process intersections", Profiler::Category::Scene );
            LockGuard<Mutex> w_lock( _intersectionsLock );
            for ( const IntersectionRecord& ir : _intersectionsCache )
            {
                HandleIntersection( ir );
            }
            _intersectionsCache.resize( 0 );
        }
    }

    void SceneGraph::HandleIntersection( const IntersectionRecord& intersection )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        const BoundsComponent* obj1 = intersection._intersectedObject1;
        const BoundsComponent* obj2 = intersection._intersectedObject2;
        if ( obj1 != nullptr && obj2 != nullptr )
        {
            const SceneGraphNode* sgn1 = obj1->parentSGN();
            const SceneGraphNode* sgn2 = obj2->parentSGN();
            // Check for child / parent relation (fallback to parent walk if relationship cache is not yet valid)
            if ( sgn1->isRelated( sgn2 ) || IsAncestorOrDescendant( sgn1, sgn2 ) )
            {
                return;
            }

            RigidBodyComponent* comp1 = obj1->parentSGN()->get<RigidBodyComponent>();
            RigidBodyComponent* comp2 = obj2->parentSGN()->get<RigidBodyComponent>();

            if ( comp1 && comp2 )
            {
                comp1->onCollision( *comp2 );
                comp2->onCollision( *comp1 );
            }
        }
    }
    void SceneGraph::onNetworkSend( const U32 frameCount )
    {
        Attorney::SceneGraphNodeSceneGraph::onNetworkSend( _root, frameCount );
    }

    bool SceneGraph::intersect( const SGNIntersectionParams& params, vector<SGNRayResult>& intersectionsOut, PhysicsRayQueryScratch& scratch ) const
    {
        intersectionsOut.clear();
        const PhysicsQueryStatus status = parentScene().context().pfx().intersect( params._ray, params._range, intersectionsOut, scratch );
        _root->intersect( GetIntersectionRay(params._ray), params._range, status == PhysicsQueryStatus::UNAVAILABLE, intersectionsOut );
        const auto resolveNode = [this](const I64 guid)
        {
            const SceneGraphNode* node = findNodeByGUID(guid);
            if (node == nullptr)
            {
                return SceneRayNodeInfo{};
            }
            return SceneRayNodeInfo{ true, node->getNode().type() };
        };
        FinalizeSceneRayHits(params, intersectionsOut, resolveNode);

        return !intersectionsOut.empty();
    }

    void SceneGraph::postLoad()
    {
        NOP();
    }

    void SceneGraph::destroySceneGraphNode( SceneGraphNode*& node )
    {
        if ( node )
        {
            if ( g_processingEventGraph == this )
            {
                Console::errorfn( LOCALE_STR( "ERROR_SCENEGRAPH_SCENE_GRAPH_NODES_CANNOT_BE_DESTROYED" ) );
                return;
            }

            LockGuard<RecursiveMutex> lifetimeLock( _nodeEventLifetimeLock );
            if ( _processingNodeEventsActive )
            {
                Console::errorfn( LOCALE_STR( "ERROR_SCENEGRAPH_SCENE_GRAPH_NODES_CANNOT_BE_DESTROYED_2" ) );
                return;
            }

            // The components go before the node's destructor runs
            onNodeDestroy( node );

            GetEntityManager()->DestroyAndRemoveEntity( node->GetEntityID() );
            node = nullptr;
        }
    }

    size_t SceneGraph::getTotalNodeCount() const noexcept
    {
        size_t ret = 0;

        SharedLock<SharedMutex> r_lock( _nodesByTypeLock );
        for ( const auto& nodes : _nodesByType )
        {
            ret += nodes.size();
        }

        return ret;
    }

    const vector<SceneGraphNode*>& SceneGraph::getNodesByType( const SceneNodeType type ) const
    {
        SharedLock<SharedMutex> r_lock( _nodesByTypeLock );
        return _nodesByType[to_base( type )];
    }

    void SceneGraph::setNodeDrawsViews( SceneGraphNode* node, const NodeViews views )
    {
        if ( node->isDetached() ) [[unlikely]]
        {
            return;
        }
        const auto setListed = [node]( vector<SceneGraphNode*>& nodes, const bool listed )
        {
            if ( !listed )
            {
                erase( nodes, node );
            }
            else if ( std::ranges::find( nodes, node ) == nodes.end() )
            {
                nodes.push_back( node );
            }
        };

        LockGuard<SharedMutex> w_lock( _nodesByTypeLock );
        setListed( _nodesDrawingViews, views == NodeViews::CUSTOM );
        setListed( _mirrorNodes, views == NodeViews::DEFAULT );
    }

    void SceneGraph::getNodesDrawingViews( vector<SceneGraphNode*>& nodesOut ) const
    {
        SharedLock<SharedMutex> r_lock( _nodesByTypeLock );
        nodesOut = _nodesDrawingViews;
        nodesOut.insert( nodesOut.end(), _mirrorNodes.begin(), _mirrorNodes.end() );
        erase_if( nodesOut, []( const SceneGraphNode* node ) noexcept
        {
            return node->simulationRemoved() ||
                   !node->get<RenderingComponent>()->renderOptionEnabled( RenderingComponent::RenderOptions::IS_VISIBLE );
        } );
    }

    ECS::EntityManager* SceneGraph::GetEntityManager()
    {
        return GetECSEngine().GetEntityManager();
    }

    ECS::EntityManager* SceneGraph::GetEntityManager() const
    {
        return GetECSEngine().GetEntityManager();
    }

    ECS::ComponentManager* SceneGraph::GetComponentManager()
    {
        return GetECSEngine().GetComponentManager();
    }

    ECS::ComponentManager* SceneGraph::GetComponentManager() const
    {
        return GetECSEngine().GetComponentManager();
    }

    SceneGraphNode* SceneGraph::findNode( const Str<128>& name, const bool sceneNodeName ) const
    {
        return findNode( _ID( name.c_str() ), sceneNodeName );
    }

    SceneGraphNode* SceneGraph::findNode( const U64 nameHash, const bool sceneNodeName ) const
    {
        const U64 cmpHash = sceneNodeName ? _ID( _root->getNode().resourceName().c_str() ) : _ID( _root->name().c_str() );

        if ( cmpHash == nameHash )
        {
            return _root;
        }

        return _root->findChild( nameHash, sceneNodeName, true );
    }

    SceneGraphNode* SceneGraph::findNodeByGUID( const I64 guid ) const
    {
        SceneGraphNode* node = findAuthoredNode( guid );
        return node != nullptr && !node->simulationRemoved() ? node : nullptr;
    }

    SceneGraphNode* SceneGraph::findAuthoredNode( const I64 guid ) const
    {
        if ( _root != nullptr && _root->getGUID() == guid )
        {
            return _root;
        }

        SharedLock<SharedMutex> r_lock( _nodesByTypeLock );
        const auto it = _nodesByGUID.find( guid );
        return it != _nodesByGUID.end() ? it->second : nullptr;
    }

    vector<const SceneGraphNode*> SceneGraph::authoredNodes() const
    {
        vector<const SceneGraphNode*> ret;
        SharedLock<SharedMutex> r_lock( _nodesByTypeLock );
        ret.reserve( _nodesByGUID.size() );
        for ( const auto& [guid, node] : _nodesByGUID )
        {
            ret.push_back( node );
        }
        return ret;
    }

    SceneGraphNode* SceneGraph::findNode( const I64 guid ) const
    {
        if ( _root->getGUID() == guid )
        {
            return _root;
        }

        return _root->findChild( guid, false, true );
    }

    namespace
    {
        /// Calls visit( node, id ) for every node, parents first, with the ID that identifies it in the scene state.
        /// nodeCount only sizes the storage
        template<typename Visitor>
        void ForEachNodeID( SceneGraphNode* root, const size_t nodeCount, Visitor&& visit )
        {
            struct Entry
            {
                SceneGraphNode* _node = nullptr;
                U64             _id   = 0u;
            };

            vector<Entry> entries;
            entries.reserve( std::max( nodeCount, size_t{ 1u } ) );
            entries.push_back( Entry{ root, root->nameHash() } );
            vector<SceneStateCache::ChildKey> childKeys;
            vector<U64> childIDs;

            for ( size_t i = 0u; i < entries.size(); ++i )
            {
                const Entry entry = entries[i];
                visit( entry._node, entry._id );

                const size_t firstChild = entries.size();
                {
                    const SceneGraphNode::ChildContainer& children = entry._node->getChildren();
                    SharedLock<SharedMutex> r_lock( children._lock );
                    const U32 childCount = children._count;
                    for ( U32 j = 0u; j < childCount; ++j )
                    {
                        entries.push_back( Entry{ children._data[j], 0u } );
                    }
                }

                const size_t childCount = entries.size() - firstChild;
                if ( childCount == 0u )
                {
                    continue;
                }

                childKeys.resize( childCount );
                childIDs.resize( childCount );
                for ( size_t j = 0u; j < childCount; ++j )
                {
                    const SceneGraphNode* child = entries[firstChild + j]._node;
                    childKeys[j] =
                    {
                        ._nameHash  = child->nameHash(),
                        ._type      = child->getNode().type(),
                        ._generated = child->generated()
                    };
                }

                SceneStateCache::ComputeChildIDs( entry._id, childKeys, childIDs );
                for ( size_t j = 0u; j < childCount; ++j )
                {
                    entries[firstChild + j]._id = childIDs[j];
                }
            }
        }
    }

    void SceneGraph::finishSceneFileWrite()
    {
        if ( _writtenNodes != nullptr )
        {
            GetECSManager().onSceneFileWriteEnd( *_writtenNodes );
            _writtenNodes.reset();
        }
    }

    bool SceneGraph::saveCache( ByteBuffer& outputBuffer )
    {
        finishSceneFileWrite();

        outputBuffer << BYTE_BUFFER_VERSION;
        const size_t countPosition = outputBuffer.wpos();
        U32 nodeCount = 0u;
        outputBuffer << nodeCount;

        ForEachNodeID( _root, getTotalNodeCount(), [&outputBuffer, &nodeCount]( const SceneGraphNode* node, const U64 nodeID )
        {
            outputBuffer << nodeID;
            const size_t block = outputBuffer.beginBlock();
            if ( !Attorney::SceneGraphNodeSceneGraph::saveCache( node, outputBuffer ) )
            {
                NOP();
            }
            outputBuffer.endBlock( block );
            ++nodeCount;
        } );

        outputBuffer.put( countPosition, nodeCount );
        return true;
    }

    bool SceneGraph::loadCache( ByteBuffer& inputBuffer )
    {
        auto version = decltype( BYTE_BUFFER_VERSION ){ 0 };
        U32 nodeCount = 0u;
        if ( inputBuffer.bufferSize() < sizeof( version ) + sizeof( nodeCount ) )
        {
            return false;
        }

        inputBuffer >> version;
        if ( version != BYTE_BUFFER_VERSION )
        {
            return false;
        }
        inputBuffer >> nodeCount;

        const size_t graphNodeCount = getTotalNodeCount();
        hashMap<U64, SceneGraphNode*> nodes;
        nodes.reserve( graphNodeCount );
        ForEachNodeID( _root, graphNodeCount, [&nodes]( SceneGraphNode* node, const U64 nodeID )
        {
            nodes[nodeID] = node;
        } );

        // Nodes change from here on. The caller checked the checksum of the whole file first, so a record below can only be
        // incomplete if saveCache wrote it that way
        U32 missingCount = 0u;
        U32 changedCount = 0u;
        std::unordered_set<const SceneGraphNode*> changedNodes;
        // What a node generates belongs to it: another model can have a part with the same path as one of the old model.
        // Submeshes always come from a model, and their resource names can repeat between models as well.
        // Parents come first in the file, so the parent was already checked
        const auto isPartOfChangedNode = [&changedNodes]( const SceneGraphNode* node )
        {
            const bool isPart = node->generated() || node->getNode().type() == SceneNodeType::TYPE_SUBMESH;
            return isPart && changedNodes.contains( node->parent() );
        };

        for ( U32 i = 0u; i < nodeCount; ++i )
        {
            U64 nodeID = 0u;
            if ( inputBuffer.bufferSize() < sizeof( nodeID ) )
            {
                return false;
            }
            inputBuffer >> nodeID;

            size_t blockEnd = 0u;
            if ( !inputBuffer.readBlock( blockEnd ) )
            {
                return false;
            }

            const auto it = nodes.find( nodeID );
            if ( it == nodes.end() )
            {
                ++missingCount;
            }
            else if ( isPartOfChangedNode( it->second ) || !Attorney::SceneGraphNodeSceneGraph::loadCache( it->second, inputBuffer ) )
            {
                changedNodes.insert( it->second );
                ++changedCount;
            }
            DIVIDE_UNUSED( inputBuffer.rpos( blockEnd ) );
        }

        if ( missingCount > 0u || changedCount > 0u )
        {
            // Not always an edited scene: trees, submeshes and spawned nodes can join the graph after its state is restored
            Console::printfn( LOCALE_STR( "LOG_SCENEGRAPH_RESTORED_SAVED_STATE_SCENE_SKIPPED_NODES" ),
                              parentScene().resourceName().c_str(), missingCount + changedCount, nodeCount, missingCount, changedCount );
        }

        return true;
    }

    bool SceneGraph::dropSavedTransformEdits( ByteBuffer& bufferInOut ) const
    {
        auto version = decltype( BYTE_BUFFER_VERSION ){ 0 };
        U32 nodeCount = 0u;
        bufferInOut >> version >> nodeCount;
        if ( version != BYTE_BUFFER_VERSION )
        {
            return false;
        }

        bool dropped = false;
        for ( U32 i = 0u; i < nodeCount; ++i )
        {
            bufferInOut.readSkip<U64>();
            size_t blockEnd = 0u;
            if ( !bufferInOut.readBlock( blockEnd ) )
            {
                break;
            }
            dropped = Attorney::SceneGraphNodeSceneGraph::DropSavedTransformEdit( *_ecsManager, bufferInOut ) || dropped;
            DIVIDE_UNUSED( bufferInOut.rpos( blockEnd ) );
        }
        return dropped;
    }

    namespace
    {
        /// 2: nodes a model generates carry generated="true", restore that node on load and are never created
        constexpr size_t g_sceneGraphVersion = 2;

        void dumpSGNtoAssets( const SceneGraphNode* node, const XML::Node& entry )
        {
            entry.setAttribute( "name", node->name().c_str() );
            entry.setAttribute( "type", Names::sceneNodeType[to_base( node->getNode().type() )] );
            if ( node->generated() )
            {
                entry.setAttribute( "generated", true );
            }

            const SceneGraphNode::ChildContainer& children = node->getChildren();
            SharedLock<SharedMutex> r_lock( children._lock );
            for ( size_t i = 0u; i < children._data.size(); ++i )
            {
                SceneGraphNode* child = children.authoredAt( i );
                if ( !child->simulationSpawned() && child->serialize() )
                {
                    dumpSGNtoAssets( child, entry.appendChild( "node" ) );
                }
            }
        }

        /// The files are in the order in which SceneGraphNode::saveToXML adds them: a node, then its children
        void AttachFiles( vector<XML::FileSnapshot>& files, size_t& nextFile, XML::SceneNode& entryInOut )
        {
            entryInOut.snapshot = std::make_shared<const XML::FileSnapshot>( MOV( files[nextFile++] ) );
            for ( XML::SceneNode& child : entryInOut.children )
            {
                AttachFiles( files, nextFile, child );
            }
        }
    };

    XML::SceneNode SceneGraph::CaptureNode( const SceneGraphNode& node )
    {
        DIVIDE_ASSERT( node.savedWithScene(), "SceneGraph::CaptureNode: the scene doesn't save this node" );

        XML::Document hierarchy;
        const XML::Node hierarchyNode = hierarchy.root().appendChild( "node" );
        dumpSGNtoAssets( &node, hierarchyNode );
        XML::SceneNode ret;
        XML::ReadSceneNode( hierarchyNode, ret );

        XML::SaveSnapshot snapshot;
        node.saveToXML( {}, snapshot );
        size_t fileCount = 0u;
        AttachFiles( snapshot._files, fileCount, ret );
        DIVIDE_ASSERT( fileCount == snapshot._files.size() );
        return ret;
    }

    void SceneGraph::saveToXML( const ResourcePath& sceneLocation, const ResourcePath& assetsFile, XML::SaveSnapshot& snapshotOut )
    {
        finishSceneFileWrite();

        {
            XML::FileSnapshot& file = snapshotOut._files.emplace_back();
            file._folder = sceneLocation;
            file._fileName = assetsFile.string();
            file._backupSource = file._fileName;
            file._backup = XML::FileSnapshot::Backup::IF_PRESENT;
            file._progressMessage = "Saving scene graph data ...";
            const XML::Node root = file._document.root();
            root.appendChild( "version" ).setValue( g_sceneGraphVersion );
            dumpSGNtoAssets( _root, root.appendChild( "entities" ).appendChild( "node" ) );
        }

        Attorney::SceneGraphNodeSceneGraph::saveChildSnapshots( _root, sceneLocation, snapshotOut );
        const bool isOwnLocation = sceneLocation == Scene::GetSceneFullPath( parentScene() );
        _writtenNodes = isOwnLocation ? snapshotOut._writtenNodes : std::make_shared<const vector<XML::WrittenNode>>();
    }

    void SceneGraph::loadFromXML( const ResourcePath& assetsFile )
    {
        const ResourcePath sceneLocation = Scene::GetSceneFullPath( parentScene() );

        const ResourcePath file = sceneLocation / assetsFile;

        if ( !fileExists( file ) )
        {
            return;
        }

        Console::printfn( LOCALE_STR( "XML_LOAD_GEOMETRY" ), file );

        XML::Document document;
        if ( !XML::readXML( file, document ) )
        {
            return;
        }

        const XML::Node root = document.root();
        if ( root.child( "version" ).value( g_sceneGraphVersion ) != g_sceneGraphVersion )
        {
            // ToDo: Scene graph version mismatch. Handle condition - Ionut
            NOP();
        }

        const XML::Node entityRoot = root.child( "entities" ).child( "node" );
        if ( !entityRoot.valid() )
        {
            Console::errorfn( LOCALE_STR( "ERROR_XML_INVALID_FILE" ), file, "no <entities><node> scene graph root" );
            return;
        }

        XML::SceneNode rootNode = {};
        XML::ReadSceneNode( entityRoot, rootNode );
        if ( rootNode.typeHash != _ID( "TRANSFORM" ) )
        {
            Console::errorfn( LOCALE_STR( "ERROR_XML_INVALID_FILE" ), file, "the scene graph root node is not a TRANSFORM" );
            return;
        }
        Attorney::SceneGraph::addSceneGraphToLoad( &parentScene(), MOV( rootNode ) );
    }

    namespace
    {
        /// The snapshot of a single node can replace the file of a node outside it: names are not unique
        void AddNodesOfWrittenFiles( const std::span<SceneGraphNode* const> nodes, XML::SaveSnapshot& snapshotInOut )
        {
            vector<XML::WrittenNode>& writtenNodes = *snapshotInOut._writtenNodes;
            hashMap<I64, U64> transformFileIDs;
            for ( const XML::WrittenNode& node : writtenNodes )
            {
                transformFileIDs[node._guid] = node._transformFileID;
            }

            hashMap<U64, U64> transformFileIDsByName;
            for ( const XML::FileSnapshot& file : snapshotInOut._files )
            {
                if ( const auto it = transformFileIDs.find( file._nodeGUID ); it != transformFileIDs.end() )
                {
                    transformFileIDsByName[filePathKey( file._fileName )] = it->second;
                }
            }

            for ( const SceneGraphNode* node : nodes )
            {
                if ( transformFileIDs.contains( node->getGUID() ) )
                {
                    continue;
                }
                const auto it = transformFileIDsByName.find( filePathKey( node->saveFileName() + ".xml" ) );
                if ( it != transformFileIDsByName.end() )
                {
                    writtenNodes.push_back( { ._guid = node->getGUID(), ._transformFileID = it->second } );
                }
            }
            std::ranges::sort( writtenNodes, {}, &XML::WrittenNode::_guid );
        }
    }

    bool SceneGraph::saveNodeToXML( const SceneGraphNode* node )
    {
        finishSceneFileWrite();

        XML::SaveSnapshot snapshot{};
        node->saveToXML( Scene::GetSceneFullPath( parentScene() ), snapshot );
        const bool ret = XML::writeSnapshot( snapshot, {} ) != XML::WriteResult::FAILED;
        vector<SceneGraphNode*> nodes;
        Attorney::SceneGraphNodeSceneGraph::getAllNodes( _root, nodes );
        AddNodesOfWrittenFiles( nodes, snapshot );
        GetECSManager().onSceneFileWriteEnd( *snapshot._writtenNodes );
        return ret;
    }

    NodeLoadResult SceneGraph::loadNodeFromXML( [[maybe_unused]] const ResourcePath& assetsFile,
                                                SceneGraphNode*                      node,
                                                bool&                                transformLoadedOut )
    {
        // A later end of that write would replace what the node reads from its file here
        finishSceneFileWrite();

        return node->loadFromXML( Scene::GetSceneFullPath( parentScene() ), transformLoadedOut );
    }

};
