// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"

#include "Core/Headers/Application.h"
#include "Core/Headers/PlatformContext.h"
#include "UnitTests/Test-Engine/TransformTestHelpers.h"
#include "UnitTests/Test-Engine/XMLTestHelpers.h"

namespace Divide
{
    namespace
    {
        using ScalingMode = TransformComponent::ScalingMode;
        using UnitTests::TransformOnlyNode;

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
} // namespace Divide
