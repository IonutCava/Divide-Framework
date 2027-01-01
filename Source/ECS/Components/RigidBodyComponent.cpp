

#include "Core/Headers/PlatformContext.h"

#include "Physics/Headers/PXDevice.h"
#include "Headers/RigidBodyComponent.h"
#include "Utility/Headers/XMLNode.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Utility/Headers/Localization.h"

namespace Divide {

    namespace
    {
        [[nodiscard]] const char* PhysicsGroupName( const PhysicsGroup group )
        {
            static_assert( to_base( PhysicsGroup::GROUP_COUNT ) == 7u, "Every PhysicsGroup needs an editor name" );
            switch ( group )
            {
                case PhysicsGroup::GROUP_STATIC:       return LOCALE_TEXT( "EDITOR_PHYSICS_GROUP_STATIC" );
                case PhysicsGroup::GROUP_DYNAMIC:      return LOCALE_TEXT( "EDITOR_PHYSICS_GROUP_DYNAMIC" );
                case PhysicsGroup::GROUP_KINEMATIC:    return LOCALE_TEXT( "EDITOR_PHYSICS_GROUP_KINEMATIC" );
                case PhysicsGroup::GROUP_RAGDOL:       return LOCALE_TEXT( "EDITOR_PHYSICS_GROUP_RAGDOLL" );
                case PhysicsGroup::GROUP_VEHICLE:      return LOCALE_TEXT( "EDITOR_PHYSICS_GROUP_VEHICLE" );
                case PhysicsGroup::GROUP_IGNORE:       return LOCALE_TEXT( "EDITOR_PHYSICS_GROUP_IGNORE" );
                case PhysicsGroup::GROUP_NON_BLOCKING: return LOCALE_TEXT( "EDITOR_PHYSICS_GROUP_NON_BLOCKING" );
                default:                               return LOCALE_TEXT( "EDITOR_PHYSICS_GROUP_INVALID" );
            }
        }

        constexpr const char* g_collisionGroupFieldName = "Collision Group";

        const char* g_staticSubmeshColliderNames[] =
        {
            "None",
            "Triangle Mesh",
            "Convex Hull"
        };
        static_assert(std::size(g_staticSubmeshColliderNames) == to_base(StaticSubmeshCollider::COUNT), "Every static submesh collider needs an editor name");
    }

    DVD_INSTANTIATE_SGN_COMPONENT_NODE_OPS(RigidBodyComponent);

    RigidBodyComponent::RigidBodyComponent(SceneGraphNode* parentSGN, PlatformContext& context)
        : Parent(parentSGN, context),
          _physicsCollisionGroup(PhysicsGroup::GROUP_STATIC)
    {
        EditorComponentField collisionGroupField = {};
        collisionGroupField._name = g_collisionGroupFieldName;
        collisionGroupField._type = EditorComponentFieldType::DROPDOWN_TYPE;
        collisionGroupField._basicType = PushConstantType::UINT;
        collisionGroupField._range = { 0u, to_U32(PhysicsGroup::GROUP_COUNT) };
        collisionGroupField._readOnly = isAlwaysStatic();
        collisionGroupField._dataGetter = [this](void* dataOut, [[maybe_unused]] void* user_data)
        {
            *static_cast<U32*>(dataOut) = to_U32(_physicsCollisionGroup);
        };
        collisionGroupField._dataSetter = [this](const void* data, [[maybe_unused]] void* user_data)
        {
            physicsCollisionGroup(static_cast<PhysicsGroup>(*static_cast<const U32*>(data)));
        };
        collisionGroupField._displayNameGetter = []( const U32 index, [[maybe_unused]] void* user_data )
        {
            return PhysicsGroupName( static_cast<PhysicsGroup>( index ) );
        };

        editorComponent().registerField(MOV(collisionGroupField));

        if (parentSGN != nullptr && parentSGN->handle()._type == SceneNodeType::TYPE_SUBMESH)
        {
            EditorComponentField meshColliderField = {};
            meshColliderField._name = "Submesh Collider";
            meshColliderField._type = EditorComponentFieldType::DROPDOWN_TYPE;
            meshColliderField._basicType = PushConstantType::UINT;
            meshColliderField._range = { 0u, to_U32(StaticSubmeshCollider::COUNT) };
            meshColliderField._dataGetter = [this](void* dataOut, [[maybe_unused]] void* user_data)
            {
                *static_cast<U32*>(dataOut) = to_U32(_staticSubmeshCollider);
            };
            meshColliderField._dataSetter = [this](const void* data, [[maybe_unused]] void* user_data)
            {
                const U32 value = *static_cast<const U32*>(data);
                if (value < to_U32(StaticSubmeshCollider::COUNT))
                {
                    staticSubmeshCollider(static_cast<StaticSubmeshCollider>(value));
                }
            };
            meshColliderField._displayNameGetter = [](const U32 index, [[maybe_unused]] void* user_data) noexcept
            {
                return index < to_U32(StaticSubmeshCollider::COUNT) ? g_staticSubmeshColliderNames[index] : "Invalid";
            };
            editorComponent().registerField(MOV(meshColliderField));
        }

        EditorComponentField showColliderField = {};
        showColliderField._name = "Show Collider";
        showColliderField._type = EditorComponentFieldType::SWITCH_TYPE;
        showColliderField._basicType = PushConstantType::BOOL;
        showColliderField._dataGetter = [this]( void* dataOut, [[maybe_unused]] void* user_data ) { *static_cast<bool*>( dataOut ) = _showCollider; };
        showColliderField._dataSetter = [this]( const void* data, [[maybe_unused]] void* user_data ) { showCollider( *static_cast<const bool*>( data ) ); };
        editorComponent().registerField( MOV( showColliderField ) );
    }

