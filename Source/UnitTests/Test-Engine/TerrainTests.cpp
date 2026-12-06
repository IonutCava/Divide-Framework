// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "Environment/Terrain/Headers/TerrainDescriptor.h"
#include "Environment/Vegetation/Headers/Vegetation.h"
#include "../../../assets/shaders/glsl/common/vegetationWind.cmn"
#include "../../../assets/shaders/glsl/common/terrainTessellation.cmn"

namespace Divide
{
    namespace
    {
        // The largest sway over a sweep of gust and flutter phases, before the height bend.
        template<typename Sway>
        [[nodiscard]] F32 MaxWindSway( const float2& wind, Sway&& sway )
        {
            const float2 crossWind{ -wind.y, wind.x };
            F32 maxSway = 0.f;
            for ( I32 i = 0; i < 256; ++i )
            {
                const F32 gustPhase = to_F32( i ) * 0.05f;
                const F32 flutterPhase = to_F32( i ) * 0.37f;
                maxSway = std::max( maxSway, sway( wind, crossWind, gustPhase, flutterPhase ).length() );
            }
            return maxSway;
        }

        [[nodiscard]] F32 SmoothStep( const F32 edge0, const F32 edge1, const F32 x ) noexcept
        {
            const F32 t = std::clamp( (x - edge0) / (edge1 - edge0), 0.f, 1.f );
            return t * t * (3.f - 2.f * t);
        }

        // Mirrors grassBend() in common/vegetationBend.cmn.
        [[nodiscard]] float3 GrassBend( const float4& bend, const float3& root, const float3& vertex, const float3& camera, const F32 cardFraction ) noexcept
        {
            const float2 away{ root.x - camera.x, root.z - camera.z };
            const F32 distanceXZ = away.length();
            const F32 heightFade = 1.f - SmoothStep( bend.z, bend.w, std::abs( camera.y - root.y ) );
            const F32 angle = bend.y * cardFraction * heightFade * (1.f - SmoothStep( 0.f, bend.x, distanceXZ ));
            if ( angle <= 0.f )
            {
                return vertex;
            }

            const float2 direction = distanceXZ > 1e-4f ? away / distanceXZ : float2{ 1.f, 0.f };
            const float3 offset = vertex - root;
            const F32 along = offset.x * direction.x + offset.z * direction.y;
            const F32 bentAlong = along * std::cos( angle ) + offset.y * std::sin( angle );
            const F32 bentUp = offset.y * std::cos( angle ) - along * std::sin( angle );
            return root + float3{ offset.x + direction.x * (bentAlong - along), bentUp, offset.z + direction.y * (bentAlong - along) };
        }
    }

    TEST_CASE("Tree wind keeps the trunk still and sways the canopy inside conservative culling bounds", "[vegetation][wind]")
    {
        using std::sin;
        CHECK_FALSE(TREE_WIND_ANIMATED(1u, 0.f));
        CHECK_FALSE(TREE_WIND_ANIMATED(1u, -0.5f));
        CHECK(TREE_WIND_ANIMATED(1u, 0.01f));
        CHECK_FALSE(TREE_WIND_ANIMATED(2u, 20.f));
        CHECK(TREE_WIND_PADDING(20.f, 0.f) == 0.f);

        CHECK(TREE_WIND_BEND(0.f) == 0.f);
        CHECK(TREE_WIND_BEND(1.f) == 1.f);
        CHECK(TREE_WIND_BEND(0.3f) < 0.03f);
        F32 previousGrowth = 0.f;
        for (I32 i = 1; i <= 10; ++i)
        {
            const F32 growth = TREE_WIND_BEND(to_F32(i) * 0.1f) - TREE_WIND_BEND(to_F32(i - 1) * 0.1f);
            CHECK(growth > previousGrowth);
            previousGrowth = growth;
        }

        // Turned upside down by its model rotation, the mesh's lowest point becomes its top.
        const BoundingBox meshBounds{float3{-2.6f, -13.f, -2.3f}, float3{2.7f, 0.1f, 3.4f}};
        CHECK(VegetationTreeHeight(meshBounds, quatf{}) == Catch::Approx(0.1f));
        const F32 height = VegetationTreeHeight(meshBounds, quatf(WORLD_X_AXIS, Angle::to_RADIANS(Angle::DEGREES_F(180.f))));
        CHECK(height == Catch::Approx(13.f));
        const F32 cullRadius = VegetationTreeCullRadius(meshBounds);
        CHECK(height <= cullRadius);

        for (const float2 wind : {float2{0.1f, 0.7f}, float2{1.f, -1.f}})
        {
            const F32 sway = MaxWindSway(wind, [](const float2& w, const float2& crossWind, const F32 gustPhase, const F32 flutterPhase)
            {
                return w * TREE_WIND_ALONG(gustPhase, flutterPhase) + crossWind * TREE_WIND_ACROSS(gustPhase);
            });
            CHECK(sway > 0.f);
            for (const F32 scale : {0.05f, 1.f, 8.f})
            {
                CHECK(height * scale * TREE_WIND_BEND(1.f) * sway <= TREE_WIND_PADDING(cullRadius * scale, wind.length()));
            }
        }
    }

