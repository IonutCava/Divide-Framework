// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "Utility/Headers/XMLNode.h"

#include "AI/PathFinding/NavMeshes/Headers/NavMeshLoader.h"
#include "Core/Headers/Application.h"
#include "Core/Headers/PlatformContext.h"
#include "ECS/Components/Headers/EditorComponent.h"
#include "ECS/Components/Headers/NavigationComponent.h"
#include "Environment/Terrain/Headers/Terrain.h"
#include "Scenes/TestNavigation/Headers/TestNavigationRoute.h"

namespace Divide
{
    namespace Attorney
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

    namespace
    {
        // A flat width x height heightfield with the same triangle layout Terrain::postBuild produces
        void BuildGrid( const U32 width, const U32 height, vector<VertexBuffer::Vertex>& vertsOut, vector<uint3>& trisOut )
        {
            vertsOut.resize( to_size( width ) * height );
            for ( U32 z = 0u; z < height; ++z )
            {
                for ( U32 x = 0u; x < width; ++x )
                {
                    vertsOut[x + width * z]._position.set( to_F32( x ), 2.f, to_F32( z ) );
                }
            }

            for ( U32 z = 0u; z + 1u < height; ++z )
            {
                for ( U32 x = 0u; x + 1u < width; ++x )
                {
                    const U32 v = x + width * z;
                    trisOut.emplace_back( v, v + width + 1u, v + 1u );
                    trisOut.emplace_back( v, v + width, v + width + 1u );
                }
            }
        }
    }

    TEST_CASE( "Terrain height cache names are unique per descriptor", "[terrain][cache]" )
    {
        const vec2<U16> dims{ 64u, 64u };
        const float2 range{ -1.f, 6.f };

        const std::string main = TerrainHeightCacheName( "Main", "heightfield.raw", dims, range, 1u, false );
        const std::string featureTests = TerrainHeightCacheName( "FeatureTests", "heightfield.raw", dims, range, 1u, false );
        CHECK( main != featureTests );
        CHECK( main != TerrainHeightCacheName( "Main", "heightfield.raw", dims, range, 2u, false ) );
        CHECK( main != TerrainHeightCacheName( "Main", "heightfield.raw", dims, range, 1u, true ) );
        CHECK( main == TerrainHeightCacheName( "Main", "heightfield.raw", dims, range, 1u, false ) );
        CHECK( TerrainHeightCacheName( "a.b", "heightfield.raw", dims, range, 1u, false ) !=
               TerrainHeightCacheName( "a_b", "heightfield.raw", dims, range, 1u, false ) );

        // Same descriptor but a different grid or altitude range must not share a cache either
        CHECK( main != TerrainHeightCacheName( "Main", "heightfield.raw", vec2<U16>{ 128u, 64u }, range, 1u, false ) );
        CHECK( main != TerrainHeightCacheName( "Main", "heightfield.raw", dims, float2{ 0.f, 6.f }, 1u, false ) );

        // Path separators and other unsafe characters never reach the file system
        const std::string unsafe = TerrainHeightCacheName( "a/b\\c:d", "h f.raw", dims, range, 1u, false );
        CHECK( unsafe.find_first_of( "/\\: " ) == std::string::npos );
        CHECK( unsafe.ends_with( ".cache" ) );
    }

    TEST_CASE( "Terrain altitude ranges stay finite", "[terrain]" )
    {
        const F32 limit = std::numeric_limits<F32>::max();
        CHECK( TerrainAltitudeRangeIsValid( { -12.f, 40.f } ) );
        CHECK( TerrainAltitudeRangeIsValid( { 7.f, 7.f } ) );
        CHECK( TerrainAltitudeRangeIsValid( { -limit, -limit } ) );
        CHECK_FALSE( TerrainAltitudeRangeIsValid( { 3.f, -1.f } ) );
        CHECK_FALSE( TerrainAltitudeRangeIsValid( { -limit, limit } ) );
        CHECK_FALSE( TerrainAltitudeRangeIsValid( { std::numeric_limits<F32>::quiet_NaN(), 0.f } ) );
        CHECK_FALSE( TerrainAltitudeRangeIsValid( { 0.f, std::numeric_limits<F32>::infinity() } ) );
    }

