// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "Environment/Terrain/Headers/Terrain.h"
#include "Environment/Terrain/Headers/TerrainDescriptor.h"
#include "Environment/Vegetation/Headers/Vegetation.h"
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

    TEST_CASE("Grass sway turns blade tips no further than the culling reach allows", "[vegetation][wind]")
    {
        using std::sin;
        using std::min;
        // Separate bends are padded for one at a time, which holds because the reach is concave in the turn
        CHECK(GRASS_BEND_REACH(0.f) == 0.f);
        for (const F32 a : {0.1f, 0.5f, 1.f, 1.5f})
        {
            for (const F32 b : {0.2f, 0.7f, 1.4f})
            {
                CHECK(GRASS_BEND_REACH(a + b) <= GRASS_BEND_REACH(a) + GRASS_BEND_REACH(b) + 1e-5f);
                CHECK(GRASS_BEND_REACH(a + b) >= GRASS_BEND_REACH(a));
            }
        }

        // Each card sways at GRASS_WIND_CARD_MIN_STRENGTH to full strength, never past the turn sampled below
        STATIC_REQUIRE(GRASS_WIND_CARD_MIN_STRENGTH > 0.f && GRASS_WIND_CARD_MIN_STRENGTH <= 1.f);
        // Up the blade, the wind's share of the turn never passes the full share it reaches at the tip
        for (U8 step = 0u; step <= 16u; ++step)
        {
            const F32 fraction = to_F32(step) / 16.f;
            CHECK(GRASS_WIND_STEADY_PROFILE(fraction) >= 0.f);
            CHECK(GRASS_WIND_STEADY_PROFILE(fraction) <= 1.f + 1e-6f);
            CHECK(GRASS_WIND_FLUTTER_PROFILE(fraction) >= 0.f);
            CHECK(GRASS_WIND_FLUTTER_PROFILE(fraction) <= 1.f + 1e-6f);
        }

        const float4 grassExtents{1.f, 1.f, 1.f, 1.6f};
        for (const float2 wind : {float2{0.1f, 0.7f}, float2{1.f, -1.f}, float2{0.f, 1.f}, float2{0.f, 0.f}})
        {
            const F32 windTurn = MaxWindSway(wind, [](const float2& w, const float2& crossWind, const F32 gustPhase, const F32 flutterPhase)
            {
                return (w * GRASS_WIND_ALONG(gustPhase, flutterPhase) + crossWind * GRASS_WIND_ACROSS(gustPhase)) * GRASS_WIND_TURN;
            });
            CHECK(windTurn + GRASS_VIEW_LEAN_TURN <= GRASS_SWAY_MAX_TURN(wind.length()) + 1e-5f);

            const F32 swayFactor = VegetationGrassSwayFactor(wind.x, wind.y);
            CHECK(swayFactor == Catch::Approx(GRASS_BEND_REACH(GRASS_SWAY_MAX_TURN(wind.length()))));
            for (const F32 scale : {0.25f, 1.f, 3.f})
            {
                CHECK(VegetationGrassReach(grassExtents, scale, wind.x, wind.y) >= grassExtents.w * scale * (1.f + swayFactor));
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
        CHECK(state.update(0u, 16667u, wind, true));
        CHECK_FALSE(state.update(0u, 16667u, wind, true));
        CHECK(state.update(1u, 16667u, wind, true));
        CHECK_FALSE(state.update(2u, 0u, wind, true));
        CHECK(state.update(3u, 16667u, float3{0.f}, true));
        CHECK_FALSE(state.update(4u, 16667u, float3{0.f}, true));
        CHECK(state.update(5u, 0u, float3{0.3f, 0.5f, 0.f}, true));
        CHECK_FALSE(state.update(6u, 16667u, float3{0.3f, 0.5f, 0.f}, true));
    }

    TEST_CASE("Switching tree wind animation redraws cached shadows once, even while paused", "[vegetation][wind][shadow]")
    {
        VegetationWindState state;
        const float3 wind{0.1f, 0.7f, 2.f};
        CHECK(state.update(0u, 16667u, wind, true));
        CHECK_FALSE(state.update(1u, 0u, wind, true));
        // Paused and switched off: the cached cascades still hold the last swaying pose.
        CHECK(state.update(2u, 0u, wind, false));
        CHECK_FALSE(state.update(3u, 0u, wind, false));
        // Neither a blowing nor a changing wind redraws anything while the animation is off.
        CHECK_FALSE(state.update(4u, 16667u, wind, false));
        CHECK_FALSE(state.update(5u, 16667u, float3{0.4f, 0.2f, 3.f}, false));
        CHECK(state.update(6u, 0u, wind, true));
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

        for ( U8 windMax = 0u; windMax < Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT; ++windMax )
        {
            CAPTURE( windMax );
            CHECK( TreeWindAnimatedInPass( RenderStagePass{ RenderStage::DISPLAY, RenderPassType::PRE_PASS }, windMax ) );
            CHECK( TreeWindAnimatedInPass( RenderStagePass{ RenderStage::DISPLAY, RenderPassType::MAIN_PASS }, windMax ) );
            CHECK( TreeWindAnimatedInPass( RenderStagePass{ RenderStage::REFLECTION, RenderPassType::MAIN_PASS }, windMax ) );
            CHECK( TreeWindAnimatedInPass( shadowPass( ShadowType::SINGLE, 2u, 0u ), windMax ) );
            CHECK( TreeWindAnimatedInPass( shadowPass( ShadowType::CUBEMAP, 1u, 5u ), windMax ) );
            CHECK_FALSE( TreeWindAnimatedInPass( ShadowMap::WorldAOStagePass(), windMax ) );
            for ( U8 cascade = 0u; cascade < Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT; ++cascade )
            {
                CAPTURE( cascade );
                CHECK( TreeWindAnimatedInPass( shadowPass( ShadowType::CSM, 1u, cascade ), windMax ) == (cascade <= windMax) );
            }
        }

        CHECK( TREE_WIND_ENABLED( 1.f ) );
        CHECK_FALSE( TREE_WIND_ENABLED( 0.f ) );
    }

    TEST_CASE("Every cascade that draws swaying trees is refreshed each frame, and no other", "[vegetation][wind][shadow]")
    {
        for ( U8 windMax = 0u; windMax < Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT; ++windMax )
        {
            for ( U8 treeMax = 0u; treeMax < Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT; ++treeMax )
            {
                const U32 refreshed = TreeWindCascadeMask( windMax, treeMax );
                for ( U8 cascade = 0u; cascade < Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT; ++cascade )
                {
                    CAPTURE( windMax, treeMax, cascade );
                    RenderStagePass stagePass{ RenderStage::SHADOW, RenderPassType::COUNT, 0u,
                                               static_cast<RenderStagePass::VariantType>(ShadowType::CSM) };
                    stagePass._pass = static_cast<RenderStagePass::PassIndex>(cascade);
                    const bool swayingTrees = TreeWindAnimatedInPass( stagePass, windMax ) && TreeShadowEnabledForPass( stagePass, treeMax );
                    CHECK( ((refreshed >> cascade) & 1u) == (swayingTrees ? 1u : 0u) );
                }
            }
        }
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
    }

    TEST_CASE( "Terrain shadow casters tessellate like the visible surface", "[terrain][shadow]" )
    {
        // Coverage guard: a new render stage must choose whose eye its terrain tessellation follows.
        for ( U8 stage = 0u; stage < to_base( RenderStage::COUNT ); ++stage )
        {
            const RenderStage renderStage = static_cast<RenderStage>( stage );
            CAPTURE( stage );
            switch ( renderStage )
            {
                case RenderStage::DISPLAY:
                case RenderStage::SHADOW:
                    CHECK( TerrainTessFromPlayerEye( renderStage ) );
                    break;
                case RenderStage::REFLECTION:
                case RenderStage::REFRACTION:
                case RenderStage::NODE_PREVIEW:
                    CHECK_FALSE( TerrainTessFromPlayerEye( renderStage ) );
                    break;
                case RenderStage::COUNT:
                    FAIL( "COUNT is not a render stage" );
                    break;
            }
        }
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

    TEST_CASE( "Terrain descriptors round-trip underwater blend tuning", "[terrain][render_smoke]" )
    {
        platformInitRunListener::PlatformInit();
        XML::Document terrainNode;
        UnitTests::PutXML( terrainNode.root(), "descriptor", "main" );
        UnitTests::PutXML( terrainNode.root(), "waterCaustics", "terrain_water_caustics.jpg" );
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

    TEST_CASE( "Grass billboard lists keep a surface map list only when every billboard names its map", "[terrain][vegetation]" )
    {
        TerrainDescriptor descriptor;
        Init( descriptor, "GrassBillboardLists" );
        AddVariable( descriptor, "grassBillboard1", "a.png" );
        AddVariable( descriptor, "grassBillboard3", "c.png" );
        AddVariable( descriptor, "grassNormal1", "a_n.png" );
        AddVariable( descriptor, "grassORM1", "a_orm.png" );
        // An absent billboard's maps are ignored rather than shifting the layers
        AddVariable( descriptor, "grassNormal2", "b_n.png" );

        SECTION( "Every present billboard names both maps" )
        {
            AddVariable( descriptor, "grassNormal3", "c_n.png" );
            AddVariable( descriptor, "grassORM3", "c_orm.png" );
            const GrassBillboardLists lists = BuildGrassBillboardLists( descriptor );
            CHECK( lists._albedo == "a.png,c.png" );
            CHECK( lists._normals == "a_n.png,c_n.png" );
            CHECK( lists._orm == "a_orm.png,c_orm.png" );
        }

        SECTION( "A map that one billboard lacks is dropped for every billboard" )
        {
            AddVariable( descriptor, "grassNormal3", "c_n.png" );
            const GrassBillboardLists lists = BuildGrassBillboardLists( descriptor );
            CHECK( lists._albedo == "a.png,c.png" );
            CHECK( lists._normals == "a_n.png,c_n.png" );
            CHECK( lists._orm.empty() );
        }

        SECTION( "Billboards without maps keep only the albedo list" )
        {
            TerrainDescriptor plain;
            Init( plain, "GrassBillboardListsPlain" );
            AddVariable( plain, "grassBillboard2", "b.png" );
            const GrassBillboardLists lists = BuildGrassBillboardLists( plain );
            CHECK( lists._albedo == "b.png" );
            CHECK( lists._normals.empty() );
            CHECK( lists._orm.empty() );
        }
    }

    TEST_CASE( "Grass clutter parsing keeps its order, clamps tuning and enforces the card cap", "[terrain][vegetation]" )
    {
        const auto addClutter = []( const XML::Node& node, const std::string& file )
        {
            const XML::Node child = node.appendChild( "grassClutter" );
            child.setText( file );
            return child;
        };

        TerrainDescriptor::GrassClutter clutter;
        SECTION( "A descriptor without clutter parses to an empty list" )
        {
            XML::Document node;
            UnitTests::PutXML( node.root(), "treeMap", "trees.png" );
            clutter.emplace_back();
            REQUIRE( ParseGrassClutter( node.root(), clutter, "test" ) );
            CHECK( clutter.empty() );
        }

        SECTION( "A card without attributes takes no placements and bends like grass" )
        {
            XML::Document node;
            addClutter( node.root(), "flowers.png" );
            REQUIRE( ParseGrassClutter( node.root(), clutter, "test" ) );
            REQUIRE( clutter.size() == 1u );
            CHECK( clutter[0]._albedo == "flowers.png" );
            CHECK( clutter[0]._normal.empty() );
            CHECK( clutter[0]._orm.empty() );
            CHECK( clutter[0]._share == 0.f );
            CHECK( clutter[0]._scale == 1.f );
            CHECK( clutter[0]._bend == 1.f );
            CHECK( clutter[0]._patchSize == 0.f );
        }

        SECTION( "Cards up to the cap load in document order with their attributes" )
        {
            XML::Document node;
            for ( U8 i = 0u; i < MAX_GRASS_CLUTTER_CARDS; ++i )
            {
                const XML::Node child = addClutter( node.root(), Util::StringFormat( "card{}.png", i ).c_str() );
                child.setAttribute( "share", 0.01f * to_F32( i + 1u ) );
                child.setAttribute( "scale", 0.5f );
                child.setAttribute( "bend", 0.25f );
                child.setAttribute( "patchSize", 12.f );
                child.setAttribute( "normal", "n.png" );
                child.setAttribute( "orm", "orm.png" );
            }
            REQUIRE( ParseGrassClutter( node.root(), clutter, "test" ) );
            REQUIRE( clutter.size() == MAX_GRASS_CLUTTER_CARDS );
            for ( U8 i = 0u; i < MAX_GRASS_CLUTTER_CARDS; ++i )
            {
                CHECK( clutter[i]._albedo == Util::StringFormat( "card{}.png", i ).c_str() );
                CHECK( clutter[i]._normal == "n.png" );
                CHECK( clutter[i]._orm == "orm.png" );
                CHECK( clutter[i]._share == Catch::Approx( 0.01f * to_F32( i + 1u ) ) );
                CHECK( clutter[i]._scale == Catch::Approx( 0.5f ) );
                CHECK( clutter[i]._bend == Catch::Approx( 0.25f ) );
                CHECK( clutter[i]._patchSize == Catch::Approx( 12.f ) );
            }
        }

        SECTION( "One card over the cap and a card without an image are rejected" )
        {
            XML::Document tooMany;
            for ( U8 i = 0u; i <= MAX_GRASS_CLUTTER_CARDS; ++i )
            {
                addClutter( tooMany.root(), "card.png" );
            }
            CHECK_FALSE( ParseGrassClutter( tooMany.root(), clutter, "test" ) );

            XML::Document emptyFile;
            addClutter( emptyFile.root(), "" );
            CHECK_FALSE( ParseGrassClutter( emptyFile.root(), clutter, "test" ) );
        }

        SECTION( "Out-of-range tuning is clamped instead of failing the load" )
        {
            XML::Document node;
            const XML::Node child = addClutter( node.root(), "card.png" );
            child.setAttribute( "share", -0.5f );
            child.setAttribute( "scale", 0.f );
            child.setAttribute( "bend", 3.f );
            child.setAttribute( "patchSize", -4.f );
            REQUIRE( ParseGrassClutter( node.root(), clutter, "test" ) );
            REQUIRE( clutter.size() == 1u );
            CHECK( clutter[0]._share == 0.f );
            CHECK( clutter[0]._scale == Catch::Approx( GrassClutterEntry::MIN_SCALE ) );
            CHECK( clutter[0]._bend == 1.f );
            CHECK( clutter[0]._patchSize == 0.f );
        }

        SECTION( "Shares that add up to more than every placement are scaled down together" )
        {
            XML::Document node;
            addClutter( node.root(), "a.png" ).setAttribute( "share", 0.9f );
            addClutter( node.root(), "b.png" ).setAttribute( "share", 0.3f );
            REQUIRE( ParseGrassClutter( node.root(), clutter, "test" ) );
            REQUIRE( clutter.size() == 2u );
            CHECK( clutter[0]._share == Catch::Approx( 0.75f ) );
            CHECK( clutter[1]._share == Catch::Approx( 0.25f ) );
        }
    }

    TEST_CASE( "Grass billboard lists place the clutter cards after the grass billboards", "[terrain][vegetation]" )
    {
        TerrainDescriptor descriptor;
        Init( descriptor, "GrassClutterLists" );
        AddVariable( descriptor, "grassBillboard1", "a.png" );
        AddVariable( descriptor, "grassBillboard4", "d.png" );
        AddVariable( descriptor, "grassNormal1", "a_n.png" );
        AddVariable( descriptor, "grassNormal4", "d_n.png" );
        AddVariable( descriptor, "grassORM1", "a_orm.png" );
        AddVariable( descriptor, "grassORM4", "d_orm.png" );

        SECTION( "Without clutter the first clutter layer is the number of grass billboards" )
        {
            const GrassBillboardLists lists = BuildGrassBillboardLists( descriptor );
            CHECK( lists._albedo == "a.png,d.png" );
            CHECK( lists._clutterFirstLayer == 2u );
        }

        SECTION( "Cards follow the billboards in every list" )
        {
            descriptor._grassClutter.push_back( GrassClutterEntry{ ._albedo = "f.png", ._normal = "f_n.png", ._orm = "f_orm.png" } );
            descriptor._grassClutter.push_back( GrassClutterEntry{ ._albedo = "w.png", ._normal = "w_n.png", ._orm = "w_orm.png" } );
            const GrassBillboardLists lists = BuildGrassBillboardLists( descriptor );
            CHECK( lists._albedo == "a.png,d.png,f.png,w.png" );
            CHECK( lists._normals == "a_n.png,d_n.png,f_n.png,w_n.png" );
            CHECK( lists._orm == "a_orm.png,d_orm.png,f_orm.png,w_orm.png" );
            CHECK( lists._clutterFirstLayer == 2u );
            CHECK( lists._clutterCount == 2u );
        }

        SECTION( "A map that one card lacks is dropped for every billboard and card" )
        {
            descriptor._grassClutter.push_back( GrassClutterEntry{ ._albedo = "f.png", ._normal = "f_n.png" } );
            const GrassBillboardLists lists = BuildGrassBillboardLists( descriptor );
            CHECK( lists._albedo == "a.png,d.png,f.png" );
            CHECK( lists._normals == "a_n.png,d_n.png,f_n.png" );
            CHECK( lists._orm.empty() );
        }

        SECTION( "Clutter without a grass billboard is left out" )
        {
            TerrainDescriptor clutterOnly;
            Init( clutterOnly, "GrassClutterOnly" );
            clutterOnly._grassClutter.push_back( GrassClutterEntry{ ._albedo = "f.png" } );
            const GrassBillboardLists lists = BuildGrassBillboardLists( clutterOnly );
            CHECK( lists._albedo.empty() );
            CHECK( lists._clutterCount == 0u );
        }

        SECTION( "A full set of billboards and cards fills every layer of the arrays" )
        {
            AddVariable( descriptor, "grassBillboard2", "b.png" );
            AddVariable( descriptor, "grassBillboard3", "c.png" );
            for ( U8 i = 0u; i < MAX_GRASS_CLUTTER_CARDS; ++i )
            {
                descriptor._grassClutter.push_back( GrassClutterEntry{ ._albedo = "card.png" } );
            }
            const GrassBillboardLists lists = BuildGrassBillboardLists( descriptor );
            CHECK( lists._clutterFirstLayer == MAX_GRASS_BILLBOARDS );
            CHECK( std::count( lists._albedo.begin(), lists._albedo.end(), ',' ) + 1 == MAX_GRASS_BILLBOARD_LAYERS );
        }
    }

    TEST_CASE( "Grass clutter takes its share of the placements and leaves the rest to the grass", "[vegetation]" )
    {
        const std::array<F32, 3u> shares{ 0.1f, 0.f, 0.2f };

        SECTION( "Each card takes a slice of the roll as wide as its share, in order" )
        {
            CHECK( GrassClutterPick( shares, 0.f ) == 0u );
            CHECK( GrassClutterPick( shares, 0.099f ) == 0u );
            CHECK( GrassClutterPick( shares, 0.1f ) == 2u );
            CHECK( GrassClutterPick( shares, 0.299f ) == 2u );
        }

        SECTION( "Rolls past every share stay grass" )
        {
            CHECK( GrassClutterPick( shares, 0.31f ) == shares.size() );
            CHECK( GrassClutterPick( shares, 0.999f ) == shares.size() );
            CHECK( GrassClutterPick( {}, 0.f ) == 0u );
        }

        SECTION( "A card without a share or with a negative one is never picked" )
        {
            const std::array<F32, 2u> none{ 0.f, -1.f };
            for ( U32 i = 0u; i < 100u; ++i )
            {
                CHECK( GrassClutterPick( none, to_F32( i ) / 100.f ) == none.size() );
            }
        }

        SECTION( "The picks match the shares over an even spread of rolls" )
        {
            std::array<U32, 4u> counts{};
            constexpr U32 ROLL_COUNT = 10000u;
            for ( U32 i = 0u; i < ROLL_COUNT; ++i )
            {
                ++counts[GrassClutterPick( shares, (to_F32( i ) + 0.5f) / ROLL_COUNT )];
            }
            CHECK( counts[0] == 1000u );
            CHECK( counts[1] == 0u );
            CHECK( counts[2] == 2000u );
            CHECK( counts[3] == 7000u );
        }
    }

    TEST_CASE( "Grass clutter patches thin a card out between them without ever raising its share", "[vegetation]" )
    {
        SECTION( "Without a patch size the card keeps its whole share everywhere" )
        {
            CHECK( GrassClutterPatchDensity( float2{ 12.5f, -340.f }, 0.f, 0u ) == 1.f );
            CHECK( GrassClutterPatchDensity( float2{ 0.f, 0.f }, -1.f, 3u ) == 1.f );
        }

        SECTION( "Patches leave both full and empty ground, on either side of the origin" )
        {
            bool hasPatch = false;
            bool hasGap = false;
            bool differsByCard = false;
            for ( I32 x = -64; x < 64; ++x )
            {
                for ( I32 z = -64; z < 64; ++z )
                {
                    const float2 position{ to_F32( x ) * 2.5f, to_F32( z ) * 2.5f };
                    const F32 density = GrassClutterPatchDensity( position, 10.f, 0u );
                    REQUIRE( density >= 0.f );
                    REQUIRE( density <= 1.f );
                    CHECK( density == GrassClutterPatchDensity( position, 10.f, 0u ) );
                    hasPatch = hasPatch || density == 1.f;
                    hasGap = hasGap || density == 0.f;
                    differsByCard = differsByCard || density != GrassClutterPatchDensity( position, 10.f, 1u );
                }
            }
            CHECK( hasPatch );
            CHECK( hasGap );
            CHECK( differsByCard );
        }
    }

    TEST_CASE( "Grass clumps stay on the grass billboards when clutter cards follow them", "[vegetation]" )
    {
        SECTION( "Without clutter a clump keeps the layer it rolled" )
        {
            CHECK( GrassBillboardLayer( 3u, {} ) == 3u );
        }

        SECTION( "A clump never lands on a clutter card's layer" )
        {
            const std::array<GrassClutterCard, 2u> cards{ GrassClutterCard{ ._layer = 2u }, GrassClutterCard{ ._layer = 3u } };
            CHECK( GrassBillboardLayer( 0u, cards ) == 0u );
            CHECK( GrassBillboardLayer( 1u, cards ) == 1u );
            CHECK( GrassBillboardLayer( 2u, cards ) == 1u );
            CHECK( GrassBillboardLayer( 3u, cards ) == 1u );
        }

        SECTION( "Four grass billboards keep every layer a clump can roll" )
        {
            const std::array<GrassClutterCard, 1u> cards{ GrassClutterCard{ ._layer = 4u } };
            for ( U8 layer = 0u; layer < MAX_GRASS_BILLBOARDS; ++layer )
            {
                CHECK( GrassBillboardLayer( layer, cards ) == layer );
            }
        }
    }

    TEST_CASE( "Each billboard layer follows the bend of the card that owns it", "[vegetation]" )
    {
        const std::array<GrassClutterCard, 3u> cards{ GrassClutterCard{ ._bend = 0.5f, ._layer = 3u },
                                                      GrassClutterCard{ ._bend = 0.25f, ._layer = 4u },
                                                      GrassClutterCard{ ._bend = 0.f, ._layer = 7u } };
        const GrassLayerBends bends = BuildGrassLayerBends( cards );
        CHECK( bends[0] == float4{ 1.f, 1.f, 1.f, 0.5f } );
        CHECK( bends[1] == float4{ 0.25f, 1.f, 1.f, 0.f } );

        const GrassLayerBends grassOnly = BuildGrassLayerBends( {} );
        CHECK( grassOnly[0] == float4{ 1.f } );
        CHECK( grassOnly[1] == float4{ 1.f } );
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

    TEST_CASE( "Placed trees keep their authored pose upright under any spin", "[vegetation]" )
    {
        constexpr F32 tolerance = 1e-3f;
        const BoundingBox bounds{ float3{ -2.f, -1.f, -3.f }, float3{ 2.5f, 9.f, 4.f } };

        // Identity, a Z-up mesh stood upright and an authored tilt.
        for ( const float3& authored : { float3{ 0.f }, float3{ -90.f, 0.f, 0.f }, float3{ 12.f, 30.f, -7.f } } )
        {
            quatf modelRotation;
            modelRotation.fromEuler( Angle::to_RADIANS( vec3<Angle::DEGREES_F>( authored ) ) );
            const F32 height = VegetationTreeHeight( bounds, modelRotation );
            const float3 authoredUp = modelRotation * WORLD_Y_AXIS;

            for ( F32 spinDegrees = 0.f; spinDegrees < 360.f; spinDegrees += 37.f )
            {
                const quatf orientation = VegetationTreeOrientation( modelRotation, Angle::to_RADIANS( Angle::DEGREES_F( spinDegrees ) ) );

                // The spin turns the authored pose about world up: its tilt from vertical stays as authored.
                CHECK( (orientation * WORLD_Y_AXIS).y == Catch::Approx( authoredUp.y ).margin( tolerance ) );

                for ( const float3& corner : bounds.getPoints() )
                {
                    const float3 posed = modelRotation * corner;
                    const float3 placed = orientation * corner;
                    CHECK( placed.y == Catch::Approx( posed.y ).margin( tolerance ) );
                    CHECK( placed.xz().length() == Catch::Approx( posed.xz().length() ).margin( tolerance ) );
                    // tree.glsl bends the wind sway over this height.
                    CHECK( placed.y <= height + tolerance );
                }
            }
        }
    }

    TEST_CASE( "Vegetation chunk bounds hold every sphere the cull shader tests", "[vegetation][render_smoke]" )
    {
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
        CHECK( cameraPushFactor > 0.f );
        CHECK( VegetationGrassCameraPushFactor( -10.f ) == 0.f );
        const BoundingBox grassBox = bounds.padded( VegetationGrassReach( grassExtents, bounds._maxScale, wind.x, wind.y, cameraPushFactor ) );
        const BoundingBox treeBox = bounds.padded( VegetationTreeReach( cullRadius, bounds._maxScale, wind.x, wind.y ) );
        for ( const VegetationData& instance : instances )
        {
            const float3 origin = instance._positionAndScale.xyz;
            const F32 scale = instance._positionAndScale.w;
            // The cull sphere sits half a blade from the root in the instance's orientation. Its centre reaches
            // furthest along a world axis, so the six axis offsets cover every orientation.
            const F32 centreOffset = grassExtents.y * scale * 0.5f;
            // Its radius is the blade reach plus the sway and push bends, which move no point further than their
            // factors times its distance from the root.
            const F32 furthestFromRoot = centreOffset + grassExtents.w * scale;
            const F32 bendReach = (1.f + VegetationGrassSwayFactor( wind.x, wind.y )) * (1.f + cameraPushFactor) - 1.f;
            const F32 grassRadius = grassExtents.w * scale + furthestFromRoot * bendReach;
            for ( const float3& direction : { WORLD_X_AXIS, WORLD_Y_AXIS, WORLD_Z_AXIS, WORLD_X_NEG_AXIS, WORLD_Y_NEG_AXIS, WORLD_Z_NEG_AXIS } )
            {
                CHECK( holds( grassBox, origin + direction * centreOffset, grassRadius ) );
            }

            const F32 treeRadius = cullRadius * scale;
            CHECK( holds( treeBox, origin, treeRadius + TREE_WIND_PADDING( treeRadius, wind.length() ) ) );
        }

        CHECK( VegetationGrassReach( grassExtents, 1.f, 0.5f, 0.9f ) > VegetationGrassReach( grassExtents, 1.f, wind.x, wind.y ) );
        CHECK( VegetationTreeReach( cullRadius, 1.f, 0.5f, 0.9f ) > VegetationTreeReach( cullRadius, 1.f, wind.x, wind.y ) );
    }

    TEST_CASE( "Grass ground blend settings default when absent and clamp values out of range", "[terrain][vegetation][serialization]" )
    {
        const GrassGroundBlendSettings defaults{};

        SECTION( "A descriptor without the element keeps every default" )
        {
            XML::Document node;
            const GrassGroundBlendSettings settings = ReadGrassGroundBlend( node.root(), "test" );
            CHECK( settings._rootHeight == Catch::Approx( defaults._rootHeight ) );
            CHECK( settings._rootStrength == Catch::Approx( defaults._rootStrength ) );
            CHECK( settings._rootOcclusion == Catch::Approx( defaults._rootOcclusion ) );
            CHECK( settings._tintColour == defaults._tintColour );
            CHECK( settings._tintStrength == Catch::Approx( defaults._tintStrength ) );
            CHECK( settings._tintStart == Catch::Approx( defaults._tintStart ) );
            CHECK( settings._tintEnd == Catch::Approx( defaults._tintEnd ) );
        }

        SECTION( "Present values replace the defaults and absent ones keep them" )
        {
            XML::Document node;
            UnitTests::PutXML( node.root(), "groundBlend@rootHeight", 0.5f );
            UnitTests::PutXML( node.root(), "groundBlend@tintGreen", 0.75f );
            UnitTests::PutXML( node.root(), "groundBlend@tintStart", 0.25f );
            UnitTests::PutXML( node.root(), "groundBlend@tintEnd", 0.5f );
            const GrassGroundBlendSettings settings = ReadGrassGroundBlend( node.root(), "test" );
            CHECK( settings._rootHeight == Catch::Approx( 0.5f ) );
            CHECK( settings._rootStrength == Catch::Approx( defaults._rootStrength ) );
            CHECK( settings._tintColour.r == Catch::Approx( defaults._tintColour.r ) );
            CHECK( settings._tintColour.g == Catch::Approx( 0.75f ) );
            CHECK( settings._tintStart == Catch::Approx( 0.25f ) );
            CHECK( settings._tintEnd == Catch::Approx( 0.5f ) );
        }

        SECTION( "Values out of range are clamped and text falls back to the default" )
        {
            XML::Document node;
            UnitTests::PutXML( node.root(), "groundBlend@rootHeight", 0.f );
            UnitTests::PutXML( node.root(), "groundBlend@rootStrength", 4.f );
            UnitTests::PutXML( node.root(), "groundBlend@rootOcclusion", -1.f );
            UnitTests::PutXML( node.root(), "groundBlend@tintStrength", "strong" );
            const GrassGroundBlendSettings settings = ReadGrassGroundBlend( node.root(), "test" );
            CHECK( settings._rootHeight == Catch::Approx( GrassGroundBlendSettings::MIN_ROOT_HEIGHT ) );
            CHECK( settings._rootStrength == Catch::Approx( 1.f ) );
            CHECK( settings._rootOcclusion == Catch::Approx( 0.f ) );
            CHECK( settings._tintStrength == Catch::Approx( defaults._tintStrength ) );
        }

        SECTION( "The tint band never ends before it starts" )
        {
            XML::Document inverted;
            UnitTests::PutXML( inverted.root(), "groundBlend@tintStart", 0.75f );
            UnitTests::PutXML( inverted.root(), "groundBlend@tintEnd", 0.25f );
            const GrassGroundBlendSettings clamped = ReadGrassGroundBlend( inverted.root(), "test" );
            CHECK( clamped._tintStart == Catch::Approx( 0.75f ) );
            CHECK( clamped._tintEnd == Catch::Approx( 0.75f ) );

            XML::Document lateStart;
            UnitTests::PutXML( lateStart.root(), "groundBlend@tintStart", 1.f );
            const GrassGroundBlendSettings late = ReadGrassGroundBlend( lateStart.root(), "test" );
            CHECK( late._tintEnd == Catch::Approx( 1.f ) );
        }
    }

    TEST_CASE( "Grass coverage counts only the channels a layer's mask selects", "[vegetation]" )
    {
        std::array<GrassPlacementSample, 2> samples{};
        CHECK_FALSE( GrassPlacementCovers( samples ) );

        // Blue is set but the mask selects red and green
        samples[0]._colour = UColour4{ 0u, 0u, 200u, 0u };
        samples[0]._channelMask = 3u;
        CHECK_FALSE( GrassPlacementCovers( samples ) );

        // The faintest selected channel still places grass
        samples[1]._colour = UColour4{ 0u, 0u, 0u, 1u };
        samples[1]._channelMask = 8u;
        CHECK( GrassPlacementCovers( samples ) );
        CHECK_FALSE( GrassPlacementCovers( { samples.data(), 1u } ) );
    }

    TEST_CASE( "Ground colour texels weight each splat layer by its blend map channel", "[terrain]" )
    {
        SECTION( "A layer average is the mean of the stored values, roughness included" )
        {
            const std::array<U8, 8> texels{ 255u, 0u, 51u, 255u,
                                            0u,   0u, 51u, 0u };
            const FColour4 average = TerrainLayerAverage( texels );
            CHECK( average.r == Catch::Approx( 0.5f ) );
            CHECK( average.g == Catch::Approx( 0.f ) );
            CHECK( average.b == Catch::Approx( 0.2f ) );
            CHECK( average.a == Catch::Approx( 0.5f ) );
            CHECK( TerrainLayerAverage( {} ) == FColour4{ 0.f, 0.f, 0.f, 0.f } );
        }

        // Two blend maps: layers 0 to 3 belong to the first and 4 to 7 to the second
        std::array<FColour4, 8> layers{};
        layers[1] = FColour4{ 1.f, 0.f, 0.f, 0.2f };
        layers[7] = FColour4{ 0.f, 1.f, 0.f, 0.6f };
        std::array<FColour4, 2> weights{};

        SECTION( "A single weighted channel gives its layer whatever the weight" )
        {
            weights[0].g = 3.f;
            CHECK( TerrainGroundColourTexel( weights, layers ) == UColour4{ 255u, 0u, 0u, 51u } );
        }

        SECTION( "Layers of different blend maps mix by their share of the total weight" )
        {
            weights[0].g = 30.f;
            weights[1].a = 90.f;
            CHECK( TerrainGroundColourTexel( weights, layers ) == UColour4{ 64u, 191u, 0u, 128u } );
        }

        SECTION( "No weight at all, or a layer without an average, counts as black" )
        {
            CHECK( TerrainGroundColourTexel( weights, layers ) == UColour4{ 0u, 0u, 0u, 0u } );

            weights[1].a = 1.f;
            CHECK( TerrainGroundColourTexel( weights, { layers.data(), 4u } ) == UColour4{ 0u, 0u, 0u, 0u } );
        }
    }
}
