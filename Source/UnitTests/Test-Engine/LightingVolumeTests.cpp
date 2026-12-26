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
    REQUIRE( settings.edgeFade( 3.f ) );
    REQUIRE( settings.probeSpacing( 0.75f ) );
    REQUIRE( settings.minimumLight( 0.25f ) );
    REQUIRE( settings.globalIllumination( false ) );
    REQUIRE( settings.reflections( true ) );
    const LightingVolumeSettings authored = settings;

    XML::Document tree;
    Attorney::EditorComponentTestAccess::Save( component, tree.root() );

    settings = LightingVolumeSettings{};
    Attorney::EditorComponentTestAccess::Load( component, tree.root() );
    CHECK( settings == authored );
    CHECK( changes == 6u );

    // Loading the same values again changes nothing, so the light is not rebuilt
    Attorney::EditorComponentTestAccess::Load( component, tree.root() );
    CHECK( changes == 6u );
}

TEST_CASE( "Lighting volume settings reject values a box cannot use", "[lighting-volume]" )
{
    using namespace Config::LightingVolumes;

    LightingVolumeSettings settings{};
    const LightingVolumeSettings defaults{};
    CHECK_FALSE( settings.size( { 0.f, 1.f, 1.f } ) );
    CHECK_FALSE( settings.size( { 1.f, 1.f, std::numeric_limits<F32>::infinity() } ) );
    CHECK_FALSE( settings.probeSpacing( std::numeric_limits<F32>::quiet_NaN() ) );
    CHECK( settings == defaults );

    CHECK( settings.size( { 0.001f, 5.f, 1e6f } ) );
    CHECK( settings.size() == float3( MIN_SIZE, 5.f, MAX_SIZE ) );
    CHECK( settings.probeSpacing( 0.f ) );
    CHECK( settings.probeSpacing() == MIN_PROBE_SPACING );
    CHECK( settings.edgeFade( -1.f ) );
    CHECK( settings.edgeFade() == 0.f );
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

TEST_CASE( "A lighting volume's probes surround the box and its fade", "[lighting-volume]" )
{
    const F32 spacing = GENERATE( 0.25f, 0.6f, 1.f, 1.5f, 8.f );
    const F32 fade = GENERATE( 0.f, 2.f, 20.f );
    const float3 size = GENERATE( float3( 0.5f, 0.5f, 0.5f ), float3( 46.f, 23.f, 24.f ), float3( 300.f, 40.f, 10.f ), float3( 1000.f, 1000.f, 1000.f ) );
    CAPTURE( spacing, fade, size.x, size.y, size.z );

    const LightingVolumeLayout layout = LightingVolumeLayout::Create( size, spacing, fade );
    CHECK( layout._spacing >= spacing );
    CHECK( layout.probeCount() > 0u );
    CHECK( layout.probeCount() <= Config::LightingVolumes::MAX_PROBES_PER_VOLUME );
    for ( U8 i = 0u; i < 3u; ++i )
    {
        CHECK( layout._cells[i] % 4 == 0 );
        const F32 outermostProbe = ( layout._cells[i] * 0.5f - 0.5f ) * layout._spacing;
        CHECK( outermostProbe >= size[i] * 0.5f + fade - 0.001f * layout._spacing );
    }
}

TEST_CASE( "A lighting volume keeps the authored spacing while its probes fit", "[lighting-volume]" )
{
    const LightingVolumeLayout atrium = LightingVolumeLayout::Create( { 46.f, 23.f, 24.f }, 1.5f, 2.f );
    CHECK( atrium._cells == int3( 36, 20, 20 ) );
    CHECK( atrium._spacing == 1.5f );
    CHECK( LightingVolumeLayout::Create( { 46.f, 23.f, 24.f }, 0.5f, 2.f )._spacing > 0.5f );
}

TEST_CASE( "A broken node scale still gives a lighting volume a grid", "[lighting-volume]" )
{
    constexpr F32 INF = std::numeric_limits<F32>::infinity();
    constexpr F32 NOT_A_NUMBER = std::numeric_limits<F32>::quiet_NaN();
    const F32 broken = GENERATE_COPY( INF, NOT_A_NUMBER, std::numeric_limits<F32>::max() );
    CAPTURE( broken );
    for ( const LightingVolumeLayout& layout : { LightingVolumeLayout::Create( { broken, 5.f, 10.f }, 1.5f, 2.f ),
                                                 LightingVolumeLayout::Create( float3( broken ), 1.5f, 2.f ),
                                                 LightingVolumeLayout::Create( { 10.f, 5.f, 10.f }, broken, 2.f ),
                                                 LightingVolumeLayout::Create( { 10.f, 5.f, 10.f }, 1.5f, broken ) } )
    {
        CHECK( std::isfinite( layout._spacing ) );
        CHECK( layout.probeCount() > 0u );
        CHECK( layout.probeCount() <= Config::LightingVolumes::MAX_PROBES_PER_VOLUME );
    }
}
}
