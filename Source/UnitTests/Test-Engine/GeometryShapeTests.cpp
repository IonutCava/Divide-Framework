// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Geometry/Shapes/Predefined/Headers/Box3DGeometry.h"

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
} //namespace Divide