    TEST_CASE( "Navigation geometry extraction accepts heightfield terrain data", "[navmesh][terrain]" )
    {
        using namespace AI::Navigation;

        vector<VertexBuffer::Vertex> verts;
        vector<uint3> tris;
        BuildGrid( 3u, 3u, verts, tris );
        REQUIRE( tris.size() == 8u );

        NavModelData data;
        // Pre-existing geometry: indices must be offset past it
        NavigationMeshLoader::AddVertex( &data, float3( 0.f ) );

        mat4<F32> transform{ float3( 10.f, 5.f, -3.f ) };
        REQUIRE( NavigationMeshLoader::AddTransformedGeometry( data, transform, verts, tris, SamplePolyAreas::SAMPLE_POLYAREA_GROUND ) );

        CHECK( data.getVertCount() == 1u + 9u );
        CHECK( data.getTriCount() == 8u );
        CHECK( data.getAreaTypes().size() == 8u );
        for ( const SamplePolyAreas area : data.getAreaTypes() )
        {
            CHECK( area == SamplePolyAreas::SAMPLE_POLYAREA_GROUND );
        }

        // Vertex 0 of the grid is (0, 2, 0) translated by the node transform
        CHECK( data._vertices[3] == Catch::Approx( 10.f ) );
        CHECK( data._vertices[4] == Catch::Approx( 7.f ) );
        CHECK( data._vertices[5] == Catch::Approx( -3.f ) );

        // First triangle: (v, v + w + 1, v + 1) = (0, 4, 1), offset by the one pre-existing vertex
        CHECK( data._triangles[0] == 1 );
        CHECK( data._triangles[1] == 5 );
        CHECK( data._triangles[2] == 2 );

        // Every index must reference a vertex that exists
        for ( U32 i = 0u; i < data.getTriCount() * 3u; ++i )
        {
            CHECK( data._triangles[i] >= 1 );
            CHECK( data._triangles[i] < to_I32( data.getVertCount() ) );
        }

        NavModelData mirroredData;
        const mat4<F32> mirroredTransform{ float3(0.f), float3(-1.f, 1.f, 1.f) };
        REQUIRE( NavigationMeshLoader::AddTransformedGeometry(mirroredData,
                                                              mirroredTransform,
                                                              verts,
                                                              tris,
                                                              SamplePolyAreas::SAMPLE_POLYAREA_GROUND) );
        CHECK( mirroredData._triangles[0] == 0 );
        CHECK( mirroredData._triangles[1] == 1 );
        CHECK( mirroredData._triangles[2] == 4 );
    }

    TEST_CASE( "Navigation geometry extraction rejects missing or invalid geometry without side effects", "[navmesh][terrain]" )
    {
        using namespace AI::Navigation;

        vector<VertexBuffer::Vertex> verts;
        vector<uint3> tris;
        BuildGrid( 3u, 3u, verts, tris );

        NavModelData data;
        const mat4<F32> identity{};

        CHECK_FALSE( NavigationMeshLoader::AddTransformedGeometry( data, identity, {}, tris, SamplePolyAreas::SAMPLE_POLYAREA_GROUND ) );
        CHECK_FALSE( NavigationMeshLoader::AddTransformedGeometry( data, identity, verts, {}, SamplePolyAreas::SAMPLE_POLYAREA_GROUND ) );

        const vector<uint3> outOfRange{ uint3( 0u, 1u, 99u ) };
        CHECK_FALSE( NavigationMeshLoader::AddTransformedGeometry( data, identity, verts, outOfRange, SamplePolyAreas::SAMPLE_POLYAREA_GROUND ) );
        CHECK( data.getVertCount() == 0u );
        CHECK( data.getTriCount() == 0u );

        // Valid triangles are kept, invalid ones are dropped
        vector<uint3> mixed = tris;
        mixed.emplace_back( 0u, 1u, 99u );
        REQUIRE( NavigationMeshLoader::AddTransformedGeometry( data, identity, verts, mixed, SamplePolyAreas::SAMPLE_POLYAREA_GROUND ) );
        CHECK( data.getTriCount() == tris.size() );
    }

