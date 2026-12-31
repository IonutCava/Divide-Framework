// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_TEST_BOX_TEST_NODE_H_
#define DVD_TEST_BOX_TEST_NODE_H_

#include "Core/Math/BoundingVolumes/Headers/BoundingBox.h"
#include "ECS/Components/Headers/RigidBodyComponent.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Graphs/Headers/SceneNode.h"
#include "Physics/Headers/CollisionGeometry.h"

#include <ECS/Engine.h>
#include <ECS/EntityManager.h>

namespace Divide
{
    /// A node with a rigid body component, outside any scene graph. Its shape is a unit box by default.
    class BoxTestNode
    {
    public:
        explicit BoxTestNode( PlatformContext& context, const CollisionGeometry& geometry = UnitBox() )
            : _sceneNode( geometry )
        {
            SceneGraphNodeDescriptor descriptor{};
            descriptor._name                = "BoxTestNode";
            descriptor._componentMask       = to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::RIGID_BODY );
            descriptor._usageContext        = NodeUsageContext::NODE_DYNAMIC;
            descriptor._nodeHandle._handle  = Handle<SceneNode>{ ._generation = 0u, ._index = 0u };
            descriptor._nodeHandle._nodePtr = &_sceneNode;
            descriptor._nodeHandle._type    = SceneNodeType::TYPE_TRANSFORM;
            descriptor._nodeHandle._deleter = [] {};
            _entity = _engine.GetEntityManager()->CreateEntity<SceneGraphNode>( context, nullptr, descriptor );
            _node   = static_cast<SceneGraphNode*>( _engine.GetEntityManager()->GetEntity( _entity ) );
        }

        ~BoxTestNode()
        {
            _engine.GetEntityManager()->DestroyAndRemoveEntity( _entity );
        }

        BoxTestNode( const BoxTestNode& ) = delete;
        BoxTestNode& operator=( const BoxTestNode& ) = delete;

        [[nodiscard]] SceneGraphNode& node() const noexcept { return *_node; }
        [[nodiscard]] RigidBodyComponent& body() const { return *_node->get<RigidBodyComponent>(); }

    private:
        [[nodiscard]] static CollisionGeometry UnitBox()
        {
            return { ._bounds = BoundingBox{ float3{ -0.5f }, float3{ 0.5f } }, ._shape = CollisionShape::BOX };
        }

        class BoxSceneNode final : public SceneNode
        {
        public:
            explicit BoxSceneNode( const CollisionGeometry& geometry )
                : SceneNode( ResourceDescriptorBase{ "BoxTestSceneNode" }, SceneNodeType::TYPE_TRANSFORM, 0u )
                , _geometry( geometry )
            {
                setBounds( geometry._bounds );
            }

            [[nodiscard]] CollisionGeometry collisionGeometry() const override
            {
                return _geometry;
            }

        private:
            CollisionGeometry _geometry;
        };

        BoxSceneNode _sceneNode;
        ECS::ECSEngine _engine;
        ECS::EntityId _entity{ ECS::INVALID_ENTITY_ID };
        SceneGraphNode* _node = nullptr;
    };
} // namespace Divide

#endif //DVD_TEST_BOX_TEST_NODE_H_
