// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"

#include "Core/Headers/Application.h"
#include "Core/Headers/PlatformContext.h"
#include "ECS/Components/Headers/TransformComponent.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Graphs/Headers/SceneNode.h"
#include "UnitTests/Test-Engine/XMLTestHelpers.h"

#include <ECS/Engine.h>
#include <ECS/EntityManager.h>

namespace Divide
{
    namespace Attorney
    {
        class TransformComponentTestAccess
        {
        public:
            /// Values written by setters and loads; TransformSystem resolves them only once a frame runs
            [[nodiscard]] static TransformValues PendingLocalValues( const TransformComponent& transform )
            {
                return transform.pendingLocalValues();
            }
        };
    }

    namespace
    {
        using ScalingMode = TransformComponent::ScalingMode;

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

        /// The <TRANSFORM> block EditorComponent::saveToXML writes into a node's XML file
        void PutSavedTransform( const XML::Node& root, const float3& position, const float3& scale )
        {
            UnitTests::PutXML( root, "TRANSFORM.Transform.position@x", position.x );
            UnitTests::PutXML( root, "TRANSFORM.Transform.position@y", position.y );
            UnitTests::PutXML( root, "TRANSFORM.Transform.position@z", position.z );
            UnitTests::PutXML( root, "TRANSFORM.Transform.orientation@x", 0.f );
            UnitTests::PutXML( root, "TRANSFORM.Transform.orientation@y", 0.f );
            UnitTests::PutXML( root, "TRANSFORM.Transform.orientation@z", 0.f );
            UnitTests::PutXML( root, "TRANSFORM.Transform.scale@x", scale.x );
            UnitTests::PutXML( root, "TRANSFORM.Transform.scale@y", scale.y );
            UnitTests::PutXML( root, "TRANSFORM.Transform.scale@z", scale.z );
        }

        void CheckExactly( const float3& actual, const float3& expected )
        {
            CHECK( actual.x == expected.x );
            CHECK( actual.y == expected.y );
            CHECK( actual.z == expected.z );
        }
    }

    TEST_CASE( "Stop restores removed siblings in order and preserves additions", "[simulation_reset][scene_graph]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application                                      app;
        PlatformContext                                  context{ app };
        const TransformOnlyNode                          first{ context };
        const TransformOnlyNode                          second{ context };
        const TransformOnlyNode                          added{ context };
        SceneGraphNode::ChildContainer                   children{};
        children.append( &first.node() );
        children.append( &second.node() );
        children.suspend( &second.node() );
        children.suspend( &first.node() );
        REQUIRE( children._count == 0u );
        children.append( &added.node() );
        REQUIRE( children.getChild( 0u ) == &added.node() );
        children.restore();
        REQUIRE( children._count == 3u );
        CHECK( children.getChild( 0u ) == &first.node() );
        CHECK( children.getChild( 1u ) == &second.node() );
        CHECK( children.getChild( 2u ) == &added.node() );

        children.suspend( &first.node() );
        REQUIRE( children.getChild( 0u ) == &second.node() );
        children.restore();
        REQUIRE( children._count == 3u );
        CHECK( children.getChild( 0u ) == &first.node() );
    }

    TEST_CASE( "Saving retained siblings matches Stop after an earlier sibling leaves", "[simulation_reset][scene_graph]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application app;
        PlatformContext context{ app };
        const TransformOnlyNode first{ context };
        const TransformOnlyNode second{ context };
        const TransformOnlyNode third{ context };
        const TransformOnlyNode fourth{ context };
        SceneGraphNode::ChildContainer children{};
        children.append( &first.node() );
        children.append( &second.node() );
        children.append( &third.node() );
        children.append( &fourth.node() );
        children.suspend( &third.node() );
        children.suspend( &second.node() );
        CHECK( children.authoredAt( 1u ) == &second.node() );
        CHECK( children.authoredAt( 2u ) == &third.node() );
        children._data.erase( children._data.begin() );
        --children._count;
        children.erased( 0u );
        REQUIRE( children.getChild( 0u ) == &fourth.node() );
        const std::array saved{ children.authoredAt( 0u ), children.authoredAt( 1u ), children.authoredAt( 2u ) };
        CHECK( saved == std::array{ &second.node(), &third.node(), &fourth.node() } );
        children.restore();
        REQUIRE( children._count == saved.size() );
        for ( U32 i = 0u; i < children._count; ++i )
        {
            CHECK( children.getChild( i ) == saved[i] );
        }
    }