    namespace
    {
        void CheckNavDataEqual( const AI::Navigation::NavModelData& a, const AI::Navigation::NavModelData& b )
        {
            REQUIRE( a.getVertCount() == b.getVertCount() );
            REQUIRE( a.getTriCount() == b.getTriCount() );
            REQUIRE( a.getAreaTypes() == b.getAreaTypes() );
            CHECK( std::equal( a._vertices.begin(), a._vertices.begin() + a.getVertCount() * 3u, b._vertices.begin() ) );
            CHECK( std::equal( a._triangles.begin(), a._triangles.begin() + a.getTriCount() * 3u, b._triangles.begin() ) );
        }
    }

    TEST_CASE( "Navigation geometry capture matches serial output across the parallel threshold", "[navmesh][terrain][threading]" )
    {
        using namespace AI::Navigation;

        platformInitRunListener::PlatformInit();
        Application app;
        PlatformContext context{ app };
        TaskPool& pool = context.taskPool( TaskPoolType::HIGH_PRIORITY );
        REQUIRE( pool.init( 3u ) );
        SCOPE_EXIT
        {
            pool.shutdown();
        };

        // Vertex counts: at the threshold (serial), just above it (parallel), well above it (parallel)
        const std::array<std::pair<U32, U32>, 3> grids{ { { 256u, 128u }, { 257u, 128u }, { 400u, 300u } } };
        const std::array<mat4<F32>, 2> transforms{ mat4<F32>{ float3( 10.f, 5.f, -3.f ) },
                                                   mat4<F32>{ float3( 1.f ), float3( -1.f, 1.f, 1.f ) } };
        for ( const auto& [width, height] : grids )
        {
            vector<VertexBuffer::Vertex> verts;
            vector<uint3> tris;
            BuildGrid( width, height, verts, tris );

            // Invalid triangles scattered across several partitions
            for ( size_t i = 5u; i < tris.size(); i += 4999u )
            {
                tris[i].y = to_U32( verts.size() ) + to_U32( i );
            }
            const size_t invalidCount = (tris.size() - 6u) / 4999u + 1u;

            for ( const mat4<F32>& transform : transforms )
            {
                NavModelData serial;
                NavModelData parallel;
                for ( NavModelData* data : { &serial, &parallel } )
                {
                    NavigationMeshLoader::AddVertex( data, float3( 1.f, 2.f, 3.f ) );
                    NavigationMeshLoader::AddTriangle( data, uint3( 0u ), 0u, SamplePolyAreas::SAMPLE_AREA_OBSTACLE );
                }

                REQUIRE( NavigationMeshLoader::AddTransformedGeometry( serial, transform, verts, tris, SamplePolyAreas::SAMPLE_POLYAREA_GROUND, nullptr ) );
                REQUIRE( NavigationMeshLoader::AddTransformedGeometry( parallel, transform, verts, tris, SamplePolyAreas::SAMPLE_POLYAREA_GROUND, &pool ) );
                CheckNavDataEqual( serial, parallel );

                CHECK( serial.getVertCount() == 1u + to_U32( verts.size() ) );
                CHECK( serial.getTriCount() == 1u + to_U32( tris.size() - invalidCount ) );
                CHECK( serial.getAreaTypes().size() == serial.getTriCount() );
                CHECK( serial.getAreaTypes()[0] == SamplePolyAreas::SAMPLE_AREA_OBSTACLE );

                // Independent check of ordering, compaction, offset and winding
                const bool mirrored = transform.det() < 0.f;
                size_t outTri = 1u;
                for ( const uint3& tri : tris )
                {
                    if ( tri.y >= verts.size() )
                    {
                        continue;
                    }
                    const U32 b = mirrored ? tri.z : tri.y;
                    const U32 c = mirrored ? tri.y : tri.z;
                    REQUIRE( serial._triangles[outTri * 3u + 0u] == to_I32( tri.x + 1u ) );
                    REQUIRE( serial._triangles[outTri * 3u + 1u] == to_I32( b + 1u ) );
                    REQUIRE( serial._triangles[outTri * 3u + 2u] == to_I32( c + 1u ) );
                    ++outTri;
                }
                CHECK( outTri == serial.getTriCount() );

                // A second capture into the same model keeps appending in order
                REQUIRE( NavigationMeshLoader::AddTransformedGeometry( serial, transform, verts, tris, SamplePolyAreas::SAMPLE_POLYAREA_WATER, nullptr ) );
                REQUIRE( NavigationMeshLoader::AddTransformedGeometry( parallel, transform, verts, tris, SamplePolyAreas::SAMPLE_POLYAREA_WATER, &pool ) );
                CheckNavDataEqual( serial, parallel );
            }

            // All-invalid input leaves the model untouched on the parallel route too
            const vector<uint3> allInvalid( tris.size(), uint3( 0u, 1u, to_U32( verts.size() ) ) );
            NavModelData untouched;
            NavigationMeshLoader::AddVertex( &untouched, float3( 0.f ) );
            const mat4<F32> identity{};
            CHECK_FALSE( NavigationMeshLoader::AddTransformedGeometry( untouched, identity, verts, allInvalid, SamplePolyAreas::SAMPLE_POLYAREA_GROUND, &pool ) );
            CHECK( untouched.getVertCount() == 1u );
            CHECK( untouched.getTriCount() == 0u );
            CHECK( untouched.getAreaTypes().empty() );
        }
    }

