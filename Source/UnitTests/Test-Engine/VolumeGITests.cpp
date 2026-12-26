// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"

#include "Rendering/GlobalIllumination/Headers/LightingVolume.h"
#include "Rendering/GlobalIllumination/Headers/VolumeGeometry.h"
#include "Rendering/GlobalIllumination/Headers/VolumeSchedule.h"

#include <map>

namespace VolumeGITests
{
using namespace Divide;

namespace
{
    struct TriangleView
    {
        std::array<float3, 3> _corners;
        U32 _surface;
    };

    /// Reads the data the way giField.cmn does
    vector<TriangleView> Triangles( const VolumeGeometry& geometry )
    {
        constexpr U32 WORDS = 10u;
        vector<TriangleView> triangles;
        for ( U32 i = 0u; i < geometry._triangleCount; ++i )
        {
            const U32 base = geometry._words[0] + WORDS * i;
            TriangleView& triangle = triangles.emplace_back();
            for ( U32 c = 0u; c < 3u; ++c )
            {
                triangle._corners[c].set( std::bit_cast<F32>( geometry._words[base + 3u * c] ),
                                          std::bit_cast<F32>( geometry._words[base + 3u * c + 1u] ),
                                          std::bit_cast<F32>( geometry._words[base + 3u * c + 2u] ) );
            }
            triangle._surface = geometry._words[base + 9u];
        }
        return triangles;
    }

    /// A flat square grid in the XZ plane
    void AddGrid( VolumeGeometrySource& source, const float3& corner, const F32 size, const U32 cells, const FColour3& albedo )
    {
        VolumeGeometrySource::Surface& surface = source._surfaces.emplace_back();
        surface._transform = MAT4_IDENTITY;
        surface._albedo = albedo;
        surface._mesh = to_U32( source._meshes.size() );
        vector<float3>& positions = source._meshes.emplace_back();
        const F32 step = size / to_F32( cells );
        for ( U32 z = 0u; z <= cells; ++z )
        {
            for ( U32 x = 0u; x <= cells; ++x )
            {
                positions.emplace_back( corner.x + to_F32( x ) * step, corner.y, corner.z + to_F32( z ) * step );
                if ( x < cells && z < cells )
                {
                    const U32 first = z * ( cells + 1u ) + x;
                    surface._triangles.emplace_back( first, first + cells + 1u, first + 1u );
                    surface._triangles.emplace_back( first + 1u, first + cells + 1u, first + cells + 2u );
                }
            }
        }
    }