    TEST_CASE("Grass wind keeps roots still and bends blade tips inside the culling reach", "[vegetation][wind]")
    {
        using std::sin;
        // Card vertices sit at their fraction of the blade height, so the bend grows quadratically up the card.
        CHECK(GRASS_WIND_BEND(0.f, 0.f) == 0.f);
        CHECK(GRASS_WIND_BEND(0.5f, 0.5f) == Catch::Approx(0.25f * GRASS_WIND_BEND(1.f, 1.f)));
        CHECK(GRASS_WIND_BEND(0.9f, 0.9f) - GRASS_WIND_BEND(0.5f, 0.5f) > GRASS_WIND_BEND(0.5f, 0.5f) - GRASS_WIND_BEND(0.1f, 0.1f));

        const float4 grassExtents{1.f, 1.f, 1.f, 1.6f};
        for (const float2 wind : {float2{0.1f, 0.7f}, float2{1.f, -1.f}, float2{0.f, 1.f}})
        {
            const F32 sway = MaxWindSway(wind, [](const float2& w, const float2& crossWind, const F32 gustPhase, const F32 flutterPhase)
            {
                return w * GRASS_WIND_ALONG(gustPhase, flutterPhase) + crossWind * GRASS_WIND_ACROSS(gustPhase);
            });
            CHECK(sway > 0.f);
            for (const F32 scale : {0.25f, 1.f, 3.f})
            {
                const F32 windReach = VegetationGrassReach(grassExtents, scale, wind.x, wind.y) - VegetationGrassReach(grassExtents, scale, 0.f, 0.f);
                CHECK(GRASS_WIND_BEND(grassExtents.w * scale, 1.f) * sway <= windReach);
            }
        }
    }

    TEST_CASE("Grass camera bend turns vertices about their roots and away from the camera", "[vegetation][render_smoke]")
    {
        const GrassBendSettings settings{};
        const float4 uniform = VegetationGrassBendUniform( settings, true );
        CHECK( uniform.x == Catch::Approx( Config::Vegetation::GRASS_BEND_RADIUS ) );
        CHECK( uniform.y == Catch::Approx( Config::Vegetation::GRASS_BEND_ANGLE_DEGREES * M_PI_DIV_180_f ) );
        CHECK( uniform.z == Catch::Approx( 0.5f * Config::Vegetation::GRASS_BEND_FADE_HEIGHT ) );
        CHECK( uniform.w == Catch::Approx( Config::Vegetation::GRASS_BEND_FADE_HEIGHT ) );
        // Off, the angle is zero but the fade range stays valid for smoothstep.
        GrassBendSettings disabled{};
        disabled._enabled = false;
        for ( const float4& off : { VegetationGrassBendUniform( settings, false ), VegetationGrassBendUniform( disabled, true ) } )
        {
            CHECK( off.y == 0.f );
            CHECK( off.z < off.w );
        }

        const float4 grassExtents{ 1.f, 1.f, 1.f, 1.9f };
        const float3 root{ 4.f, 2.f, -3.f };
        const float3 camera{ 3.f, 3.8f, -3.5f };
        constexpr F32 scale = 1.25f;
        const float3 cullCentre = root + float3{ 0.f, 0.5f * grassExtents.y * scale, 0.f };
        const F32 cullRadius = grassExtents.w * scale + 0.5f * grassExtents.y * scale;
        VegetationInstanceBounds bounds;
        VegetationData data{};
        data._positionAndScale = float4{ root, scale };
        bounds.add( data );
        const BoundingBox nodeBox = bounds.padded( VegetationGrassReach( grassExtents, scale, 0.f, 0.f ) );

        bool movedAway = false;
        for ( const F32 cardFraction : { 0.f, 1.f / 3.f, 2.f / 3.f, 1.f } )
        {
            for ( const float3& local : { float3{ -1.f, 1.f, 0.f }, float3{ 1.f, 1.f, 0.f }, float3{ 0.2f, 1.f, -0.9f }, float3{ -0.6f, 1.f, 0.7f } } )
            {
                const float3 vertex = root + float3{ local.x, local.y * cardFraction, local.z } * scale;
                const float3 bent = GrassBend( uniform, root, vertex, camera, cardFraction );
                CHECK( (bent - root).length() == Catch::Approx( (vertex - root).length() ).margin( 1e-4f ) );
                CHECK( (bent - cullCentre).length() <= cullRadius + 1e-4f );
                CHECK( nodeBox.containsPoint( bent ) );
                if ( cardFraction == 0.f )
                {
                    CHECK( bent == vertex );
                }
                else
                {
                    // In the vertical plane through the camera, the root-to-vertex direction turns away from the camera.
                    float2 away{ root.x - camera.x, root.z - camera.z };
                    away /= away.length();
                    const F32 along = (vertex.x - root.x) * away.x + (vertex.z - root.z) * away.y;
                    const F32 bentAlong = (bent.x - root.x) * away.x + (bent.z - root.z) * away.y;
                    const F32 turned = (vertex.y - root.y) * bentAlong - along * (bent.y - root.y);
                    CHECK( turned >= -1e-5f );
                    movedAway = movedAway || turned > 0.f;
                }
            }
        }
        CHECK( movedAway );

        const float3 tip = root + float3{ 0.f, scale, 0.f };
        CHECK( GrassBend( uniform, root, tip, root + float3{ settings._radius, 1.f, 0.f }, 1.f ) == tip );
        CHECK( GrassBend( uniform, root, tip, root + float3{ 0.5f, settings._fadeHeight, 0.f }, 1.f ) == tip );
        CHECK( GrassBend( VegetationGrassBendUniform( disabled, true ), root, tip, camera, 1.f ) == tip );
        CHECK( GrassBend( uniform, root, tip, root + float3{ 0.f, 1.f, 0.f }, 1.f ) != tip );
    }

