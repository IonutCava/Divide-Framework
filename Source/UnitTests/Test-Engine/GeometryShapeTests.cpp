// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Geometry/Shapes/Predefined/Headers/Box3DGeometry.h"
#include "Geometry/Shapes/Predefined/Headers/Quad3DGeometry.h"
#include "Utility/Headers/XMLNode.h"

namespace Divide
{
    TEST_CASE( "Box3D face normals point out of their faces and match the winding", "[geometry][box3d]" )
    {
        using namespace Box3DGeometry;

        REQUIRE( std::size( Vertices ) == size_t{ FACE_COUNT } * VERTICES_PER_FACE );
        REQUIRE( std::size( Indices ) == size_t{ FACE_COUNT } * INDICES_PER_FACE );
        REQUIRE( std::size( FaceNormals ) == FACE_COUNT );

        for ( U8 face = 0u; face < FACE_COUNT; ++face )
        {
            CAPTURE( face );
            const float3& normal = FaceNormals[face];
            REQUIRE( normal.length() == Catch::Approx( 1.f ) );

            for ( U8 v = 0u; v < VERTICES_PER_FACE; ++v )
            {
                const float3& vertex = Vertices[face * VERTICES_PER_FACE + v];
                CAPTURE( v, vertex.x, vertex.y, vertex.z );
                CHECK( Dot( vertex, normal ) == Catch::Approx( 1.f ) );
            }

            for ( U8 tri = 0u; tri < INDICES_PER_FACE; tri += 3u )
            {
                const U16* idx = &Indices[face * INDICES_PER_FACE + tri];
                for ( U8 i = 0u; i < 3u; ++i )
                {
                    REQUIRE( idx[i] / VERTICES_PER_FACE == face );
                }

                const float3& a = Vertices[idx[0]];
                const float3 windingNormal = Normalized( Cross( Vertices[idx[1]] - a, Vertices[idx[2]] - a ) );
                CAPTURE( tri, windingNormal.x, windingNormal.y, windingNormal.z );
                CHECK( Dot( windingNormal, normal ) == Catch::Approx( 1.f ) );
            }
        }
    }

    TEST_CASE( "Box3D covers each axis direction with exactly one face", "[geometry][box3d]" )
    {
        using namespace Box3DGeometry;

        const float3 axes[] = { WORLD_X_AXIS, WORLD_X_NEG_AXIS, WORLD_Y_AXIS, WORLD_Y_NEG_AXIS, WORLD_Z_AXIS, WORLD_Z_NEG_AXIS };
        REQUIRE( std::size( axes ) == FACE_COUNT );

        for ( const float3& axis : axes )
        {
            CAPTURE( axis.x, axis.y, axis.z );
            U8 matches = 0u;
            for ( const float3& normal : FaceNormals )
            {
                if ( Dot( axis, normal ) > 0.99f )
                {
                    ++matches;
                }
            }
            CHECK( matches == 1u );
        }
    }

    TEST_CASE( "Quad edges survive a save", "[geometry][quad3d]" )
    {
        const Quad3DGeometry::Edges edges{ ._left = -2.5f, ._bottom = 0.1f, ._right = 7.25f, ._top = 3.f };
        const XML::Document document;
        Quad3DGeometry::SaveEdges( edges, document.root() );

        const std::optional<Quad3DGeometry::Edges> loaded = Quad3DGeometry::LoadEdges( document.root() );
        REQUIRE( loaded.has_value() );
        CHECK( *loaded == edges );
    }

    TEST_CASE( "Quad edges that enclose no area are not loaded", "[geometry][quad3d]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const auto loads = []( const std::string_view xml )
        {
            XML::Document document;
            REQUIRE( document.parse( xml, XML::Whitespace::TRIM, "quad test" ) );
            return Quad3DGeometry::LoadEdges( document.root() ).has_value();
        };

        CHECK( loads( R"(<edges left="0" bottom="0" right="1" top="1" />)" ) );
        CHECK_FALSE( loads( "<model>QUAD_3D</model>" ) );
        CHECK_FALSE( loads( R"(<edges left="0" bottom="0" right="1" />)" ) );
        CHECK_FALSE( loads( R"(<edges left="0" bottom="0" right="wide" top="1" />)" ) );
        CHECK_FALSE( loads( R"(<edges left="1" bottom="0" right="1" top="1" />)" ) );
        CHECK_FALSE( loads( R"(<edges left="0" bottom="2" right="1" top="1" />)" ) );
    }

    TEST_CASE( "Resizing a quad keeps its centre", "[geometry][quad3d]" )
    {
        const Quad3DGeometry::Edges edges{ ._left = 1.f, ._bottom = 2.f, ._right = 3.f, ._top = 6.f };
        const Quad3DGeometry::Edges resized = Quad3DGeometry::Resize( edges, { 10.f, 1.f } );
        CHECK( resized == Quad3DGeometry::Edges{ ._left = -3.f, ._bottom = 3.5f, ._right = 7.f, ._top = 4.5f } );

        const float2 smallest = Quad3DGeometry::Size( Quad3DGeometry::Resize( {}, { -1.f, 0.f } ) );
        CHECK( smallest.x == Catch::Approx( Quad3DGeometry::MIN_SIDE_LENGTH ).margin( 1e-6 ) );
        CHECK( smallest.y == Catch::Approx( Quad3DGeometry::MIN_SIDE_LENGTH ).margin( 1e-6 ) );
    }
} //namespace Divide