    OBB Box( const float3& halfExtents )
    {
        return OBB( VECTOR3_ZERO, halfExtents, { WORLD_X_AXIS, WORLD_Y_AXIS, WORLD_Z_AXIS } );
    }
}

TEST_CASE( "The nearest unfinished volume updates first without starving the others", "[lighting-volume][gi]" )
{
    std::array<VolumeCandidate, 4> volumes
    {
        VolumeCandidate{ ._distance = 20.f, ._waited = 0u, ._ready = true, ._captured = false },
        VolumeCandidate{ ._distance = 5.f, ._waited = 0u, ._ready = true, ._captured = false },
        VolumeCandidate{ ._distance = 0.f, ._waited = 9u, ._ready = true, ._captured = true },
        VolumeCandidate{ ._distance = 0.f, ._waited = 99u, ._ready = false, ._captured = false }
    };
    std::array<U32, 4> updates{};
    for ( U32 frame = 0u; frame < 40u; ++frame )
    {
        ++updates[PickVolume( volumes, frame )];
    }
    CHECK( updates == std::array<U32, 4>{ 0u, 30u, 10u, 0u } );

    volumes[1]._captured = true;
    CHECK( PickVolume( volumes, 0u ) == 0u );
    CHECK( PickVolume( {}, 0u ) == NO_VOLUME );
    CHECK( PickVolume( { &volumes[3], 1u }, 3u ) == NO_VOLUME );
}

TEST_CASE( "Finished volumes take turns and the one around the camera goes twice as often", "[lighting-volume][gi]" )
{
    std::array<VolumeCandidate, 3> volumes
    {
        VolumeCandidate{ ._distance = 30.f, ._ready = true, ._captured = true },
        VolumeCandidate{ ._distance = 0.f, ._ready = true, ._captured = true },
        VolumeCandidate{ ._distance = 60.f, ._ready = true, ._captured = true }
    };
    std::array<U32, 3> updates{};
    for ( U32 frame = 0u; frame < 400u; ++frame )
    {
        const size_t picked = PickVolume( volumes, frame );
        REQUIRE( picked < volumes.size() );
        ++updates[picked];
        for ( VolumeCandidate& volume : volumes )
        {
            ++volume._waited;
        }
        volumes[picked]._waited = 0u;
    }
    CHECK( updates[1] > updates[0] );
    CHECK( updates[1] > updates[2] );
    CHECK( std::min( updates[0], updates[2] ) >= 80u );
}

TEST_CASE( "Probe blocks fill the first gap that holds them", "[lighting-volume][gi]" )
{
    CHECK( FindFreeElements( {}, 10u, 100u, 90u ) == 10u );
    CHECK( FindFreeElements( {}, 10u, 100u, 91u ) == NO_ELEMENT );

    std::array<ElementBlock, 3> used{ ElementBlock{ 60u, 20u }, ElementBlock{ 10u, 10u }, ElementBlock{ 30u, 15u } };
    CHECK( FindFreeElements( used, 10u, 100u, 10u ) == 20u );
    CHECK( FindFreeElements( used, 10u, 100u, 15u ) == 45u );
    CHECK( FindFreeElements( used, 10u, 100u, 20u ) == 80u );
    CHECK( FindFreeElements( used, 10u, 100u, 21u ) == NO_ELEMENT );
}

TEST_CASE( "A volume's block has room for all its parts", "[lighting-volume][gi]" )
{
    using namespace LightingVolumeBlock;
    const U32 probes = GENERATE( 64u, 14400u, Config::LightingVolumes::MAX_PROBES_PER_VOLUME );
    CHECK( Light( probes, 0u ) == Light( probes, 2u ) );
    CHECK( Light( probes, 1u ) - Light( probes, 0u ) == HISTORY_ELEMENTS * probes );
    CHECK( Captures( probes ) - Light( probes, 1u ) == HISTORY_ELEMENTS * probes );
    CHECK( Elements( probes ) > Captures( probes ) + CAPTURE_ELEMENTS * probes + SHADOW_ELEMENTS );
}

TEST_CASE( "The capture budget settles where a step meets its GPU time", "[lighting-volume][gi]" )
{
    constexpr F32 TARGET = 2.f;
    constexpr F32 FIXED = 0.6f;
    const F32 msPerMillion = GENERATE( 0.05f, 0.2f, 0.5f );
    CapturePacer pacer( TARGET, 3'000'000.f );
    F32 captureMS = 0.f;
    for ( U32 update = 1u; update < 60u; ++update )
    {
        const F32 budget = pacer.begin( update );
        captureMS = budget * 1e-6f * msPerMillion;
        // Either result can arrive first
        if ( update % 2u == 0u )
        {
            pacer.measured( update, FIXED + captureMS, captureMS, false );
            pacer.completed( update, 100u, 200u );
        }
        else
        {
            pacer.completed( update, 100u, 200u );
            pacer.measured( update, FIXED + captureMS, captureMS, false );
        }
    }
    CHECK_THAT( FIXED + captureMS, Catch::Matchers::WithinAbs( TARGET, 0.05f ) );
}

TEST_CASE( "Slow frames give captures more time", "[lighting-volume][gi]" )
{
    // A GPU that idles at a low clock behind a slow CPU
    constexpr F32 TARGET = 2.f;
    constexpr F32 MS_PER_MILLION = 0.8f;
    const auto settledMS = []( CapturePacer& pacer, const F32 frameMS )
    {
        F32 captureMS = 0.f;
        for ( U32 update = 1u; update < 60u; ++update )
        {
            pacer.frame( frameMS );
            captureMS = pacer.begin( update ) * 1e-6f * MS_PER_MILLION;
            pacer.measured( update, captureMS, captureMS, false );
            pacer.completed( update, 100u, 200u );
        }
        return captureMS;
    };
    CapturePacer pacer( TARGET, 3'000'000.f );
    CHECK_THAT( settledMS( pacer, 10.f ), Catch::Matchers::WithinAbs( TARGET, 0.05f ) );
    CHECK_THAT( settledMS( pacer, 60.f ), Catch::Matchers::WithinAbs( 60.f * CapturePacer::FRAME_SHARE, 0.05f ) );

    // One long frame between fast ones
    CHECK_THAT( settledMS( pacer, 10.f ), Catch::Matchers::WithinAbs( TARGET, 0.05f ) );
    const F32 budget = pacer.budget();
    pacer.frame( 900.f );
    const F32 captureMS = pacer.begin( 100u ) * 1e-6f * MS_PER_MILLION;
    pacer.measured( 100u, captureMS, captureMS, false );
    pacer.completed( 100u, 100u, 200u );
    CHECK_THAT( pacer.budget(), Catch::Matchers::WithinRel( budget, 0.05f ) );
}

TEST_CASE( "First looks finish although even a small step takes long", "[lighting-volume][gi]" )
{
    // Costs of the lowest quality in GIAtrium, whose first looks visit about 400 million triangles
    constexpr F32 OTHER = 0.4f;
    constexpr F32 SHORTEST_CAPTURE = 0.8f;
    constexpr F32 MS_PER_MILLION = 0.06f;
    CapturePacer pacer( 1.25f, 2'000'000.f );
    F32 visited = 0.f;
    for ( U32 update = 1u; update <= 400u; ++update )
    {
        const F32 budget = pacer.begin( update );
        const F32 captureMS = SHORTEST_CAPTURE + budget * 1e-6f * MS_PER_MILLION;
        visited += budget;
        pacer.measured( update, OTHER + captureMS, captureMS, false );
        pacer.completed( update, 100u, 200u );
    }
    CHECK( visited >= 400'000'000.f );
}

TEST_CASE( "Graphics work beside captures does not starve them", "[lighting-volume][gi]" )
{
    constexpr F32 TARGET = 2.f;
    constexpr F32 FIXED = 0.6f;
    constexpr F32 MS_PER_MILLION = 0.1f;
    constexpr F32 SLOWDOWN = 5.f;
    CapturePacer pacer( TARGET, 3'000'000.f );
    F32 captureMS = 0.f;
    const auto run = [&]( const U32 first, const U32 count, const F32 msPerMillion )
    {
        for ( U32 update = first; update < first + count; ++update )
        {
            captureMS = pacer.begin( update ) * 1e-6f * msPerMillion;
            const F32 slowdown = update % 20u == 0u ? 1.f : SLOWDOWN; // Now and then a step runs alone
            pacer.measured( update, ( FIXED + captureMS ) * slowdown, captureMS * slowdown, true );
            pacer.completed( update, 100u, 200u );
        }
    };
    run( 1u, 200u, MS_PER_MILLION );
    CHECK_THAT( FIXED + captureMS, Catch::Matchers::WithinAbs( TARGET, 0.4f ) );

    // Captures that really became dearer still lower the budget
    run( 201u, 400u, MS_PER_MILLION * 4.f );
    CHECK_THAT( FIXED + captureMS, Catch::Matchers::WithinAbs( TARGET, 0.4f ) );
}

TEST_CASE( "The capture budget ignores results that say nothing about it", "[lighting-volume][gi]" )
{
    CapturePacer pacer( 2.f, 3'000'000.f );
    const F32 budget = pacer.begin( 1u );
    pacer.completed( 1u, 50u, 50u );
    pacer.measured( 1u, 0.1f, 0.05f, false );
    CHECK( pacer.budget() == budget );

    // Too late, never started and broken timestamps
    auto ret = pacer.begin( 2u );
    ret = pacer.begin( 18u );
    DIVIDE_UNUSED( ret );
    pacer.completed( 2u, 1u, 100u );
    pacer.measured( 2u, 9.f, 8.f, false );
    pacer.completed( 99u, 1u, 100u );
    pacer.measured( 99u, 9.f, 8.f, false );
    pacer.completed( 18u, 1u, 100u );
    pacer.measured( 18u, 1.f, 5.f, false );
    pacer.measured( 18u, std::numeric_limits<F32>::quiet_NaN(), 0.f, false );
    CHECK( pacer.budget() == budget );
}

TEST_CASE( "Simplified geometry fits a volume and keeps small surfaces", "[lighting-volume][gi]" )
{
    VolumeGeometrySource source{};
    source._box = Box( { 20.f, 5.f, 20.f } );
    AddGrid( source, { -20.f, 0.f, -20.f }, 40.f, 200u, { 1.f, 0.f, 0.f } );
    AddGrid( source, { 0.f, 1.f, 0.f }, 1.f, 1u, { 0.f, 1.f, 0.f } );
    AddGrid( source, { 200.f, 0.f, 200.f }, 10.f, 4u, { 0.f, 0.f, 1.f } );

    const std::atomic_bool cancelled{ false };
    const VolumeGeometry geometry = SimplifyVolumeGeometry( source, cancelled );
    CHECK( geometry._surfaceCount == 3u );
    CHECK( geometry._sourceTriangleCount == 80002u );
    CHECK( geometry._triangleCount <= Config::LightingVolumes::MAX_TRIANGLES_PER_VOLUME );
    REQUIRE( geometry._words.size() == geometry._words[0] + 10u * geometry._triangleCount );

    std::array<F32, 4> area{};
    for ( const TriangleView& triangle : Triangles( geometry ) )
    {
        REQUIRE( triangle._surface >= 1u );
        REQUIRE( triangle._surface <= 3u );
        area[triangle._surface] += Cross( triangle._corners[1] - triangle._corners[0], triangle._corners[2] - triangle._corners[0] ).length() * 0.5f;
    }
    CHECK_THAT( area[1], Catch::Matchers::WithinRel( 1600.f, 0.02f ) );
    CHECK_THAT( area[2], Catch::Matchers::WithinRel( 1.f, 0.02f ) );
    // Out of every probe's reach
    CHECK( area[3] == 0.f );
    CHECK( ( geometry._words[1] & 0xffffffu ) == 0x0000f2u );
    CHECK( ( geometry._words[5] & 0xffffffu ) == 0x00f200u );
}

TEST_CASE( "Simplified walls stay closed", "[lighting-volume][gi]" )
{
    constexpr U32 CELLS = 80u;
    VolumeGeometrySource source{};
    source._box = Box( { 10.f, 10.f, 10.f } );
    VolumeGeometrySource::Surface& surface = source._surfaces.emplace_back();
    surface._transform = MAT4_IDENTITY;
    vector<float3>& positions = source._meshes.emplace_back();
    // An uneven box
    for ( U32 side = 0u; side < 6u; ++side )
    {
        const U32 first = to_U32( positions.size() );
        for ( U32 v = 0u; v <= CELLS; ++v )
        {
            for ( U32 u = 0u; u <= CELLS; ++u )
            {
                const F32 s = to_F32( u ) / CELLS;
                const F32 t = to_F32( v ) / CELLS;
                const F32 bump = s * ( 1.f - s ) * t * ( 1.f - t ) * std::sin( s * 40.f ) * std::cos( t * 40.f );
                const F32 along = side % 2u == 0u ? 5.f + bump : -5.f - bump;
                const F32 across = to_F32( u ) * 10.f / CELLS - 5.f;
                const F32 up = to_F32( v ) * 10.f / CELLS - 5.f;
                positions.push_back( side < 2u ? float3{ along, across, up } : side < 4u ? float3{ across, along, up } : float3{ across, up, along } );
                if ( u < CELLS && v < CELLS )
                {
                    const U32 corner = first + v * ( CELLS + 1u ) + u;
                    surface._triangles.emplace_back( corner, corner + 1u, corner + CELLS + 1u );
                    surface._triangles.emplace_back( corner + 1u, corner + CELLS + 2u, corner + CELLS + 1u );
                }
            }
        }
    }

    const std::atomic_bool cancelled{ false };
    const VolumeGeometry geometry = SimplifyVolumeGeometry( source, cancelled );
    CHECK( geometry._triangleCount <= Config::LightingVolumes::TRIANGLES_PER_VOLUME );
    CHECK( geometry._triangleCount > Config::LightingVolumes::TRIANGLES_PER_VOLUME / 2u );

    using Point = std::array<F32, 3>;
    std::map<std::pair<Point, Point>, U32> edges;
    for ( const TriangleView& triangle : Triangles( geometry ) )
    {
        for ( U32 c = 0u; c < 3u; ++c )
        {
            const float3& a = triangle._corners[c];
            const float3& b = triangle._corners[( c + 1u ) % 3u];
            const Point from{ a.x, a.y, a.z };
            const Point to{ b.x, b.y, b.z };
            ++edges[std::minmax( from, to )];
        }
    }
    CHECK( std::ranges::all_of( edges, []( const auto& edge ) { return edge.second == 2u; } ) );
}

TEST_CASE( "Small glowing surfaces become point-like lights", "[lighting-volume][gi]" )
{
    VolumeGeometrySource source{};
    source._box = Box( { 20.f, 5.f, 20.f } );
    AddGrid( source, { 0.2f, 1.f, 0.2f }, 0.5f, 2u, { 1.f, 1.f, 1.f } );
    AddGrid( source, { -20.f, 0.f, -20.f }, 40.f, 40u, { 1.f, 1.f, 1.f } );
    for ( VolumeGeometrySource::Surface& surface : source._surfaces )
    {
        surface._emission.set( 3.f, 2.f, 1.f );
    }

    const std::atomic_bool cancelled{ false };
    const VolumeGeometry geometry = SimplifyVolumeGeometry( source, cancelled );
    REQUIRE( geometry._emitterCount == 1u );
    // The small one's light comes from the emitter, the broad one's from the captures.
    CHECK( ( geometry._words[1] >> 31u ) == 1u );
    CHECK( ( geometry._words[5] >> 31u ) == 0u );
    const U32 emitter = geometry._words[0] - 1u - 9u;
    CHECK_THAT( std::bit_cast<F32>( geometry._words[emitter] ), Catch::Matchers::WithinAbs( 0.45f, 0.001f ) );
    CHECK_THAT( std::bit_cast<F32>( geometry._words[emitter + 7u] ), Catch::Matchers::WithinAbs( 0.0625f, 0.001f ) );
    CHECK( geometry._words[emitter + 8u] == 1u );
}

TEST_CASE( "A volume keeps its brightest small lights", "[lighting-volume][gi]" )
{
    // Each surface makes nine lights and keeps all of them or none
    constexpr U32 SURFACES = 40u;
    constexpr U32 LIGHTS = 9u;
    constexpr U32 KEPT = Config::LightingVolumes::MAX_EMITTERS_PER_VOLUME / LIGHTS;
    STATIC_REQUIRE( KEPT < SURFACES );

    VolumeGeometrySource source{};
    source._box = Box( { 20.f, 5.f, 20.f } );
    for ( U32 i = 0u; i < SURFACES; ++i )
    {
        AddGrid( source, { to_F32( i % 8u ) * 5.f - 20.f, 1.f, to_F32( i / 8u ) * 5.f - 20.f }, 3.f, 3u, { 1.f, 1.f, 1.f } );
        source._surfaces.back()._emission.set( 1.f + to_F32( i ), 0.f, 0.f );
    }

    const std::atomic_bool cancelled{ false };
    const VolumeGeometry geometry = SimplifyVolumeGeometry( source, cancelled );
    CHECK( geometry._emitterCount == KEPT * LIGHTS );
    for ( U32 i = 0u; i < SURFACES; ++i )
    {
        CAPTURE( i );
        CHECK( ( geometry._words[1u + 4u * i] >> 31u ) == ( i >= SURFACES - KEPT ? 1u : 0u ) );
    }
}

TEST_CASE( "White surfaces return less light than they receive", "[lighting-volume][gi]" )
{
    VolumeGeometrySource source{};
    source._box = Box( { 5.f, 5.f, 5.f } );
    AddGrid( source, { -5.f, 0.f, -5.f }, 10.f, 1u, { 1.f, 1.f, 1.f } );
    const std::atomic_bool cancelled{ false };
    const VolumeGeometry geometry = SimplifyVolumeGeometry( source, cancelled );
    for ( const U32 shift : { 0u, 8u, 16u } )
    {
        CHECK( ( ( geometry._words[1] >> shift ) & 255u ) < 255u );
    }
}

TEST_CASE( "Cancelled geometry returns early and empty scenes stay valid", "[lighting-volume][gi]" )
{
    VolumeGeometrySource source{};
    source._box = Box( { 5.f, 5.f, 5.f } );
    const std::atomic_bool running{ false };
    const std::atomic_bool cancelled{ true };
    const VolumeGeometry empty = SimplifyVolumeGeometry( source, running );
    CHECK( empty._triangleCount == 0u );
    CHECK( empty._words == vector<U32>{ 2u, 0u } );

    AddGrid( source, { -5.f, 0.f, -5.f }, 10.f, 10u, { 1.f, 1.f, 1.f } );
    CHECK( SimplifyVolumeGeometry( source, cancelled )._triangleCount == 0u );
}
}