    TEST_CASE("Grass bends only in the colour view", "[vegetation][render_smoke]")
    {
        for ( U8 stage = 0u; stage < to_U8( RenderStage::COUNT ); ++stage )
        {
            const RenderStagePass stagePass{ static_cast<RenderStage>(stage), RenderPassType::MAIN_PASS };
            CHECK( GrassBendsInPass( stagePass ) == (static_cast<RenderStage>(stage) == RenderStage::DISPLAY) );
        }
        CHECK( GrassBendsInPass( RenderStagePass{ RenderStage::DISPLAY, RenderPassType::PRE_PASS } ) );
    }

    TEST_CASE("Tree wind invalidates cached shadows once per frame and when wind stops", "[vegetation][wind][shadow]")
    {
        VegetationWindState state;
        const float3 wind{0.1f, 0.7f, 2.f};
        CHECK(state.update(0u, 16667u, wind));
        CHECK_FALSE(state.update(0u, 16667u, wind));
        CHECK(state.update(1u, 16667u, wind));
        CHECK_FALSE(state.update(2u, 0u, wind));
        CHECK(state.update(3u, 16667u, float3{0.f}));
        CHECK_FALSE(state.update(4u, 16667u, float3{0.f}));
        CHECK(state.update(5u, 0u, float3{0.3f, 0.5f, 0.f}));
        CHECK_FALSE(state.update(6u, 16667u, float3{0.3f, 0.5f, 0.f}));
    }

    TEST_CASE("Tree wind animates only in passes that refresh their shadows every frame", "[vegetation][wind][shadow]")
    {
        const auto shadowPass = []( const ShadowType type, const U16 index, const U8 pass )
        {
            RenderStagePass stagePass{ RenderStage::SHADOW, RenderPassType::COUNT, index,
                                       static_cast<RenderStagePass::VariantType>(type) };
            stagePass._pass = static_cast<RenderStagePass::PassIndex>(pass);
            return stagePass;
        };

        CHECK( TreeWindAnimatedInPass( RenderStagePass{ RenderStage::DISPLAY, RenderPassType::PRE_PASS } ) );
        CHECK( TreeWindAnimatedInPass( RenderStagePass{ RenderStage::DISPLAY, RenderPassType::MAIN_PASS } ) );
        CHECK( TreeWindAnimatedInPass( RenderStagePass{ RenderStage::REFLECTION, RenderPassType::MAIN_PASS } ) );
        CHECK( TreeWindAnimatedInPass( shadowPass( ShadowType::SINGLE, 2u, 0u ) ) );
        CHECK( TreeWindAnimatedInPass( shadowPass( ShadowType::CUBEMAP, 1u, 5u ) ) );
        CHECK( TreeWindAnimatedInPass( shadowPass( ShadowType::CSM, 0u, 0u ) ) );
        CHECK( TreeWindAnimatedInPass( shadowPass( ShadowType::CSM, 1u, 0u ) ) );
        for ( U8 cascade = 1u; cascade < Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT; ++cascade )
        {
            CAPTURE( cascade );
            CHECK_FALSE( TreeWindAnimatedInPass( shadowPass( ShadowType::CSM, 0u, cascade ) ) );
        }
        CHECK_FALSE( TreeWindAnimatedInPass( ShadowMap::WorldAOStagePass() ) );

        CHECK( TREE_WIND_ENABLED( 1.f ) );
        CHECK_FALSE( TREE_WIND_ENABLED( 0.f ) );
    }

    TEST_CASE( "Terrain tessellation stops at two vertices per heightmap texel without cracking ring borders", "[terrain][shadow]" )
    {
        constexpr F32 uvDivisor = TessellationParams::PATCHES_PER_TILE_EDGE * 2.f;
        constexpr F32 heightmapTexels = 2048.f;
        const F32 texelEdge = uvDivisor / heightmapTexels;

        CHECK( TERRAIN_HEIGHTMAP_TESS_LIMIT( texelEdge, heightmapTexels, uvDivisor ) == Catch::Approx( 2.f ) );

        // WarScene's innermost ring: 0.25 local-unit tiles split into PATCHES_PER_TILE_EDGE patches.
        const F32 innerPatchEdge = 0.25f / TessellationParams::PATCHES_PER_TILE_EDGE;
        CHECK( TERRAIN_HEIGHTMAP_TESS_LIMIT( innerPatchEdge, heightmapTexels, uvDivisor ) == Catch::Approx( 8.f ) );

        // Each ring doubles its patch size; a patch halves its larger neighbour's edge level, so the limits must match.
        for ( F32 patchEdge = innerPatchEdge; patchEdge <= 4.f * innerPatchEdge; patchEdge *= 2.f )
        {
            CAPTURE( patchEdge );
            CHECK( 0.5f * TERRAIN_HEIGHTMAP_TESS_LIMIT( 2.f * patchEdge, heightmapTexels, uvDivisor ) ==
                   Catch::Approx( TERRAIN_HEIGHTMAP_TESS_LIMIT( patchEdge, heightmapTexels, uvDivisor ) ) );
        }
    }

