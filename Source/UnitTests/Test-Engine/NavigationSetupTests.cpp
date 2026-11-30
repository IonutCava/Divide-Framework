// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"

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
            static void Save(const EditorComponent& component, boost::property_tree::ptree& tree)
            {
                component.saveToXML(tree);
            }

            static void Load(EditorComponent& component, const boost::property_tree::ptree& tree)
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

        const std::string main = TerrainHeightCacheName( "Main", "heightfield.raw", dims, range );
        const std::string featureTests = TerrainHeightCacheName( "FeatureTests", "heightfield.raw", dims, range );
        CHECK( main != featureTests );
        CHECK( main == TerrainHeightCacheName( "Main", "heightfield.raw", dims, range ) );
        CHECK( TerrainHeightCacheName( "a.b", "heightfield.raw", dims, range ) !=
               TerrainHeightCacheName( "a_b", "heightfield.raw", dims, range ) );

        // Same descriptor but a different grid or altitude range must not share a cache either
        CHECK( main != TerrainHeightCacheName( "Main", "heightfield.raw", vec2<U16>{ 128u, 64u }, range ) );
        CHECK( main != TerrainHeightCacheName( "Main", "heightfield.raw", dims, float2{ 0.f, 6.f } ) );

        // Path separators and other unsafe characters never reach the file system
        const std::string unsafe = TerrainHeightCacheName( "a/b\\c:d", "h f.raw", dims, range );
        CHECK( unsafe.find_first_of( "/\\: " ) == std::string::npos );
        CHECK( unsafe.ends_with( ".cache" ) );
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
        boost::property_tree::ptree tree;
        Attorney::EditorComponentTestAccess::Save( component, tree );
        CHECK( tree.get<U32>( "NAVIGATION.Navigation__Context" ) == 0u );
        CHECK( tree.get<bool>( "NAVIGATION.Detail__Override" ) == true );

        navContext = NavigationContext::NODE_IGNORE;
        detailOverride = false;
        Attorney::EditorComponentTestAccess::Load( component, tree );
        CHECK( navContext == NavigationContext::NODE_OBSTACLE );
        CHECK( detailOverride );

        // An element without these fields leaves the defaults alone
        boost::property_tree::ptree missing;
        missing.put( "NAVIGATION.Unrelated", 1 );
        navContext = NavigationContext::NODE_IGNORE;
        detailOverride = false;
        Attorney::EditorComponentTestAccess::Load( component, missing );
        CHECK( navContext == NavigationContext::NODE_IGNORE );
        CHECK_FALSE( detailOverride );

        // Out of range context values are rejected
        boost::property_tree::ptree invalid;
        invalid.put( "NAVIGATION.Navigation__Context", 7u );
        Attorney::EditorComponentTestAccess::Load( component, invalid );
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
}