    TEST_CASE( "Navigation geometry capture falls back to the caller without a usable pool", "[navmesh][terrain][threading]" )
    {
        using namespace AI::Navigation;

        vector<VertexBuffer::Vertex> verts;
        vector<uint3> tris;
        BuildGrid( 257u, 128u, verts, tris );
        const mat4<F32> identity{};

        platformInitRunListener::PlatformInit();
        NavModelData reference;
        REQUIRE( NavigationMeshLoader::AddTransformedGeometry( reference, identity, verts, tris, SamplePolyAreas::SAMPLE_POLYAREA_GROUND ) );

        Application app;
        PlatformContext context{ app };
        TaskPool& pool = context.taskPool( TaskPoolType::HIGH_PRIORITY );

        // Uninitialised pool
        NavModelData uninitialised;
        REQUIRE( NavigationMeshLoader::AddTransformedGeometry( uninitialised, identity, verts, tris, SamplePolyAreas::SAMPLE_POLYAREA_GROUND, &pool ) );
        CheckNavDataEqual( reference, uninitialised );

        // Tiny pool
        REQUIRE( pool.init( 1u ) );
        SCOPE_EXIT
        {
            pool.shutdown();
        };
        NavModelData tiny;
        REQUIRE( NavigationMeshLoader::AddTransformedGeometry( tiny, identity, verts, tris, SamplePolyAreas::SAMPLE_POLYAREA_GROUND, &pool ) );
        CheckNavDataEqual( reference, tiny );
    }

    TEST_CASE( "Terrain triangle generation matches the serial grid layout", "[terrain][threading]" )
    {
        platformInitRunListener::PlatformInit();
        Application app;
        PlatformContext context{ app };
        TaskPool& pool = context.taskPool( TaskPoolType::HIGH_PRIORITY );
        REQUIRE( pool.init( 3u ) );
        SCOPE_EXIT
        {
            pool.shutdown();
        };

        CHECK( GenerateTerrainTriangles( 0u, 0u, &pool ).empty() );
        CHECK( GenerateTerrainTriangles( 1u, 50u, &pool ).empty() );
        CHECK( GenerateTerrainTriangles( 50u, 1u, &pool ).empty() );

        const std::array<std::pair<U16, U16>, 4> grids{ { { 3u, 3u }, { 256u, 128u }, { 257u, 128u }, { 513u, 301u } } };
        for ( const auto& [width, height] : grids )
        {
            vector<VertexBuffer::Vertex> verts;
            vector<uint3> expected;
            BuildGrid( width, height, verts, expected );

            const vector<uint3> serial = GenerateTerrainTriangles( width, height, nullptr );
            const vector<uint3> pooled = GenerateTerrainTriangles( width, height, &pool );
            REQUIRE( serial.size() == expected.size() );
            REQUIRE( pooled.size() == expected.size() );
            CHECK( std::equal( expected.begin(), expected.end(), serial.begin() ) );
            CHECK( std::equal( expected.begin(), expected.end(), pooled.begin() ) );
        }
    }