    TEST_CASE( "Terrain tess editor field names fit EditorComponentField Str<32>", "[terrain][editor]" )
    {
        // Names longer than 31 characters overflow EditorComponentField::_name's fixed buffer.
        CHECK( TessellationParams::TESSELLATED_TRIANGLE_WIDTH_FIELD.size() < 32u );
        CHECK( TessellationParams::SHADOW_TESS_TRIANGLE_WIDTH_FIELD.size() < 32u );
        CHECK( Util::MakeXMLSafe( TessellationParams::SHADOW_TESS_TRIANGLE_WIDTH_FIELD ) ==
               "Shadow__Tess__Triangle__Width" );
    }

    TEST_CASE( "Terrain shadow passes use the shadow tess triangle width", "[terrain][shadow]" )
    {
        TessellationParams params{};
        params.tessellatedTriangleWidth( 32u );
        params.shadowTessellatedTriangleWidth( 8u );

        CHECK( TerrainTessTriangleWidth( params, RenderStage::SHADOW ) == 8u );
        CHECK( TerrainTessTriangleWidth( params, RenderStage::DISPLAY ) == 32u );
        CHECK( TerrainTessTriangleWidth( params, RenderStage::REFLECTION ) == 32u );
        CHECK( TerrainTessTriangleWidth( params, RenderStage::REFRACTION ) == 32u );

        // Coverage guard: every stage either takes the shadow width or the main width.
        for ( U8 stage = 0u; stage < to_base( RenderStage::COUNT ); ++stage )
        {
            const RenderStage renderStage = static_cast<RenderStage>( stage );
            const U32 width = TerrainTessTriangleWidth( params, renderStage );
            CAPTURE( stage );
            if ( renderStage == RenderStage::SHADOW )
            {
                CHECK( width == params.shadowTessellatedTriangleWidth() );
            }
            else
            {
                CHECK( width == params.tessellatedTriangleWidth() );
            }
        }
    }

    TEST_CASE( "Terrain heightmap TBN keeps tangent direction when derivatives shrink", "[terrain][shader]" )
    {
        // Mirrors GetTerrainTBNWV in terrainSplatting.frag. Not a dual-compiled .cmn: vec3
        // normalize/cross are GLSL builtins, unlike the scalar macros in waterComposite.cmn.
        const auto fallbackTangent = []( const float3& N, const float3& tangentV )
        {
            const F32 vLen2 = Dot( tangentV, tangentV );
            if ( vLen2 > 1e-20f )
            {
                const float3 V = tangentV * ( 1.f / std::sqrt( vLen2 ) );
                const float3 B = V - N * Dot( N, V );
                const F32 bLen2 = Dot( B, B );
                if ( bLen2 > 1e-8f )
                {
                    return Cross( B * ( 1.f / std::sqrt( bLen2 ) ), N );
                }
            }
            return Normalized( Cross( N, std::abs( N.y ) < 0.999f ? float3{ 0.f, 1.f, 0.f } : float3{ 1.f, 0.f, 0.f } ) );
        };
        const auto terrainTangent = [&fallbackTangent]( const float3& N, const float3& tangentU, const float3& tangentV )
        {
            const F32 uLen2 = Dot( tangentU, tangentU );
            if ( uLen2 <= 1e-20f )
            {
                return fallbackTangent( N, tangentV );
            }
            const float3 U = tangentU * ( 1.f / std::sqrt( uLen2 ) );
            float3 T = U - N * Dot( N, U );
            const F32 tLen2 = Dot( T, T );
            if ( tLen2 > 1e-8f )
            {
                return T * ( 1.f / std::sqrt( tLen2 ) );
            }
            return fallbackTangent( N, tangentV );
        };
        const auto bitangentColumn = []( const float3& N, const float3& T, const float3& tangentV )
        {
            const float3 B = Normalized( Cross( N, T ) );
            F32 bSign = 1.f;
            const F32 vLen2 = Dot( tangentV, tangentV );
            if ( vLen2 > 1e-20f )
            {
                const F32 alignment = Dot( B, tangentV * ( 1.f / std::sqrt( vLen2 ) ) );
                if ( std::abs( alignment ) > 1e-4f )
                {
                    bSign = alignment > 0.f ? 1.f : -1.f;
                }
            }
            return B * bSign;
        };

        const float3 N{ 0.f, 0.f, 1.f };
        // CodeRabbit case: flat terrain, small position/UV derivatives from a distant camera.
        const float3 positionDx{ 0.125f, 0.f, 0.f };
        const float3 positionDy{ 0.f, 0.125f, 0.f };
        const float2 uvDx{ 1.f / 2048.f, 0.f };
        const float2 uvDy{ 0.f, -1.f / 2048.f };
        const F32 uvDet = uvDx.x * uvDy.y - uvDx.y * uvDy.x;
        const F32 uvOrientation = uvDet >= 0.f ? 1.f : -1.f;
        const float3 tangentU = (positionDx * uvDy.y - positionDy * uvDx.y) * uvOrientation;
        const float3 tangentV = (positionDy * uvDx.x - positionDx * uvDy.x) * uvOrientation;

        const float3 nearT = terrainTangent( N, tangentU, tangentV );
        const float3 farT = terrainTangent( N, tangentU * 0.5f, tangentV * 0.5f );
        CHECK( nearT.x == Catch::Approx( 1.f ).margin( 1e-5f ) );
        CHECK( farT.x == Catch::Approx( 1.f ).margin( 1e-5f ) );
        CHECK( Dot( nearT, farT ) == Catch::Approx( 1.f ).margin( 1e-5f ) );

        // U parallel to N: the fallback builds T from V, so the bitangent column keeps a non-zero handedness.
        const float3 slopedN = Normalized( float3{ 1.f, 1.f, 0.f } );
        const float3 slopedV{ 0.f, 0.f, 1.f };
        for ( const float3& degenerateU : { slopedN * 2.f, float3{ 0.f } } )
        {
            CAPTURE( degenerateU.x, degenerateU.y, degenerateU.z );
            const float3 T = terrainTangent( slopedN, degenerateU, slopedV );
            CHECK( Dot( T, slopedN ) == Catch::Approx( 0.f ).margin( 1e-5f ) );
            CHECK( T.length() == Catch::Approx( 1.f ).margin( 1e-5f ) );
            CHECK( bitangentColumn( slopedN, T, slopedV ).length() == Catch::Approx( 1.f ).margin( 1e-5f ) );
            CHECK( Dot( bitangentColumn( slopedN, T, slopedV ), slopedV ) > 0.f );
        }

        // Mirrored V keeps the opposite handedness instead of collapsing to +1.
        const float3 mirroredT = terrainTangent( slopedN, float3{ 0.f }, -slopedV );
        CHECK( Dot( bitangentColumn( slopedN, mirroredT, -slopedV ), -slopedV ) > 0.f );

        // UV determinant 0 => tangentV is 0. sign(0) must not zero the bitangent.
        const float3 zeroVT = terrainTangent( N, float3{ 0.f }, float3{ 0.f } );
        const float3 zeroVB = bitangentColumn( N, zeroVT, float3{ 0.f } );
        CHECK( zeroVB.length() == Catch::Approx( 1.f ).margin( 1e-5f ) );
        CHECK( Dot( zeroVB, N ) == Catch::Approx( 0.f ).margin( 1e-5f ) );
        CHECK( Dot( zeroVB, zeroVT ) == Catch::Approx( 0.f ).margin( 1e-5f ) );
    }

