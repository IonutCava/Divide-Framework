// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"

#include "Core/Headers/Application.h"
#include "Core/Headers/PlatformContext.h"
#include "ECS/Components/Headers/EditorComponent.h"
#include "ECS/Components/Headers/HeatHazeComponent.h"
#include "Rendering/Camera/Headers/CameraSnapshot.h"
#include "Rendering/HeatHaze/Headers/HeatHaze.h"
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

namespace HeatHazeTests
{
using namespace Divide;
using namespace Divide::HeatHaze;

namespace
{
    constexpr U16 VIEWPORT_HEIGHT = 1080u;

    /// Sees everything within halfExtent of the origin
    [[nodiscard]] CameraSnapshot BoxCamera( const F32 halfExtent )
    {
        CameraSnapshot camera{};
        camera._eye.set( 0.f, 0.f, 0.f );
        camera._projectionMatrix.m[1][1] = 1.f;
        camera._isOrthoCamera = false;
        camera._frustumPlanes[0] = Plane<F32>( 1.f, 0.f, 0.f, halfExtent );
        camera._frustumPlanes[1] = Plane<F32>( -1.f, 0.f, 0.f, halfExtent );
        camera._frustumPlanes[2] = Plane<F32>( 0.f, 1.f, 0.f, halfExtent );
        camera._frustumPlanes[3] = Plane<F32>( 0.f, -1.f, 0.f, halfExtent );
        camera._frustumPlanes[4] = Plane<F32>( 0.f, 0.f, 1.f, halfExtent );
        camera._frustumPlanes[5] = Plane<F32>( 0.f, 0.f, -1.f, halfExtent );
        return camera;
    }