    TEST_CASE( "NavigationComponent fields round-trip through scene XML", "[navmesh][serialization]" )
    {
        platformInitRunListener::PlatformInit();
        Application app;
        PlatformContext context{ app };
        EditorComponent component{ context, ComponentType::NAVIGATION, "NAVIGATION" };

        using NavigationContext = NavigationComponent::NavigationContext;
        NavigationContext navContext = NavigationContext::NODE_IGNORE;
        bool detailOverride = false;

        NavigationComponent::RegisterFields( component,
        {
            ._getContext = [&navContext]() { return navContext; },
            ._setContext = [&navContext]( const NavigationContext value ) { navContext = value; },
            ._getDetailOverride = [&detailOverride]() { return detailOverride; },
            ._setDetailOverride = [&detailOverride]( const bool value ) { detailOverride = value; }
        } );

        // Both field names must fit Str<32> without truncation
        for ( const EditorComponentField& field : component.fields() )
        {
            CHECK( std::strlen( field._name.c_str() ) < 32u );
        }

        navContext = NavigationContext::NODE_OBSTACLE;
        detailOverride = true;
        XML::Document tree;
        Attorney::EditorComponentTestAccess::Save( component, tree.root() );
        CHECK( tree.root().child( "NAVIGATION" ).child( "Navigation__Context" ).tryValue<U32>() == 0u );
        CHECK( tree.root().child( "NAVIGATION" ).child( "Detail__Override" ).tryValue<bool>() == true );

        navContext = NavigationContext::NODE_IGNORE;
        detailOverride = false;
        Attorney::EditorComponentTestAccess::Load( component, tree.root() );
        CHECK( navContext == NavigationContext::NODE_OBSTACLE );
        CHECK( detailOverride );

        // An element without these fields leaves the defaults alone
        XML::Document missing;
        missing.root().appendChild( "NAVIGATION" ).appendChild( "Unrelated" ).setValue( 1 );
        navContext = NavigationContext::NODE_IGNORE;
        detailOverride = false;
        Attorney::EditorComponentTestAccess::Load( component, missing.root() );
        CHECK( navContext == NavigationContext::NODE_IGNORE );
        CHECK_FALSE( detailOverride );

        // Out of range context values are rejected
        XML::Document invalid;
        invalid.root().appendChild( "NAVIGATION" ).appendChild( "Navigation__Context" ).setValue( 7u );
        Attorney::EditorComponentTestAccess::Load( component, invalid.root() );
        CHECK( navContext == NavigationContext::NODE_IGNORE );
    }