    TEST_CASE( "Terrain tile-factor shader declaration contains a literal opening brace", "[terrain][render_smoke]" )
    {
        CHECK( BuildTerrainTileFactorArrayHeader( 1u ) == "const vec2 CURRENT_TILE_FACTORS[4] = {\n" );
        CHECK( BuildTerrainTileFactorArrayHeader( 3u ) == "const vec2 CURRENT_TILE_FACTORS[12] = {\n" );
        CHECK( BuildTerrainTileFactorArrayHeader( 8u ) == "const vec2 CURRENT_TILE_FACTORS[32] = {\n" );
    }

    TEST_CASE( "Terrain descriptors load the vegetation billboard directory", "[terrain][render_smoke]" )
    {
        platformInitRunListener::PlatformInit();
        boost::property_tree::ptree terrainNode;
        terrainNode.put( "descriptor", "main" );
        terrainNode.put( "waterCaustics", "terrain_water_caustics.jpg" );

        TerrainDescriptor descriptor{};
        Init( descriptor, "TerrainTest" );
        REQUIRE( LoadFromXML( descriptor, terrainNode, "TerrainTest" ) );
        CHECK( GetVariable( descriptor, "vegetationTextureLocation" ) == "assets/miscimages" );
        CHECK( GetVariable( descriptor, "grassBillboard1" ) == "billboardgrass0001.png" );
    }

    TEST_CASE( "Terrain descriptors round-trip underwater blend tuning", "[terrain][render_smoke]" )
    {
        platformInitRunListener::PlatformInit();
        boost::property_tree::ptree terrainNode;
        terrainNode.put( "descriptor", "main" );
        terrainNode.put( "waterCaustics", "terrain_water_caustics.jpg" );

        TerrainDescriptor defaults{};
        Init( defaults, "TerrainUnderwaterDefaults" );
        REQUIRE( LoadFromXML( defaults, terrainNode, "TerrainUnderwaterDefaults" ) );
        CHECK( GetVariableF( defaults, "underwaterShorelineWidth" ) == Catch::Approx( 0.75f ) );
        CHECK( GetVariableF( defaults, "underwaterShallowFade" ) == Catch::Approx( 20.0f ) );

        terrainNode.put( "underwaterShorelineWidth", 1.25f );
        terrainNode.put( "underwaterShallowFade", 12.0f );
        terrainNode.put( "underwaterTileScale", 80.0f );

        TerrainDescriptor tuned{};
        Init( tuned, "TerrainUnderwaterTuned" );
        REQUIRE( LoadFromXML( tuned, terrainNode, "TerrainUnderwaterTuned" ) );
        CHECK( GetVariableF( tuned, "underwaterShorelineWidth" ) == Catch::Approx( 1.25f ) );
        CHECK( GetVariableF( tuned, "underwaterShallowFade" ) == Catch::Approx( 12.0f ) );
        CHECK( GetVariableF( tuned, "underwaterTileScale" ) == Catch::Approx( 80.0f ) );

        boost::property_tree::ptree saved;
        SaveToXML( tuned, saved );
        CHECK( saved.get<F32>( "underwaterShorelineWidth" ) == Catch::Approx( 1.25f ) );
        CHECK( saved.get<F32>( "underwaterShallowFade" ) == Catch::Approx( 12.0f ) );
        CHECK( saved.get<F32>( "underwaterTileScale" ) == Catch::Approx( 80.0f ) );
    }