    [[nodiscard]] Volume VolumeAt( const float3& centre, const F32 strength = 0.1f )
    {
        Volume volume{};
        volume._centre = centre;
        volume._strength = strength;
        return volume;
    }
}

TEST_CASE( "Heat haze fields round-trip through scene XML", "[heat_haze][serialization]" )
{
    platformInitRunListener::PlatformInit();
    Application app;
    PlatformContext context{ app };
    EditorComponent component{ context, ComponentType::HEAT_HAZE, "HEAT_HAZE" };

    HeatHazeSettings settings{};
    HeatHazeComponent::RegisterFields( component, settings );
    settings.shape( Shape::SPHERE );
    settings.size( { 1.5f, 3.f, 0.75f } );
    settings.strength( 0.03125f );
    settings.speed( 2.f );
    settings.rippleSize( 0.25f );
    settings.edgeSoftness( 0.5f );

    XML::Document tree;
    Attorney::EditorComponentTestAccess::Save( component, tree.root() );
    REQUIRE( tree.root().child( "HEAT_HAZE" ) );

    settings = HeatHazeSettings{};
    Attorney::EditorComponentTestAccess::Load( component, tree.root() );
    CHECK( settings.shape() == Shape::SPHERE );
    CHECK( settings.size() == float3( 1.5f, 3.f, 0.75f ) );
    CHECK( settings.strength() == 0.03125f );
    CHECK( settings.speed() == 2.f );
    CHECK( settings.rippleSize() == 0.25f );
    CHECK( settings.edgeSoftness() == 0.5f );
}

TEST_CASE( "A heat haze that is switched off stays off after a save and load", "[heat_haze][serialization]" )
{
    platformInitRunListener::PlatformInit();
    Application app;
    PlatformContext context{ app };
    HeatHazeComponent haze{ nullptr, context };

    XML::Document tree;
    haze.enabled( false );
    haze.showBounds( true );
    haze.saveToXML( tree.root() );

    HeatHazeComponent loaded{ nullptr, context };
    loaded.loadFromXML( tree.root() );
    CHECK_FALSE( loaded.enabled() );
    CHECK_FALSE( loaded.showBounds() );
}

TEST_CASE( "Heat haze settings keep volumes drawable", "[heat_haze]" )
{
    HeatHazeSettings settings{};
    const float3 size = settings.size();
    const F32 strength = settings.strength();

    settings.size( float3( std::numeric_limits<F32>::quiet_NaN() ) );
    settings.strength( std::numeric_limits<F32>::infinity() );
    settings.shape( Shape::COUNT );
    CHECK( settings.size() == size );
    CHECK( settings.strength() == strength );
    CHECK( settings.shape() == Shape::BOX );

    settings.size( { 0.f, -1.f, 1e30f } );
    settings.strength( -1.f );
    settings.rippleSize( 0.f );
    settings.edgeSoftness( 0.f );
    CHECK( settings.size() == float3( Config::HeatHaze::MIN_SIZE, Config::HeatHaze::MIN_SIZE, Config::HeatHaze::MAX_SIZE ) );
    CHECK( settings.strength() == 0.f );
    CHECK( settings.rippleSize() > 0.f );
    CHECK( settings.edgeSoftness() > 0.f );
}

TEST_CASE( "Heat haze skips volumes that bend nothing in view", "[heat_haze]" )
{
    VisibleVolumes visible{};
    CameraSnapshot camera = BoxCamera( 10.f );
    const auto count = [&]( const Volume& volume )
    {
        return CollectVisible( { &volume, 1u }, camera, VIEWPORT_HEIGHT, visible );
    };

    CHECK( count( VolumeAt( { 0.f, 0.f, -5.f } ) ) == 1u );
    CHECK( count( VolumeAt( { 0.f, 0.f, -20.f } ) ) == 0u );
    CHECK( count( VolumeAt( { 0.f, 0.f, -5.f }, 0.f ) ) == 0u );

    camera = BoxCamera( 1e6f );
    CHECK( count( VolumeAt( { 0.f, 0.f, -1e5f } ) ) == 0u );

    camera._isOrthoCamera = true;
    CHECK( count( VolumeAt( { 0.f, 0.f, -5.f } ) ) == 0u );
}

TEST_CASE( "Heat haze fades with distance instead of popping", "[heat_haze]" )
{
    VisibleVolumes visible{};
    const CameraSnapshot camera = BoxCamera( 1e6f );

    F32 previous = 0.1f;
    size_t count = 1u;
    for ( F32 distance = 10.f; count > 0u; distance += 1.f )
    {
        REQUIRE( distance < 1000.f );
        const Volume volume = VolumeAt( { 0.f, 0.f, -distance } );
        count = CollectVisible( { &volume, 1u }, camera, VIEWPORT_HEIGHT, visible );
        const F32 strength = count > 0u ? visible[0]._params.x : 0.f;
        CHECK( strength <= previous );
        CHECK( previous - strength < 0.005f );
        previous = strength;
    }
}

TEST_CASE( "Heat haze keeps the nearest volumes when too many are in view", "[heat_haze]" )
{
    constexpr size_t LIMIT = Config::HeatHaze::MAX_VISIBLE_VOLUMES;
    vector<Volume> volumes;
    for ( size_t i = 0u; i < LIMIT * 2u; ++i )
    {
        volumes.push_back( VolumeAt( { 0.f, 0.f, -2.f - to_F32( LIMIT * 2u - i ) } ) );
        volumes.back()._speed = to_F32( i );
    }

    VisibleVolumes visible{};
    REQUIRE( CollectVisible( volumes, BoxCamera( 1000.f ), VIEWPORT_HEIGHT, visible ) == LIMIT );
    for ( const VolumeGPU& volume : visible )
    {
        CHECK( volume._params.y >= to_F32( LIMIT ) );
    }
}

TEST_CASE( "Heat haze volumes map their surface to the unit box", "[heat_haze]" )
{
    Volume volume = VolumeAt( { 3.f, 1.f, -6.f } );
    volume._halfExtents.set( 1.f, 2.f, 4.f );
    volume._orientation = quatf( WORLD_Y_AXIS, Angle::to_RADIANS( Angle::DEGREES_F{ 90.f } ) );
    CameraSnapshot camera = BoxCamera( 1000.f );
    camera._eye.set( 1.f, 2.f, 3.f );

    VisibleVolumes visible{};
    REQUIRE( CollectVisible( { &volume, 1u }, camera, VIEWPORT_HEIGHT, visible ) == 1u );

    const auto toLocal = [&]( const float3& world )
    {
        const float3 relative = world - camera._eye;
        float3 local;
        for ( U8 i = 0u; i < 3u; ++i )
        {
            const float4& row = visible[0]._cameraToVolume[i];
            local[i] = Dot( row.xyz, relative ) + row.w;
        }
        return local;
    };

    for ( U8 axis = 0u; axis < 3u; ++axis )
    {
        float3 corner( 0.f );
        corner[axis] = volume._halfExtents[axis];
        const float3 local = toLocal( volume._centre + volume._orientation * corner );
        for ( U8 i = 0u; i < 3u; ++i )
        {
            CHECK( local[i] == Catch::Approx( i == axis ? 1.f : 0.f ).margin( 1e-4 ) );
        }
    }
}

} // namespace HeatHazeTests