    TEST_CASE( "TestNavigation route helpers pick opposite inset corners and detect detours", "[navmesh][scene]" )
    {
        using namespace TestNavigationRoute;

        BoundingBox bounds;
        bounds.set( float3( -50.f, 0.f, -50.f ), float3( 50.f, 10.f, 50.f ) );

        const Endpoints endpoints = ComputeEndpoints( bounds, 0.1f );
        CHECK( endpoints._start.x == Catch::Approx( -40.f ) );
        CHECK( endpoints._start.z == Catch::Approx( -40.f ) );
        CHECK( endpoints._end.x == Catch::Approx( 40.f ) );
        CHECK( endpoints._end.z == Catch::Approx( 40.f ) );
        CHECK( endpoints._start.y == Catch::Approx( 5.f ) );

        // Absurd insets are clamped so the endpoints never cross
        const Endpoints clamped = ComputeEndpoints( bounds, 5.f );
        CHECK( clamped._start.x < clamped._end.x );

        const vector<float3> straight{ endpoints._start, float3( 0.f, 3.f, 0.f ), endpoints._end };
        CHECK( MaxLateralDeviation( straight, endpoints._start, endpoints._end ) == Catch::Approx( 0.f ).margin( 1e-4f ) );

        const vector<float3> detour{ endpoints._start, float3( 20.f, 3.f, -20.f ), endpoints._end };
        CHECK( MaxLateralDeviation( detour, endpoints._start, endpoints._end ) > 10.f );

        CHECK( MaxLateralDeviation( {}, endpoints._start, endpoints._end ) == 0.f );

        const vector<Line> lines = BuildPathLines( detour, 0.5f, UColour4( 255u, 0u, 0u, 255u ), 2.f );
        REQUIRE( lines.size() == 2u );
        CHECK( lines[0]._positionStart.y == Catch::Approx( 5.5f ) );
        CHECK( lines[1]._positionStart == lines[0]._positionEnd );
        CHECK( BuildPathLines( { float3( 0.f ) }, 0.5f, UColour4( 255u ), 1.f ).empty() );
    }

    TEST_CASE( "BuildModelData matches serial and parallel output across mixed snapshot entries", "[navmesh]" )
    {
        platformInitRunListener::PlatformInit();
        using namespace AI::Navigation;
        using namespace AI::Navigation::NavigationMeshLoader;

        NavSceneSnapshot snapshot;
        {
            NavGeometryEntry boxEntry;
            boxEntry._detailLevel = MeshDetailLevel::BOUNDINGBOX;
            boxEntry._areaType = SamplePolyAreas::SAMPLE_AREA_OBSTACLE;
            BoundingBox bb;
            bb.set( float3( -1.f, 0.f, -1.f ), float3( 1.f, 2.f, 1.f ) );
            boxEntry._boxPoints = bb.getPoints();
            snapshot._entries.push_back( MOV( boxEntry ) );
        }
        {
            NavGeometryEntry meshEntry;
            meshEntry._detailLevel = MeshDetailLevel::MAXIMUM;
            meshEntry._areaType = SamplePolyAreas::SAMPLE_POLYAREA_GROUND;
            meshEntry._worldMatrix = mat4<F32>( float3( 3.f, 0.f, -2.f ), float3( 2.f, 1.f, 2.f ) );
            const U32 count = Config::Navigation::PARALLEL_GEOMETRY_VERTEX_THRESHOLD + 64u;
            meshEntry._positions.reserve( count );
            for ( U32 i = 0u; i < count; ++i )
            {
                meshEntry._positions.emplace_back( to_F32( i % 64u ), 0.f, to_F32( i / 64u ) );
            }
            for ( U32 i = 0u; i + 2u < count; i += 3u )
            {
                meshEntry._triangles.emplace_back( i, i + 1u, i + 2u );
            }
            snapshot._entries.push_back( MOV( meshEntry ) );
        }

        TaskPool pool{ "NavSnapshotTest" };
        REQUIRE( pool.init( 2u ) );
        SCOPE_EXIT
        {
            pool.shutdown();
        };

        NavModelData serial;
        NavModelData parallel;
        REQUIRE( BuildModelData( snapshot, serial, nullptr ) );
        REQUIRE( BuildModelData( snapshot, parallel, &pool ) );

        REQUIRE( serial.getVertCount() == parallel.getVertCount() );
        REQUIRE( serial.getTriCount() == parallel.getTriCount() );
        CHECK( serial.getVertCount() == 8u + Config::Navigation::PARALLEL_GEOMETRY_VERTEX_THRESHOLD + 64u );
        CHECK( std::equal( serial.getVerts(), serial.getVerts() + to_size( serial.getVertCount() ) * 3u, parallel.getVerts() ) );
        CHECK( std::equal( serial.getTris(), serial.getTris() + to_size( serial.getTriCount() ) * 3u, parallel.getTris() ) );
        CHECK( serial.getAreaTypes() == parallel.getAreaTypes() );
    }
}