    TEST_CASE( "Terrain descriptors round-trip grass bend tuning and reject invalid values", "[terrain][vegetation][serialization]" )
    {
        boost::property_tree::ptree terrainNode;
        const GrassBendSettings defaults = LoadGrassBendFromXML( terrainNode, "TerrainBendDefaults" );
        CHECK( defaults._enabled == Config::Vegetation::GRASS_BEND_ENABLED );
        CHECK( defaults._radius == Catch::Approx( Config::Vegetation::GRASS_BEND_RADIUS ) );
        CHECK( defaults._angleDegrees == Catch::Approx( Config::Vegetation::GRASS_BEND_ANGLE_DEGREES ) );
        CHECK( defaults._fadeHeight == Catch::Approx( Config::Vegetation::GRASS_BEND_FADE_HEIGHT ) );

        terrainNode.put( "grassBend", false );
        terrainNode.put( "grassBendRadius", 4.5f );
        terrainNode.put( "grassBendAngle", 35.f );
        terrainNode.put( "grassBendFadeHeight", 9.f );
        const GrassBendSettings tuned = LoadGrassBendFromXML( terrainNode, "TerrainBendTuned" );
        CHECK_FALSE( tuned._enabled );
        CHECK( tuned._radius == Catch::Approx( 4.5f ) );
        CHECK( tuned._angleDegrees == Catch::Approx( 35.f ) );
        CHECK( tuned._fadeHeight == Catch::Approx( 9.f ) );

        boost::property_tree::ptree saved;
        SaveGrassBendToXML( tuned, saved );
        const GrassBendSettings reloaded = LoadGrassBendFromXML( saved, "TerrainBendReloaded" );
        CHECK( reloaded._enabled == tuned._enabled );
        CHECK( reloaded._radius == Catch::Approx( tuned._radius ) );
        CHECK( reloaded._angleDegrees == Catch::Approx( tuned._angleDegrees ) );
        CHECK( reloaded._fadeHeight == Catch::Approx( tuned._fadeHeight ) );

        terrainNode.put( "grassBendRadius", -1.f );
        terrainNode.put( "grassBendAngle", Config::Vegetation::GRASS_BEND_MAX_ANGLE_DEGREES + 1.f );
        terrainNode.put( "grassBendFadeHeight", 0.f );
        const GrassBendSettings invalid = LoadGrassBendFromXML( terrainNode, "TerrainBendInvalid" );
        CHECK( invalid._radius == Catch::Approx( defaults._radius ) );
        CHECK( invalid._angleDegrees == Catch::Approx( defaults._angleDegrees ) );
        CHECK( invalid._fadeHeight == Catch::Approx( defaults._fadeHeight ) );

        terrainNode.put( "grassBend", "yes" );
        terrainNode.put( "grassBendRadius", "2.5m" );
        const GrassBendSettings unparsed = LoadGrassBendFromXML( terrainNode, "TerrainBendUnparsed" );
        CHECK( unparsed._enabled == defaults._enabled );
        CHECK( unparsed._radius == Catch::Approx( defaults._radius ) );
    }

    TEST_CASE( "Terrain descriptor hashes include grass bend tuning", "[terrain][vegetation]" )
    {
        TerrainDescriptor first{};
        Init( first, "TerrainBendHash" );
        TerrainDescriptor second{};
        Init( second, "TerrainBendHash" );
        CHECK( GetHash( first ) == GetHash( second ) );

        second._grassBend._enabled = !first._grassBend._enabled;
        CHECK( GetHash( first ) != GetHash( second ) );

        second._grassBend = first._grassBend;
        second._grassBend._radius += 1.f;
        CHECK( GetHash( first ) != GetHash( second ) );
    }

