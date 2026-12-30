// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_UNIT_TESTS_TRANSFORM_TEST_HELPERS_H_
#define DVD_UNIT_TESTS_TRANSFORM_TEST_HELPERS_H_

#include "ECS/Components/Headers/TransformComponent.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Graphs/Headers/SceneNode.h"

#include <ECS/Engine.h>
#include <ECS/EntityManager.h>

namespace Divide::Attorney
{
    class TransformComponentTestAccess
    {
    public:
        /// Values written by setters and loads; TransformSystem resolves them only once a frame runs
        [[nodiscard]] static TransformValues PendingLocalValues( const TransformComponent& transform )
        {
            return transform.pendingLocalValues();
        }

        /// Changes the values like an edit in the property window
        static void Edit( TransformComponent& transformInOut, const TransformValues& values )
        {
            transformInOut.setTransform( values );
            transformInOut._edit.onEdited( values, to_U32( TransformType::ALL ) );
        }

        static void EndFileWrite( TransformComponent& transformInOut, const bool written )
        {
            transformInOut._edit.onFileWriteEnd( written ? transformInOut._edit.pendingFileID() : 0u );
        }

        /// Stands in for TransformSystem on a node without a parent
        static void ResolvePendingValues( TransformComponent& transformInOut )
        {
            const TransformValues values = transformInOut.pendingLocalValues();

            transformInOut._local._values = values;
            transformInOut._local._matrix = mat4<F32>{ values._translation, values._scale, values._orientation.getConjugate() };
            transformInOut._world._values = values;
            transformInOut._world._matrix = transformInOut._local._matrix;
        }
    };
}

namespace Divide::UnitTests
{
    /// A scene graph node with only a transform, outside any scene graph
    class TransformOnlyNode
    {
    public:
        explicit TransformOnlyNode( PlatformContext& context )
            : _sceneNode( ResourceDescriptorBase{ "TransformTestSceneNode" }, SceneNodeType::TYPE_TRANSFORM, 0u )
        {
            SceneGraphNodeDescriptor descriptor{};
            descriptor._name = "TransformTestNode";
            descriptor._componentMask = to_base( ComponentType::TRANSFORM );
            // The test files have no <static>, which loads as dynamic; a usage change would reach the null scene graph
            descriptor._usageContext = NodeUsageContext::NODE_DYNAMIC;
            descriptor._nodeHandle._handle = Handle<SceneNode>{ ._generation = 0u, ._index = 0u };
            descriptor._nodeHandle._nodePtr = &_sceneNode;
            descriptor._nodeHandle._type = SceneNodeType::TYPE_TRANSFORM;
            descriptor._nodeHandle._deleter = [] {};
            _entity = _engine.GetEntityManager()->CreateEntity<SceneGraphNode>( context, nullptr, descriptor );
            _node = static_cast<SceneGraphNode*>( _engine.GetEntityManager()->GetEntity( _entity ) );
        }

        ~TransformOnlyNode()
        {
            _engine.GetEntityManager()->DestroyAndRemoveEntity( _entity );
        }

        TransformOnlyNode( const TransformOnlyNode& ) = delete;
        TransformOnlyNode& operator=( const TransformOnlyNode& ) = delete;

        [[nodiscard]] SceneGraphNode& node() const noexcept
        {
            return *_node;
        }

        [[nodiscard]] TransformComponent& transform() const
        {
            return *_node->get<TransformComponent>();
        }

        [[nodiscard]] float3 pendingScale() const
        {
            return Attorney::TransformComponentTestAccess::PendingLocalValues( transform() )._scale;
        }

    private:
        SceneNode _sceneNode;
        ECS::ECSEngine _engine;
        ECS::EntityId _entity{ ECS::INVALID_ENTITY_ID };
        SceneGraphNode* _node{ nullptr };
    };
}

#endif //DVD_UNIT_TESTS_TRANSFORM_TEST_HELPERS_H_
