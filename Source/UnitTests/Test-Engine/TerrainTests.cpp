// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "Environment/Terrain/Headers/Terrain.h"
#include "Environment/Terrain/Headers/TerrainDescriptor.h"
#include "Environment/Vegetation/Headers/Vegetation.h"
#include "Platform/File/Headers/FileManagement.h"
#include "UnitTests/Test-Engine/XMLTestHelpers.h"
#include "../../../assets/shaders/glsl/common/vegetationWind.cmn"
#include "../../../assets/shaders/glsl/common/terrainTessellation.cmn"

#include <sstream>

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

    TEST_CASE("Grass camera push settings round-trip and reject invalid values", "[vegetation][serialization]")
    {
        GrassCameraPushSettings settings{};
        settings._enabled = false;
        settings._radius = 2.5f;
        settings._bendAngle = 55.f;
        settings._height = 8.0f;
        settings._springFrequency = 3.f;
        settings._springDamping = 0.5f;

        XML::Document tree;
        settings.saveToXML( tree.root() );

        GrassCameraPushSettings loaded{};
        loaded.loadFromXML( tree.root() );
        CHECK_FALSE( loaded._enabled );
        CHECK( loaded._radius == Catch::Approx( settings._radius ) );
        CHECK( loaded._bendAngle == Catch::Approx( settings._bendAngle ) );
        CHECK( loaded._height == Catch::Approx( settings._height ) );
        CHECK( loaded._springFrequency == Catch::Approx( settings._springFrequency ) );
        CHECK( loaded._springDamping == Catch::Approx( settings._springDamping ) );

        UnitTests::PutXML( tree.root(), "vegetation.cameraPushRadius", -1.f );
        UnitTests::PutXML( tree.root(), "vegetation.cameraPushBendAngle", 170.f );
        UnitTests::PutXML( tree.root(), "vegetation.cameraPushSpringFrequency", 50.f );
        UnitTests::PutXML( tree.root(), "vegetation.cameraPushSpringDamping", 0.f );
        loaded.loadFromXML( tree.root() );
        CHECK( loaded._radius == Catch::Approx( 2.5f ) );
        CHECK( loaded._bendAngle == Catch::Approx( GrassCameraPushSettings::MAX_BEND_ANGLE ) );
        CHECK( loaded._springFrequency == Catch::Approx( GrassCameraPushSettings::MAX_SPRING_FREQUENCY ) );
        CHECK( loaded._springDamping == Catch::Approx( 0.5f ) );

        UnitTests::PutXML( tree.root(), "vegetation.cameraPushHeight", "tall" );
        loaded.loadFromXML( tree.root() );
        CHECK( loaded._height == Catch::Approx( settings._height ) );
        CHECK( ReadVegetationTuning( UnitTests::GetXML( tree.root(), "vegetation.cameraPushHeight" ), "cameraPushHeight", 3.f ) == Catch::Approx( 3.f ) );
        CHECK( ReadVegetationTuning( UnitTests::GetXML( tree.root(), "vegetation.missingKey" ), "missingKey", 3.f ) == Catch::Approx( 3.f ) );
        CHECK( ReadVegetationTuning( UnitTests::GetXML( tree.root(), "vegetation.cameraPushSpringDamping" ), "cameraPushSpringDamping", 3.f ) == Catch::Approx( 0.f ) );

        UnitTests::PutXML( tree.root(), "vegetation.cameraPushRadius", 0.01f );
        UnitTests::PutXML( tree.root(), "vegetation.cameraPushHeight", 0.1f );
        loaded.loadFromXML( tree.root() );
        CHECK( loaded._radius == Catch::Approx( GrassCameraPushSettings::MIN_RADIUS ) );
        CHECK( loaded._height == Catch::Approx( GrassCameraPushSettings::MIN_HEIGHT ) );
    }

    TEST_CASE( "Out-of-range vegetation tuning is clamped instead of failing the load", "[vegetation][serialization]" )
    {
        CHECK( ClampVegetationTuning( "frequency", 2.f, 1.f, 1.f, 3.5f, "test" ) == Catch::Approx( 2.f ) );
        CHECK( ClampVegetationTuning( "frequency", 4.f, 1.f, 1.f, 3.5f, "test" ) == Catch::Approx( 3.5f ) );
        CHECK( ClampVegetationTuning( "radius", -1.f, 1.75f, GrassCameraPushSettings::MIN_RADIUS, F32_MAX, "test" ) == Catch::Approx( GrassCameraPushSettings::MIN_RADIUS ) );
        CHECK( ClampVegetationTuning( "radius", std::numeric_limits<F32>::quiet_NaN(), 1.75f, GrassCameraPushSettings::MIN_RADIUS, F32_MAX, "test" ) == Catch::Approx( 1.75f ) );
    }

    TEST_CASE( "Saved terrain node vegetation settings survive until the vegetation exists", "[vegetation][serialization]" )
    {
        // What Terrain::saveToXML writes: descriptor keys plus Vegetation::saveSettingsToXML.
        GrassCameraPushSettings edited{};
        edited._radius = 3.f;
        edited._bendAngle = 40.f;
        edited._enabled = false;
        XML::Document nodeXML;
        UnitTests::PutXML( nodeXML.root(), "descriptor", "main" );
        UnitTests::PutXML( nodeXML.root(), "waterCaustics", "terrain_water_caustics.jpg" );
        edited.saveToXML( nodeXML.root() );

        // Terrain::loadFromXML keeps only the vegetation part; Terrain::createVegetation applies it over the
        // descriptor values before and after the vegetation is created.
        const XML::Document saved = VegetationSavedSettings( nodeXML.root() );
        CHECK_FALSE( saved.root().child( "descriptor" ).valid() );

        GrassCameraPushSettings fromDescriptor{};
        fromDescriptor.loadFromXML( saved.root() );
        CHECK_FALSE( fromDescriptor._enabled );
        CHECK( fromDescriptor._radius == Catch::Approx( 3.f ) );
        CHECK( fromDescriptor._bendAngle == Catch::Approx( 40.f ) );
        CHECK( fromDescriptor._springFrequency == Catch::Approx( GrassCameraPushSettings{}._springFrequency ) );

        // A node saved before the vegetation had settings keeps the descriptor values.
        XML::Document oldNodeXML;
        UnitTests::PutXML( oldNodeXML.root(), "descriptor", "main" );
        GrassCameraPushSettings untouched{};
        untouched._radius = 2.5f;
        untouched.loadFromXML( VegetationSavedSettings( oldNodeXML.root() ).root() );
        CHECK( untouched._radius == Catch::Approx( 2.5f ) );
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

    TEST_CASE( "Vegetation ranges instances from the main view except in the node preview", "[vegetation][shadow]" )
    {
        const float3 passEye{ 500.f, 300.f, -400.f };
        const float3 mainViewEye{ 10.f, 2.f, 20.f };

        for ( U8 stage = 0u; stage < to_base( RenderStage::COUNT ); ++stage )
        {
            CAPTURE( stage );
            const RenderStage renderStage = static_cast<RenderStage>(stage);
            const float3& expected = renderStage == RenderStage::NODE_PREVIEW ? passEye : mainViewEye;
            CHECK( &VegetationRangeEye( renderStage, passEye, mainViewEye ) == &expected );
        }
    }

    TEST_CASE( "Tree shadow cutoff skips far CSM cascades while preserving near cascades and non-CSM passes", "[vegetation][shadow]" )
    {
        const auto csmPass = []( const U8 cascade )
        {
            RenderStagePass stagePass{ RenderStage::SHADOW, RenderPassType::MAIN_PASS, 0u,
                                       static_cast<RenderStagePass::VariantType>(ShadowType::CSM) };
            stagePass._pass = static_cast<RenderStagePass::PassIndex>(cascade);
            return stagePass;
        };

        CHECK( TreeShadowEnabledForPass( csmPass( 0u ), 1u ) );
        CHECK( TreeShadowEnabledForPass( csmPass( 1u ), 1u ) );
        CHECK_FALSE( TreeShadowEnabledForPass( csmPass( 2u ), 1u ) );
        CHECK_FALSE( TreeShadowEnabledForPass( csmPass( 3u ), 1u ) );

        CHECK( TreeShadowEnabledForPass( csmPass( 0u ), 0u ) );
        CHECK_FALSE( TreeShadowEnabledForPass( csmPass( 1u ), 0u ) );

        CHECK( TreeShadowEnabledForPass( ShadowMap::WorldAOStagePass(), 0u ) );
        CHECK( TreeShadowEnabledForPass( RenderStagePass{ RenderStage::SHADOW, RenderPassType::MAIN_PASS, 0u,
                                                          static_cast<RenderStagePass::VariantType>(ShadowType::SINGLE) }, 0u ) );
        CHECK( TreeShadowEnabledForPass( RenderStagePass{ RenderStage::DISPLAY, RenderPassType::MAIN_PASS }, 0u ) );
        CHECK( TreeShadowEnabledForPass( RenderStagePass{ RenderStage::REFLECTION, RenderPassType::MAIN_PASS }, 0u ) );
        CHECK( TreeShadowEnabledForPass( RenderStagePass{ RenderStage::REFRACTION, RenderPassType::MAIN_PASS }, 0u ) );
    }

    TEST_CASE( "Vegetation visibility distances apply per-stage CSM and reflection/refraction budgets", "[vegetation][shadow][reflection]" )
    {
        const auto csmPass = []( const U8 cascade )
        {
            RenderStagePass stagePass{ RenderStage::SHADOW, RenderPassType::MAIN_PASS, 0u,
                                       static_cast<RenderStagePass::VariantType>(ShadowType::CSM) };
            stagePass._pass = static_cast<RenderStagePass::PassIndex>(cascade);
            return stagePass;
        };

        const RenderStagePass displayPass{ RenderStage::DISPLAY, RenderPassType::MAIN_PASS };
        const RenderStagePass reflectionPass{ RenderStage::REFLECTION, RenderPassType::MAIN_PASS, 0u,
                                              static_cast<RenderStagePass::VariantType>(ReflectorType::PLANAR) };
        const RenderStagePass cubeProbePass{ RenderStage::REFLECTION, RenderPassType::MAIN_PASS, 0u,
                                             static_cast<RenderStagePass::VariantType>(ReflectorType::CUBE) };
        const RenderStagePass refractionPass{ RenderStage::REFRACTION, RenderPassType::MAIN_PASS };
        const RenderStagePass spotShadowPass{ RenderStage::SHADOW, RenderPassType::MAIN_PASS, 0u,
                                              static_cast<RenderStagePass::VariantType>(ShadowType::SINGLE) };

        CHECK( VegetationEffectiveTreeDistance( displayPass, 250.f, 140.f, 1u, 90.f ) == Catch::Approx( 250.f ) );
        CHECK( VegetationEffectiveTreeDistance( csmPass( 0u ), 250.f, 140.f, 1u, 90.f ) == Catch::Approx( 140.f ) );
        CHECK( VegetationEffectiveTreeDistance( csmPass( 1u ), 250.f, 140.f, 1u, 90.f ) == Catch::Approx( 140.f ) );
        CHECK( VegetationEffectiveTreeDistance( csmPass( 2u ), 250.f, 140.f, 1u, 90.f ) == Catch::Approx( 0.f ) );
        CHECK( VegetationEffectiveTreeDistance( csmPass( 0u ), 100.f, 140.f, 1u, 90.f ) == Catch::Approx( 100.f ) );
        CHECK( VegetationEffectiveTreeDistance( csmPass( 0u ), 250.f, 0.f, 1u, 90.f ) == Catch::Approx( 250.f ) );
        CHECK( VegetationEffectiveTreeDistance( ShadowMap::WorldAOStagePass(), 250.f, 140.f, 1u, 90.f ) == Catch::Approx( 250.f ) );
        CHECK( VegetationEffectiveTreeDistance( spotShadowPass, 250.f, 140.f, 0u, 90.f ) == Catch::Approx( 250.f ) );
        CHECK( VegetationEffectiveTreeDistance( reflectionPass, 250.f, 140.f, 1u, 90.f ) == Catch::Approx( 90.f ) );
        CHECK( VegetationEffectiveTreeDistance( cubeProbePass, 250.f, 140.f, 1u, 90.f ) == Catch::Approx( 250.f ) );
        CHECK( VegetationEffectiveTreeDistance( refractionPass, 250.f, 140.f, 1u, 90.f ) == Catch::Approx( 90.f ) );
        CHECK( VegetationEffectiveTreeDistance( reflectionPass, 60.f, 140.f, 1u, 90.f ) == Catch::Approx( 60.f ) );
        CHECK( VegetationEffectiveTreeDistance( reflectionPass, 250.f, 140.f, 1u, 0.f ) == Catch::Approx( 250.f ) );
        CHECK( VegetationEffectiveTreeDistance( displayPass, 0.f, 140.f, 1u, 90.f ) == Catch::Approx( 0.f ) );

        CHECK( VegetationEffectiveGrassDistance( displayPass, 80.f, 30.f ) == Catch::Approx( 80.f ) );
        CHECK( VegetationEffectiveGrassDistance( csmPass( 0u ), 80.f, 30.f ) == Catch::Approx( 0.f ) );
        CHECK( VegetationEffectiveGrassDistance( reflectionPass, 80.f, 30.f ) == Catch::Approx( 30.f ) );
        CHECK( VegetationEffectiveGrassDistance( cubeProbePass, 80.f, 30.f ) == Catch::Approx( 80.f ) );
        CHECK( VegetationEffectiveGrassDistance( refractionPass, 80.f, 30.f ) == Catch::Approx( 30.f ) );
        CHECK( VegetationEffectiveGrassDistance( reflectionPass, 20.f, 30.f ) == Catch::Approx( 20.f ) );
        CHECK( VegetationEffectiveGrassDistance( reflectionPass, 80.f, 0.f ) == Catch::Approx( 80.f ) );
        CHECK( VegetationEffectiveGrassDistance( displayPass, 0.f, 30.f ) == Catch::Approx( 0.f ) );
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

    TEST_CASE( "Terrain altitude ranges keep equal endpoints and reject inverted values", "[terrain]" )
    {
        CHECK( TerrainAltitudeRangeIsValid( float2{ 0.f, 10.f } ) );
        CHECK( TerrainAltitudeRangeIsValid( float2{ 5.f, 5.f } ) );
        CHECK_FALSE( TerrainAltitudeRangeIsValid( float2{ 10.f, 0.f } ) );
        CHECK_FALSE( TerrainAltitudeRangeIsValid( float2{ std::numeric_limits<F32>::quiet_NaN(), 1.f } ) );
        CHECK_FALSE( TerrainAltitudeRangeIsValid( float2{ 0.f, std::numeric_limits<F32>::infinity() } ) );
    }

    TEST_CASE( "Terrain altitude attributes reject malformed present values and default only when absent", "[terrain]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        {
            XML::Document tree;
            float2 range{};
            REQUIRE( ReadTerrainAltitudeRange( tree.root(), range, "missing-attrs" ) );
            CHECK( range.x == Catch::Approx( 0.f ) );
            CHECK( range.y == Catch::Approx( 255.f ) );
        }
        {
            XML::Document tree;
            UnitTests::PutXML( tree.root(), "altitudeRange@min", "bogus" );
            UnitTests::PutXML( tree.root(), "altitudeRange@max", "100" );
            float2 range{ -1.f, -1.f };
            CHECK_FALSE( ReadTerrainAltitudeRange( tree.root(), range, "bogus-min" ) );
        }
        {
            XML::Document tree;
            UnitTests::PutXML( tree.root(), "altitudeRange@min", "12.5" );
            UnitTests::PutXML( tree.root(), "altitudeRange@max", "12.5" );
            float2 range{};
            REQUIRE( ReadTerrainAltitudeRange( tree.root(), range, "flat" ) );
            CHECK( range.x == Catch::Approx( 12.5f ) );
            CHECK( range.y == Catch::Approx( 12.5f ) );
            CHECK( TerrainAltitudeRangeIsValid( range ) );
        }
    }

    TEST_CASE( "Terrain RAW load keeps a complete sample prefix when trailing bytes are present", "[terrain]" )
    {
        constexpr I64 expectedBytes = 16;
        {
            std::stringstream exact;
            exact.write( "0123456789ABCDEF", expectedBytes );
            const TerrainRawSampleLoad loaded = ReadTerrainRawSamples( exact, expectedBytes );
            REQUIRE( loaded._bytes.size() == to_size( expectedBytes ) );
            CHECK( loaded._exactSize );
            CHECK( loaded._bytes.front() == static_cast<U8>( '0' ) );
            CHECK( loaded._bytes.back() == static_cast<U8>( 'F' ) );
        }
        {
            std::stringstream trailing;
            trailing.write( "0123456789ABCDEFX", expectedBytes + 1 );
            const TerrainRawSampleLoad loaded = ReadTerrainRawSamples( trailing, expectedBytes );
            REQUIRE( loaded._bytes.size() == to_size( expectedBytes ) );
            CHECK_FALSE( loaded._exactSize );
            CHECK( loaded._bytes.back() == static_cast<U8>( 'F' ) );
        }
        {
            std::stringstream shortFile;
            shortFile.write( "0123456789ABCDE", expectedBytes - 1 );
            const TerrainRawSampleLoad loaded = ReadTerrainRawSamples( shortFile, expectedBytes );
            // An odd-length file drops its half sample: 'E' would otherwise decode as a low byte with a zero high byte.
            REQUIRE( loaded._bytes.size() == to_size( expectedBytes ) );
            CHECK( loaded._bytes[expectedBytes - 3] == static_cast<U8>( 'D' ) );
            CHECK( loaded._bytes[expectedBytes - 2] == 0u );
            CHECK( loaded._bytes.back() == 0u );
            CHECK_FALSE( loaded._exactSize );
            CHECK( loaded._truncated );
        }
    }

    TEST_CASE( "Terrain loader keeps a short RAW prefix for CPU geometry but not for collision", "[terrain]" )
    {
        // 64x64 U16 samples missing the last two bytes: 4095 complete samples, the last one zero-filled.
        constexpr I64 expectedBytes = 64 * 64 * 2;
        std::string bytes( to_size( expectedBytes - 2 ), static_cast<char>( 0x7F ) );
        std::stringstream shortFile;
        shortFile.write( bytes.data(), expectedBytes - 2 );

        const TerrainCollisionRawUpdate loaded = LoadTerrainCollisionRaw( &shortFile, expectedBytes );
        REQUIRE( loaded._bytes.size() == to_size( expectedBytes ) );
        CHECK( loaded._bytes[to_size( expectedBytes - 3 )] == 0x7Fu );
        CHECK( loaded._bytes[to_size( expectedBytes - 2 )] == 0u );
        CHECK( loaded._bytes[to_size( expectedBytes - 1 )] == 0u );
        CHECK( loaded._truncated );
        CHECK_FALSE( loaded._hadTrailingBytes );
        CHECK_FALSE( loaded._collisionHeightDataValid );
    }

    TEST_CASE( "Terrain loader clears collision validity when a later RAW open fails", "[terrain]" )
    {
        constexpr I64 expectedBytes = 16;
        bool collisionHeightDataValid = false;
        vector<U8> raw;

        {
            std::stringstream exact;
            exact.write( "0123456789ABCDEF", expectedBytes );
            const TerrainCollisionRawUpdate loaded = LoadTerrainCollisionRaw( &exact, expectedBytes );
            raw = loaded._bytes;
            collisionHeightDataValid = loaded._collisionHeightDataValid;
            REQUIRE( collisionHeightDataValid );
            REQUIRE( raw.size() == to_size( expectedBytes ) );
        }

        // A reload whose RAW file is gone must not keep the previous true; loadResources assigns from this helper.
        {
            const TerrainCollisionRawUpdate loaded = LoadTerrainCollisionRaw( nullptr, expectedBytes );
            raw = loaded._bytes;
            collisionHeightDataValid = loaded._collisionHeightDataValid;
            CHECK_FALSE( collisionHeightDataValid );
            CHECK( raw.empty() );
            CHECK_FALSE( loaded._hadTrailingBytes );
        }
    }

    TEST_CASE( "Decoded terrain RAW samples keep the true edges under flipHeight", "[terrain]" )
    {
        constexpr U32 side = 64u;
        CHECK( TerrainDecodedRawSampleIndex( 63u, 0u, side, side, false ) == TER_COORD( 63u, 0u, side ) );
        CHECK( TerrainDecodedRawSampleIndex( 63u, 63u, side, side, false ) == TER_COORD( 63u, 63u, side ) );
        CHECK( TerrainDecodedRawSampleIndex( 0u, 63u, side, side, true ) == TER_COORD( 0u, 0u, side ) );
        CHECK( TerrainDecodedRawSampleIndex( 63u, 0u, side, side, true ) == TER_COORD( 63u, 63u, side ) );
        CHECK( TerrainDecodedRawSampleIndex( 62u, 1u, side, side, false ) == TER_COORD( 62u, 1u, side ) );
    }

    TEST_CASE( "Terrain descriptors load the vegetation billboard directory", "[terrain][render_smoke]" )
    {
        platformInitRunListener::PlatformInit();
        XML::Document terrainNode;
        UnitTests::PutXML( terrainNode.root(), "descriptor", "main" );
        UnitTests::PutXML( terrainNode.root(), "waterCaustics", "terrain_water_caustics.jpg" );

        TerrainDescriptor descriptor{};
        Init( descriptor, "TerrainTest" );
        REQUIRE( LoadFromXML( descriptor, terrainNode.root(), "TerrainTest" ) );
        CHECK( GetVariable( descriptor, "vegetationTextureLocation" ) == "assets/miscimages" );
        CHECK( GetVariable( descriptor, "grassBillboard1" ) == "billboardgrass0001.png" );
        CHECK( GetVariableF( descriptor, "grassCameraPush" ) == Catch::Approx( 1.0f ) );
        CHECK( GetVariableF( descriptor, "grassCameraPushRadius" ) == Catch::Approx( 1.75f ) );
        CHECK( GetVariableF( descriptor, "grassCameraPushBendAngle" ) == Catch::Approx( 70.0f ) );
        CHECK( GetVariableF( descriptor, "grassCameraPushHeight" ) == Catch::Approx( 4.0f ) );
        CHECK( GetVariableF( descriptor, "grassCameraPushSpringFrequency" ) == Catch::Approx( 2.0f ) );
        CHECK( GetVariableF( descriptor, "grassCameraPushSpringDamping" ) == Catch::Approx( 0.35f ) );
    }

    TEST_CASE( "Terrain descriptors read boolean vegetation switches", "[terrain][vegetation][render_smoke]" )
    {
        platformInitRunListener::PlatformInit();
        XML::Document terrainNode;
        UnitTests::PutXML( terrainNode.root(), "descriptor", "featuretests" );
        UnitTests::PutXML( terrainNode.root(), "waterCaustics", "terrain_water_caustics.jpg" );

        TerrainDescriptor descriptor{};
        Init( descriptor, "TerrainSwitchTest" );
        REQUIRE( LoadFromXML( descriptor, terrainNode.root(), "TerrainSwitchTest" ) );
        CHECK( GetVariableF( descriptor, "grassCameraPush" ) == Catch::Approx( 0.0f ) );
    }

    // Paths::initPaths builds lowercase terrain paths; a capitalised folder only loads on case-insensitive file systems.
    TEST_CASE( "Shipped terrain folders and vegetation locations use the engine's lowercase asset paths", "[terrain][render_smoke]" )
    {
        platformInitRunListener::PlatformInit();
        const std::filesystem::path terrainRoot = Paths::g_heightmapLocation.fileSystemPath();
        REQUIRE( pathExists( ResourcePath{ terrainRoot } ) );

        // A wrong-case folder only fails to load on case-sensitive file systems (Linux, CI). On case-insensitive ones
        // (Windows, default macOS) the on-disk name can also lag a case-only rename in git, so it proves nothing there.
        std::string upperRootName = terrainRoot.filename().string();
        std::transform( upperRootName.begin(), upperRootName.end(), upperRootName.begin(), []( const char c )
        {
            constexpr const char* upperAlphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
            return c >= 'a' && c <= 'z' ? upperAlphabet[c - 'a'] : c;
        } );
        const bool caseSensitiveFileSystem = !entryExists( ResourcePath{ terrainRoot.parent_path() / upperRootName } );

        vector<DirectoryEntry> entries;
        if ( caseSensitiveFileSystem )
        {
            REQUIRE( listDirectory( ResourcePath{ terrainRoot }, true, entries ) == FileError::NONE );
        }
        for ( const DirectoryEntry& entry : entries )
        {
            if ( entry._type != FileSystemEntryType::DIRECTORY )
            {
                continue;
            }

            const std::string folderName = entry._path.fileSystemPath().filename().string();
            const bool lowercase = std::none_of( folderName.cbegin(), folderName.cend(), []( const char c )
            {
                return c >= 'A' && c <= 'Z';
            } );
            INFO( ( terrainRoot / entry._path.fileSystemPath() ).string() );
            CHECK( lowercase );
        }

        size_t descriptorCount = 0u;
        entries.clear();
        REQUIRE( listDirectory( ResourcePath{ terrainRoot }, false, entries ) == FileError::NONE );
        for ( const DirectoryEntry& entry : entries )
        {
            const std::filesystem::path entryPath = terrainRoot / entry._path.fileSystemPath();
            if ( entry._type != FileSystemEntryType::DIRECTORY || !entryExists( ResourcePath{ entryPath / "descriptor.xml" } ) )
            {
                continue;
            }

            const std::string folderName = entry._path.fileSystemPath().string();
            INFO( entryPath.string() );

            XML::Document terrainNode;
            UnitTests::PutXML( terrainNode.root(), "descriptor", folderName.c_str() );
            UnitTests::PutXML( terrainNode.root(), "waterCaustics", "terrain_water_caustics.jpg" );

            TerrainDescriptor descriptor{};
            Init( descriptor, "TerrainCasingTest" );
            REQUIRE( LoadFromXML( descriptor, terrainNode.root(), "TerrainCasingTest" ) );
            const string vegetationLocation = GetVariable( descriptor, "vegetationTextureLocation" );
            const bool vegetationLocationLowercase = std::none_of( vegetationLocation.cbegin(), vegetationLocation.cend(), []( const char c )
            {
                return c >= 'A' && c <= 'Z';
            } );
            INFO( vegetationLocation.c_str() );
            CHECK( vegetationLocationLowercase );
            ++descriptorCount;
        }

        CHECK( descriptorCount > 0u );
    }

    TEST_CASE( "Terrain descriptors round-trip underwater blend tuning", "[terrain][render_smoke]" )
    {
        platformInitRunListener::PlatformInit();
        XML::Document terrainNode;
        UnitTests::PutXML( terrainNode.root(), "descriptor", "main" );
        UnitTests::PutXML( terrainNode.root(), "waterCaustics", "terrain_water_caustics.jpg" );

        TerrainDescriptor defaults{};
        Init( defaults, "TerrainUnderwaterDefaults" );
        REQUIRE( LoadFromXML( defaults, terrainNode.root(), "TerrainUnderwaterDefaults" ) );
        CHECK( GetVariableF( defaults, "underwaterShorelineWidth" ) == Catch::Approx( 0.75f ) );
        CHECK( GetVariableF( defaults, "underwaterShallowFade" ) == Catch::Approx( 20.0f ) );

        UnitTests::PutXML( terrainNode.root(), "underwaterShorelineWidth", 1.25f );
        UnitTests::PutXML( terrainNode.root(), "underwaterShallowFade", 12.0f );
        UnitTests::PutXML( terrainNode.root(), "underwaterTileScale", 80.0f );

        TerrainDescriptor tuned{};
        Init( tuned, "TerrainUnderwaterTuned" );
        REQUIRE( LoadFromXML( tuned, terrainNode.root(), "TerrainUnderwaterTuned" ) );
        CHECK( GetVariableF( tuned, "underwaterShorelineWidth" ) == Catch::Approx( 1.25f ) );
        CHECK( GetVariableF( tuned, "underwaterShallowFade" ) == Catch::Approx( 12.0f ) );
        CHECK( GetVariableF( tuned, "underwaterTileScale" ) == Catch::Approx( 80.0f ) );

        XML::Document saved;
        SaveToXML( tuned, saved.root() );
        CHECK( UnitTests::GetXML<F32>( saved.root(), "underwaterShorelineWidth" ) == Catch::Approx( 1.25f ) );
        CHECK( UnitTests::GetXML<F32>( saved.root(), "underwaterShallowFade" ) == Catch::Approx( 12.0f ) );
        CHECK( UnitTests::GetXML<F32>( saved.root(), "underwaterTileScale" ) == Catch::Approx( 80.0f ) );
    }

    TEST_CASE( "Terrain descriptors load every grass map layer in order", "[terrain][vegetation][render_smoke]" )
    {
        platformInitRunListener::PlatformInit();
        XML::Document terrainNode;
        UnitTests::PutXML( terrainNode.root(), "descriptor", "main" );
        UnitTests::PutXML( terrainNode.root(), "waterCaustics", "terrain_water_caustics.jpg" );

        TerrainDescriptor descriptor{};
        Init( descriptor, "TerrainTest" );
        REQUIRE( LoadFromXML( descriptor, terrainNode.root(), "TerrainTest" ) );
        REQUIRE( descriptor._grassMaps.size() == 2u );
        CHECK( descriptor._grassMaps[0]._file == "alpha_maps_Alpha1.png" );
        CHECK( descriptor._grassMaps[0]._channelMask == 3u );
        CHECK( descriptor._grassMaps[1]._file == "alpha_maps_Alpha2.png" );
        CHECK( descriptor._grassMaps[1]._channelMask == 8u );
    }

    TEST_CASE( "Grass map parsing keeps its order, applies defaults and enforces the layer cap", "[terrain][vegetation]" )
    {
        const auto addGrassMap = []( const XML::Node& node, const std::string& file, const I32 mask )
        {
            const XML::Node child = node.appendChild( "grassMap" );
            child.setText( file );
            if ( mask >= 0 )
            {
                child.setAttribute( "channelMask", mask );
            }
        };

        TerrainDescriptor::GrassMaps maps;
        SECTION( "A single layer defaults to every channel" )
        {
            XML::Document node;
            addGrassMap( node.root(), "only.png", -1 );
            REQUIRE( ParseGrassMaps( node.root(), maps, "test" ) );
            REQUIRE( maps.size() == 1u );
            CHECK( maps[0]._file == "only.png" );
            CHECK( maps[0]._channelMask == 15u );
        }

        SECTION( "Layers up to the cap load in document order" )
        {
            XML::Document node;
            for ( U8 i = 0u; i < MAX_GRASS_MAP_LAYERS; ++i )
            {
                addGrassMap( node.root(), Util::StringFormat( "map{}.png", i ).c_str(), i );
            }
            REQUIRE( ParseGrassMaps( node.root(), maps, "test" ) );
            REQUIRE( maps.size() == MAX_GRASS_MAP_LAYERS );
            for ( U8 i = 0u; i < MAX_GRASS_MAP_LAYERS; ++i )
            {
                CHECK( maps[i]._file == Util::StringFormat( "map{}.png", i ).c_str() );
                CHECK( maps[i]._channelMask == i );
            }
        }

        SECTION( "One layer over the cap is rejected" )
        {
            XML::Document node;
            for ( U8 i = 0u; i <= MAX_GRASS_MAP_LAYERS; ++i )
            {
                addGrassMap( node.root(), "map.png", 1 );
            }
            CHECK_FALSE( ParseGrassMaps( node.root(), maps, "test" ) );
        }

        SECTION( "A descriptor without any layer is rejected" )
        {
            XML::Document node;
            UnitTests::PutXML( node.root(), "treeMap", "trees.png" );
            CHECK_FALSE( ParseGrassMaps( node.root(), maps, "test" ) );
        }

        SECTION( "Empty file names and out of range masks are rejected" )
        {
            XML::Document emptyFile;
            addGrassMap( emptyFile.root(), "", 3 );
            CHECK_FALSE( ParseGrassMaps( emptyFile.root(), maps, "test" ) );

            XML::Document badMask;
            addGrassMap( badMask.root(), "map.png", 16 );
            CHECK_FALSE( ParseGrassMaps( badMask.root(), maps, "test" ) );

            XML::Document edgeMask;
            addGrassMap( edgeMask.root(), "map.png", 15 );
            CHECK( ParseGrassMaps( edgeMask.root(), maps, "test" ) );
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

        const F32 cameraPushFactor = VegetationGrassCameraPushFactor( 70.f );
        CHECK( cameraPushFactor == Catch::Approx( 2.f * std::sqrt( 2.f ) * std::sin( 35.f * to_F32( M_PI ) / 180.f ) ) );
        CHECK( VegetationGrassCameraPushFactor( -10.f ) == 0.f );
        const BoundingBox grassBox = bounds.padded( VegetationGrassReach( grassExtents, bounds._maxScale, wind.x, wind.y, cameraPushFactor ) );
        const BoundingBox treeBox = bounds.padded( VegetationTreeReach( cullRadius, bounds._maxScale, wind.x, wind.y ) );
        for ( const VegetationData& instance : instances )
        {
            const float3 origin = instance._positionAndScale.xyz;
            const F32 scale = instance._positionAndScale.w;
            const float3 grassCentre = origin + rotate( float3{ 0.f, grassExtents.y * scale * 0.5f, 0.f }, instance._orientationQuat );
            // The cull sphere, grown by how far a blade bent about its root can move. Matches instanceCullVegetation.glsl.
            CHECK( holds( grassBox, grassCentre, grassExtents.w * scale + (grassExtents.w + grassExtents.y * 0.5f) * scale * cameraPushFactor ) );

            const F32 treeRadius = cullRadius * scale;
            CHECK( holds( treeBox, origin, treeRadius + TREE_WIND_PADDING( treeRadius, wind.length() ) ) );
        }

        CHECK( VegetationGrassReach( grassExtents, 1.f, 0.5f, 0.9f ) > VegetationGrassReach( grassExtents, 1.f, wind.x, wind.y ) );
        CHECK( VegetationTreeReach( cullRadius, 1.f, 0.5f, 0.9f ) > VegetationTreeReach( cullRadius, 1.f, wind.x, wind.y ) );
    }
}