    TEST_CASE( "Terrain descriptors carry grass bend tuning from the terrain node", "[terrain][vegetation][serialization][render_smoke]" )
    {
        platformInitRunListener::PlatformInit();
        boost::property_tree::ptree terrainNode;
        terrainNode.put( "descriptor", "main" );
        terrainNode.put( "waterCaustics", "terrain_water_caustics.jpg" );
        terrainNode.put( "grassBendRadius", 3.5f );

        TerrainDescriptor descriptor{};
        Init( descriptor, "TerrainBend" );
        REQUIRE( LoadFromXML( descriptor, terrainNode, "TerrainBend" ) );
        CHECK( descriptor._grassBend._enabled == Config::Vegetation::GRASS_BEND_ENABLED );
        CHECK( descriptor._grassBend._radius == Catch::Approx( 3.5f ) );

        boost::property_tree::ptree saved;
        SaveToXML( descriptor, saved );
        CHECK( saved.get<F32>( "grassBendRadius" ) == Catch::Approx( 3.5f ) );
        CHECK( saved.get<F32>( "grassBendAngle" ) == Catch::Approx( Config::Vegetation::GRASS_BEND_ANGLE_DEGREES ) );
    }

    TEST_CASE( "Terrain descriptors load every grass map layer in order", "[terrain][vegetation][render_smoke]" )
    {
        platformInitRunListener::PlatformInit();
        boost::property_tree::ptree terrainNode;
        terrainNode.put( "descriptor", "main" );
        terrainNode.put( "waterCaustics", "terrain_water_caustics.jpg" );

        TerrainDescriptor descriptor{};
        Init( descriptor, "TerrainTest" );
        REQUIRE( LoadFromXML( descriptor, terrainNode, "TerrainTest" ) );
        REQUIRE( descriptor._grassMaps.size() == 2u );
        CHECK( descriptor._grassMaps[0]._file == "alpha_maps_Alpha1.png" );
        CHECK( descriptor._grassMaps[0]._channelMask == 3u );
        CHECK( descriptor._grassMaps[1]._file == "alpha_maps_Alpha2.png" );
        CHECK( descriptor._grassMaps[1]._channelMask == 8u );
    }

    TEST_CASE( "Grass map parsing keeps its order, applies defaults and enforces the layer cap", "[terrain][vegetation]" )
    {
        const auto addGrassMap = []( boost::property_tree::ptree& node, const std::string& file, const I32 mask )
        {
            boost::property_tree::ptree& child = node.add( "grassMap", file );
            if ( mask >= 0 )
            {
                child.put( "<xmlattr>.channelMask", mask );
            }
        };

        TerrainDescriptor::GrassMaps maps;
        SECTION( "A single layer defaults to every channel" )
        {
            boost::property_tree::ptree node;
            addGrassMap( node, "only.png", -1 );
            REQUIRE( ParseGrassMaps( node, maps, "test" ) );
            REQUIRE( maps.size() == 1u );
            CHECK( maps[0]._file == "only.png" );
            CHECK( maps[0]._channelMask == 15u );
        }

        SECTION( "Layers up to the cap load in document order" )
        {
            boost::property_tree::ptree node;
            for ( U8 i = 0u; i < MAX_GRASS_MAP_LAYERS; ++i )
            {
                addGrassMap( node, Util::StringFormat( "map{}.png", i ).c_str(), i );
            }
            REQUIRE( ParseGrassMaps( node, maps, "test" ) );
            REQUIRE( maps.size() == MAX_GRASS_MAP_LAYERS );
            for ( U8 i = 0u; i < MAX_GRASS_MAP_LAYERS; ++i )
            {
                CHECK( maps[i]._file == Util::StringFormat( "map{}.png", i ).c_str() );
                CHECK( maps[i]._channelMask == i );
            }
        }

        SECTION( "One layer over the cap is rejected" )
        {
            boost::property_tree::ptree node;
            for ( U8 i = 0u; i <= MAX_GRASS_MAP_LAYERS; ++i )
            {
                addGrassMap( node, "map.png", 1 );
            }
            CHECK_FALSE( ParseGrassMaps( node, maps, "test" ) );
        }

        SECTION( "A descriptor without any layer is rejected" )
        {
            boost::property_tree::ptree node;
            node.put( "treeMap", "trees.png" );
            CHECK_FALSE( ParseGrassMaps( node, maps, "test" ) );
        }

        SECTION( "Empty file names and out of range masks are rejected" )
        {
            boost::property_tree::ptree emptyFile;
            addGrassMap( emptyFile, "", 3 );
            CHECK_FALSE( ParseGrassMaps( emptyFile, maps, "test" ) );

            boost::property_tree::ptree badMask;
            addGrassMap( badMask, "map.png", 16 );
            CHECK_FALSE( ParseGrassMaps( badMask, maps, "test" ) );

            boost::property_tree::ptree edgeMask;
            addGrassMap( edgeMask, "map.png", 15 );
            CHECK( ParseGrassMaps( edgeMask, maps, "test" ) );
        }
    }

    TEST_CASE( "Vegetation draw readiness and range belong to each chunk", "[vegetation][render_smoke]" )
    {
        std::array<VegetationChunkDrawState, 4> chunks{};
        chunks[1]._grassInstanceCount = 8u;
        chunks[2]._treeInstanceCount = 3u;
        chunks[3] = { 5u, 2u };

        CHECK_FALSE( chunks[0].hasInstances() );
        CHECK( chunks[1].hasInstances() );
        CHECK( chunks[2].hasInstances() );
        CHECK( chunks[3].hasInstances() );

        CHECK( chunks[1].requiredRenderRange( 100.f, 250.f ) == 100.f );
        CHECK( chunks[2].requiredRenderRange( 100.f, 250.f ) == 250.f );
        CHECK( chunks[3].requiredRenderRange( 300.f, 250.f ) == 300.f );

        chunks[1] = {};
        CHECK_FALSE( chunks[1].hasInstances() );
        CHECK( chunks[2].hasInstances() );
        CHECK( chunks[3].hasInstances() );
    }

