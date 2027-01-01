// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Core/Headers/Application.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Geometry/Shapes/Predefined/Headers/Box3DGeometry.h"
#include "Geometry/Shapes/Predefined/Headers/Quad3DGeometry.h"
#include "Geometry/Shapes/Predefined/Headers/Sphere3D.h"
#include "UnitTests/Test-Engine/GFXDeviceTestAccess.h"
#include "UnitTests/Test-Engine/KernelTestAccess.h"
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

    TEST_CASE( "A sphere's texture continues across its rows of triangles", "[geometry][sphere3d]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application app;
        Kernel kernel{ EngineCommandLine{}, app };
        PlatformContext& context = kernel.platformContext();
        SCOPE_EXIT
        {
            Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
            Attorney::GFXDeviceTestAccess::DestroyNoneAPIIfUninitialized( context.gfx() );
            context.terminate();
        };
        REQUIRE( Attorney::GFXDeviceTestAccess::CreateNoneAPI( context.gfx() ) == ErrorCode::NO_ERR );
        TaskPool& loader = context.taskPool( TaskPoolType::ASSET_LOADER );
        REQUIRE( loader.init( 1u ) );
        SCOPE_EXIT
        {
            loader.shutdown();
        };
        ResourceCache::Init( RenderAPI::None, context );
        SCOPE_EXIT
        {
            ResourceCache::Stop();
        };

        ResourceDescriptor<Sphere3D> descriptor{ "sphere_texture_test" };
        descriptor.flag( true ); // No default material
        descriptor.enumValue( Util::FLOAT_TO_UINT( 1.f ) );
        descriptor.ID( 8u );     // Resolution
        Handle<Sphere3D> handle = CreateResource( descriptor );
        SCOPE_EXIT
        {
            DestroyResource( handle );
            ResourceCache::OnFrameStart();
        };
        REQUIRE( Get( handle ) != nullptr );

        const VertexBuffer& vertices = *Get( handle )->geometryBuffer();
        const U32 vertexCount = to_U32( vertices.getVertexCount() );
        REQUIRE( vertexCount > 0u );

        U32 sharedPositions = 0u;
        for ( U32 i = 0u; i < vertexCount; ++i )
        {
            const float3 position = vertices.getPosition( i );
            const float2 uv = vertices.getTexCoord( i );
            CAPTURE( i, position.x, position.y, position.z, uv.s, uv.t );
            CHECK( uv.s >= -1e-3f );
            CHECK( uv.s <= 1.001f );

            const bool pole = std::abs( position.x ) < 1e-3f && std::abs( position.y ) < 1e-3f;
            for ( U32 j = i + 1u; j < vertexCount && !pole; ++j )
            {
                if ( position.distance( vertices.getPosition( j ) ) > 1e-3f )
                {
                    continue;
                }
                const float2 other = vertices.getTexCoord( j );
                CAPTURE( j, other.s, other.t );
                // The texture wraps once around the sphere, so both ends of the seam share their positions
                const F32 difference = std::abs( uv.s - other.s );
                CHECK( std::min( difference, std::abs( 1.f - difference ) ) < 1e-3f );
                CHECK( uv.t == Catch::Approx( other.t ).margin( 1e-3 ) );
                ++sharedPositions;
            }
        }
        CHECK( sharedPositions > 0u );
    }
} //namespace Divide
