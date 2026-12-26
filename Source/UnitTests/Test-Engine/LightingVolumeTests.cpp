// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"

#include "Core/Headers/Application.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Math/Headers/TransformInterface.h"
#include "ECS/Components/Headers/EditorComponent.h"
#include "Rendering/GlobalIllumination/Headers/LightingVolume.h"
#include "Utility/Headers/XMLNode.h"

namespace Divide::Attorney
{
    class EditorComponentTestAccess
    {
    public:
        static void Save(const EditorComponent& component, const XML::Node& tree)
        {
            component.saveToXML(tree);
        }

        static void Load(EditorComponent& component, const XML::Node& tree)
        {
            component.loadFromXML(tree);
        }
    };
}

namespace LightingVolumeTests
{
using namespace Divide;

TEST_CASE( "Lighting volume fields round-trip through scene XML", "[lighting-volume][serialization]" )
{
    platformInitRunListener::PlatformInit();
    Application app;
    PlatformContext context{ app };
    EditorComponent component{ context, ComponentType::ENVIRONMENT_PROBE, "ENVIRONMENT_PROBE" };

    LightingVolumeSettings settings{};
    U32 changes = 0u;
    LightingVolumeSettings::RegisterFields( component, settings, [&changes]() { ++changes; } );

    REQUIRE( settings.size( { 46.f, 23.f, 24.f } ) );
    REQUIRE( settings.reflections( true ) );
    const LightingVolumeSettings authored = settings;

    XML::Document tree;
    Attorney::EditorComponentTestAccess::Save( component, tree.root() );

    settings = LightingVolumeSettings{};
    Attorney::EditorComponentTestAccess::Load( component, tree.root() );
    CHECK( settings == authored );
    CHECK( changes == 2u );

    // Loading the same values again changes nothing, so the light is not rebuilt
    Attorney::EditorComponentTestAccess::Load( component, tree.root() );
    CHECK( changes == 2u );
}

TEST_CASE( "Lighting volume settings reject values a box cannot use", "[lighting-volume]" )
{
    using namespace Config::LightingVolumes;

    LightingVolumeSettings settings{};
    const LightingVolumeSettings defaults{};
    CHECK_FALSE( settings.size( { 0.f, 1.f, 1.f } ) );
    CHECK_FALSE( settings.size( { 1.f, 1.f, std::numeric_limits<F32>::infinity() } ) );
    CHECK( settings == defaults );

    CHECK( settings.size( { 0.001f, 5.f, 1e6f } ) );
    CHECK( settings.size() == float3( MIN_SIZE, 5.f, MAX_SIZE ) );
}

TEST_CASE( "A lighting volume's box follows its node's transform", "[lighting-volume]" )
{
    const float3 size{ 4.f, 2.f, 6.f };
    const float3 scale = GENERATE( float3( 1.f, 1.f, 1.f ), float3( 2.f, 0.5f, 3.f ), float3( -2.f, 1.f, 1.f ) );
    TransformValues world{};
    world._translation.set( 10.f, -3.f, 7.f );
    world._orientation.fromEuler( Angle::RADIANS_F( 0.4f ), Angle::RADIANS_F( 0.9f ), Angle::RADIANS_F( -0.6f ) );
    world._scale = scale;

    const OBB box = LightingVolumeBox( size, world );
    const mat4<F32> matrix{ world._translation, world._scale, world._orientation.getConjugate() }; // As TransformSystem builds it
    for ( U32 corner = 0u; corner < 8u; ++corner )
    {
        const float3 side{ corner & 1u ? 1.f : -1.f, corner & 2u ? 1.f : -1.f, corner & 4u ? 1.f : -1.f };
        const float3 expected = matrix.transformCoord( size * 0.5f * side );
        float3 actual = box.position();
        for ( U8 i = 0u; i < 3u; ++i )
        {
            CHECK( box.halfExtents()[i] > 0.f );
            actual += box.axis()[i] * ( box.halfExtents()[i] * side[i] * ( scale[i] < 0.f ? -1.f : 1.f ) );
        }
        CAPTURE( corner );
        CHECK_THAT( ( actual - expected ).length(), Catch::Matchers::WithinAbs( 0.f, 1e-4f ) );
    }
}
}