    TEST_CASE( "Vegetation synchronization covers only the chunk's populated instances", "[vegetation][render_smoke]" )
    {
        const BufferRange<> first = VegetationBufferRange( 0u, 64u, 7u );
        const BufferRange<> next = VegetationBufferRange( 1u, 64u, 10u );
        const BufferRange<> distant = VegetationBufferRange( 100000u, 64u, 64u );

        CHECK( first._startOffset == 0u );
        CHECK( first._length == 7u * sizeof( VegetationData ) );
        CHECK( next._startOffset == 64u * sizeof( VegetationData ) );
        CHECK( next._length == 10u * sizeof( VegetationData ) );
        CHECK_FALSE( Overlaps( first, next ) );
        CHECK( distant._startOffset == size_t{ 100000u } * 64u * sizeof( VegetationData ) );
        CHECK( distant._length == 64u * sizeof( VegetationData ) );
    }

    TEST_CASE( "Tree culling bounds enclose vertices around the instance origin", "[vegetation][render_smoke]" )
    {
        const BoundingBox bounds{ float3{ -3.f, -4.f, -2.f }, float3{ 1.f, 2.f, 6.f } };
        CHECK( VegetationTreeCullRadius( bounds ) == Catch::Approx( std::sqrt( 61.f ) ) );
        CHECK( VegetationTreeCullRadius( BoundingBox{ float3{ -1.f }, float3{ 1.f } } ) == Catch::Approx( std::sqrt( 3.f ) ) );
    }

    TEST_CASE( "Vegetation chunk bounds hold every sphere the cull shader tests", "[vegetation][render_smoke]" )
    {
        // instanceCullVegetation.glsl: rotate_vertex_position
        const auto rotate = []( const float3& v, const float4& q )
        {
            const float3 axis{ q.x, q.y, q.z };
            return v + Cross( axis, Cross( axis, v ) + v * q.w ) * 2.f;
        };
        const auto holds = []( const BoundingBox& box, const float3& centre, const F32 radius )
        {
            constexpr F32 tolerance = 1e-3f;
            const float3 low = centre - float3{ radius - tolerance };
            const float3 high = centre + float3{ radius - tolerance };
            return low.x >= box._min.x && low.y >= box._min.y && low.z >= box._min.z &&
                   high.x <= box._max.x && high.y <= box._max.y && high.z <= box._max.z;
        };

        const float4 grassExtents{ 1.f, 1.f, 1.f, 1.9f };
        const F32 cullRadius = 12.f;
        const float2 wind{ 0.1f, 0.7f };

        std::array<VegetationData, 3> instances{};
        instances[0]._positionAndScale = float4{ 10.f, 2.f, -30.f, 0.6f };
        instances[1]._positionAndScale = float4{ -40.f, 15.f, 25.f, 1.25f };
        instances[2]._positionAndScale = float4{ 5.f, -3.f, 60.f, 2.f };
        instances[0]._orientationQuat = quatf( WORLD_X_AXIS, Angle::to_RADIANS( Angle::DEGREES_F( 30.f ) ) )._elements;
        instances[1]._orientationQuat = quatf( WORLD_Z_AXIS, Angle::to_RADIANS( Angle::DEGREES_F( -75.f ) ) )._elements;
        instances[2]._orientationQuat = quatf( WORLD_Y_AXIS, Angle::to_RADIANS( Angle::DEGREES_F( 140.f ) ) )._elements;

        VegetationInstanceBounds bounds;
        CHECK( bounds.empty() );
        for ( const VegetationData& instance : instances )
        {
            bounds.add( instance );
        }
        REQUIRE_FALSE( bounds.empty() );
        CHECK( bounds._maxScale == 2.f );

        const BoundingBox grassBox = bounds.padded( VegetationGrassReach( grassExtents, bounds._maxScale, wind.x, wind.y ) );
        const BoundingBox treeBox = bounds.padded( VegetationTreeReach( cullRadius, bounds._maxScale, wind.x, wind.y ) );
        for ( const VegetationData& instance : instances )
        {
            const float3 origin = instance._positionAndScale.xyz;
            const F32 scale = instance._positionAndScale.w;
            const float3 grassCentre = origin + rotate( float3{ 0.f, grassExtents.y * scale * 0.5f, 0.f }, instance._orientationQuat );
            CHECK( holds( grassBox, grassCentre, grassExtents.w * scale ) );

            const F32 treeRadius = cullRadius * scale;
            CHECK( holds( treeBox, origin, treeRadius + TREE_WIND_PADDING( treeRadius, wind.length() ) ) );
        }

        CHECK( VegetationGrassReach( grassExtents, 1.f, 0.5f, 0.9f ) > VegetationGrassReach( grassExtents, 1.f, wind.x, wind.y ) );
        CHECK( VegetationTreeReach( cullRadius, 1.f, 0.5f, 0.9f ) > VegetationTreeReach( cullRadius, 1.f, wind.x, wind.y ) );
    }
}