    RigidBodyComponent::~RigidBodyComponent()
    {
        if (_parentSGN != nullptr && _parentSGN->sceneGraph() != nullptr)
        {
            Divide::Attorney::SceneGraphRigidBodyComponent::onNodeCollisionRemoved(_parentSGN->sceneGraph(), _parentSGN->getGUID());
        }
    }

    void RigidBodyComponent::loadFromXML(const XML::Node& pt)
    {
        Parent::loadFromXML(pt);
        if (parentSGN()->handle()._type != SceneNodeType::TYPE_SUBMESH)
        {
            return;
        }

        const XML::Node component = pt.child(editorComponent().name().c_str());
        if (component.child(Util::MakeXMLSafe("Submesh Collider")).valid())
        {
            return;
        }

        if (component.child(Util::MakeXMLSafe("Static Mesh Collider")).value(false))
        {
            staticSubmeshCollider(StaticSubmeshCollider::TRIANGLE_MESH);
        }
    }

    U64 RigidBodyComponent::simulationMoveGeneration() const noexcept
    {
        return _rigidBody != nullptr ? _rigidBody->simulationMoveGeneration() : 0u;
    }

    bool RigidBodyComponent::isAlwaysStatic() const
    {
        return !_manualColliders.empty() || ( _parentSGN != nullptr && _parentSGN->handle()._type == SceneNodeType::TYPE_TERRAIN );
    }

    void RigidBodyComponent::manualColliders( vector<ManualCollider> colliders )
    {
        _rebuildBody      = true;
        _geometryRejected = false;
        _manualColliders  = MOV( colliders );
        if ( !_manualColliders.empty() )
        {
            _physicsCollisionGroup = PhysicsGroup::GROUP_STATIC;
        }

        auto& fields = editorComponent().fields();
        const auto groupField = std::ranges::find_if( fields, []( const EditorComponentField& field )
        {
            return field._name == g_collisionGroupFieldName;
        } );
        DIVIDE_ASSERT( groupField != fields.end() );
        groupField->_readOnly = isAlwaysStatic();
    }

    void RigidBodyComponent::physicsCollisionGroup(const PhysicsGroup group)
    {
        if ( group != PhysicsGroup::GROUP_STATIC && !_manualColliders.empty() )
        {
            return;
        }
        // Terrain collides through a Jolt HeightFieldShape, which only static bodies may use.
        if (group != PhysicsGroup::GROUP_STATIC && parentSGN()->handle()._type == SceneNodeType::TYPE_TERRAIN)
        {
            if (!std::exchange(_nonStaticTerrainGroupLogged, true))
            {
                Console::warnfn(LOCALE_STR( "WARN_ECS_RIGIDBODYCOMPONENT_TERRAIN_NODE_IGNORED_NON_STATIC" ),
                                parentSGN()->name().c_str(),
                                PhysicsGroupName( group ) );
            }
            return;
        }

        // Applied to the body by RigidBodySystem::OnFrameStart, before the next physics step. Until then isPickedByBounds() and
        // filterCollision() already follow the new group while the body still has the old one.
        _physicsCollisionGroup = group;
    }

    void RigidBodyComponent::onCollisionCbk( const DELEGATE<void, const RigidBodyComponent&>& cbk )
    {
        _collisionCbk = cbk;
        if ( _parentSGN != nullptr && _parentSGN->sceneGraph() != nullptr )
        {
            Divide::Attorney::SceneGraphRigidBodyComponent::onNodeCollisionListenerChanged( _parentSGN->sceneGraph(), _parentSGN->getGUID(), hasCollisionCbk() );
        }
    }

    bool RigidBodyComponent::isPickedByBounds( const bool includeActiveColliders ) const noexcept
    {
        return _physicsCollisionGroup != PhysicsGroup::GROUP_NON_BLOCKING && ( includeActiveColliders || !hasActiveCollider() );
    }

    bool RigidBodyComponent::filterCollision( const RigidBodyComponent& collider )
    {
        return _physicsCollisionGroup != PhysicsGroup::GROUP_NON_BLOCKING && collider._physicsCollisionGroup != PhysicsGroup::GROUP_NON_BLOCKING;
    }

    void RigidBodyComponent::onCollision(const RigidBodyComponent& collider) {
        //handle collision
        if (_collisionCbk) {
            if (filterCollision(collider)) {
                DIVIDE_ASSERT(parentSGN()->getGUID() != collider.parentSGN()->getGUID());
                _collisionCbk(collider);
            }
        }
    }

} //namespace Divide