    TEST_CASE( "Saved node XML loads back its non-uniform and mirrored scales", "[transform][serialization]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application app;
        PlatformContext context{ app };

        struct SavedScale
        {
            float3 _scale;
            ScalingMode _modeAfterLoad;
        };
        const SavedScale savedScales[]
        {
            { { 14.f, 6.f, 0.6f }, ScalingMode::NON_UNIFORM },
            { { -1.f, 1.f, 1.f }, ScalingMode::NON_UNIFORM },
            // One ULP apart: within EPSILON_F32, but still distinct data
            { { 1.f, std::nextafter( 1.f, 2.f ), 1.f }, ScalingMode::NON_UNIFORM },
            { { 2.f, 2.f, 2.f }, ScalingMode::UNIFORM },
            { { -1.f, -1.f, -1.f }, ScalingMode::UNIFORM },
        };

        for ( const SavedScale& saved : savedScales )
        {
            CAPTURE( saved._scale.x, saved._scale.y, saved._scale.z );
            const float3 position{ 12.f, -4.5f, 0.25f };
            XML::Document file;
            PutSavedTransform( file.root(), position, saved._scale );

            const TransformOnlyNode loaded{ context };
            REQUIRE( loaded.transform().scalingMode() == ScalingMode::UNIFORM );
            loaded.node().loadFromXML( file.root() );

            CheckExactly( loaded.pendingScale(), saved._scale );
            CheckExactly( Attorney::TransformComponentTestAccess::PendingLocalValues( loaded.transform() )._translation, position );
            CHECK( loaded.transform().scalingMode() == saved._modeAfterLoad );
        }
    }

    TEST_CASE( "Whole-vector scales keep every axis while uniform mode still links single-axis edits", "[transform]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application app;
        PlatformContext context{ app };
        const TransformOnlyNode node{ context };
        TransformComponent& transform = node.transform();

        transform.setScaleY( 3.f );
        CheckExactly( node.pendingScale(), { 3.f, 3.f, 3.f } );
        CHECK( transform.scalingMode() == ScalingMode::UNIFORM );

        // Editor undo and scripts restore a whole vector
        transform.setScale( float3{ 4.f, 1.f, 0.5f } );
        CheckExactly( node.pendingScale(), { 4.f, 1.f, 0.5f } );
        CHECK( transform.scalingMode() == ScalingMode::NON_UNIFORM );

        transform.setScaleY( 2.f );
        CheckExactly( node.pendingScale(), { 4.f, 2.f, 0.5f } );

        // Equal axes do not switch the mode back; only the editor toggle does
        transform.setScale( 5.f, 5.f, 5.f );
        CheckExactly( node.pendingScale(), { 5.f, 5.f, 5.f } );
        CHECK( transform.scalingMode() == ScalingMode::NON_UNIFORM );
    }

    TEST_CASE( "A scale written this frame reads back as pending while the local values still hold the resolved scale",
               "[transform][editor]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application                                      app;
        PlatformContext                                  context{ app };
        const TransformOnlyNode                          node{ context };
        TransformComponent&                              transform     = node.transform();
        const float3                                     resolvedScale = transform.getLocalValues()._scale;

        // The property window's reset records its redo state in the frame it writes the scale
        transform.setScale( float3{ 4.f, 1.f, 0.5f } );
        CheckExactly( node.pendingScale(), { 4.f, 1.f, 0.5f } );
        CheckExactly( transform.getLocalValues()._scale, resolvedScale );
    }
} // namespace Divide
