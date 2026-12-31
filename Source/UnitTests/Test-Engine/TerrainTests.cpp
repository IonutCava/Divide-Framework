// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "Environment/Terrain/Headers/Terrain.h"
#include "Environment/Terrain/Headers/TerrainDescriptor.h"
#include "Environment/Vegetation/Headers/Vegetation.h"
#include "Platform/File/Headers/FileManagement.h"
#include "UnitTests/Test-Engine/XMLTestHelpers.h"
#include "../../../Assets/Shaders/glsl/common/vegetationWind.cmn"
#include "../../../Assets/Shaders/glsl/common/vegetationCanopy.cmn"
#include "../../../Assets/Shaders/glsl/common/terrainTessellation.cmn"

#include <chrono>
#include <glm/common.hpp>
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

    TEST_CASE( "The fine terrain radius fits both axes even just before a grid snap", "[terrain][parallax]" )
    {
        TerrainDescriptor descriptor{};
        descriptor._dimensions = { 512u, 256u };
        descriptor._ringTileCount[1] = 8u;
        descriptor._startWidth = 0.25f;
        descriptor._ringCount = 5u;
        TessellationParams params{};
        params.fromDescriptor( descriptor );
        // The short axis spans 16 m from the centre. The eye can move 4 m before snapping.
        CHECK( params.fineRingRadius() == Catch::Approx( 12.f ) );
        descriptor._ringTileCount[1] = 2u;
        params.fromDescriptor( descriptor );
        CHECK( params.fineRingRadius() == 0.f );
    }

    TEST_CASE( "Trunk colliders stand on their tree and scale with it", "[vegetation][physics]" )
    {
        VegetationData tree{};
        tree._positionAndScale = float4{ 3.f, 4.f, 5.f, 2.f };
        CHECK_FALSE( BuildTrunkCollider( tree, {} ) );
        CHECK_FALSE( BuildTrunkCollider( tree, { 1.f, 1.f } ) );

        const auto trunk = BuildTrunkCollider( tree, { 0.25f, 2.f } );
        REQUIRE( trunk.has_value() );
        CHECK( trunk->_centre == float3{ 3.f, 6.f, 5.f } );
        CHECK( trunk->_radius == Catch::Approx( 0.5f ) );
        CHECK( trunk->_halfCylinderHeight == Catch::Approx( 1.5f ) );
    }

    TEST_CASE( "A point on a trunk belongs to that trunk", "[vegetation]" )
    {
        CHECK_FALSE( NearestTrunk( {}, { 0.f, 0.f, 0.f } ).has_value() );
        VegetationData tree{};
        tree._positionAndScale = float4{ 0.f, 0.f, 0.f, 1.f };
        const auto thick = BuildTrunkCollider( tree, { 1.f, 6.f } );
        tree._positionAndScale = float4{ 2.f, 0.f, 0.f, 1.f };
        const auto thin = BuildTrunkCollider( tree, { 0.25f, 2.f } );
        REQUIRE( thick.has_value() );
        REQUIRE( thin.has_value() );
        const std::array trunks{ *thick, *thin };
        CHECK( NearestTrunk( trunks, { 1.f, 3.f, 0.f } ) == 0u );
        CHECK( NearestTrunk( trunks, { 1.75f, 1.f, 0.f } ) == 1u );
        CHECK( NearestTrunk( trunks, { 2.f, 2.f, 0.f } ) == 1u );
        CHECK( NearestTrunk( trunks, { 0.f, 6.f, 0.f } ) == 0u );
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

    TEST_CASE( "Terrain heights are read where the drawn surface has them", "[terrain]" )
    {
        // A linearly filtered texture gives sample i at the centre of texel i
        constexpr U32 sampleCount = 8u;
        for ( U32 i = 0u; i < sampleCount; ++i )
        {
            const TerrainHeightSample sample = TerrainHeightSampleAt( (to_F32( i ) + 0.5f) / sampleCount, sampleCount );
            REQUIRE( sample._first + 1u < sampleCount );
            CHECK( to_F32( sample._first ) + sample._blend == Catch::Approx( to_F32( i ) ).margin( 1.e-5f ) );
        }
        // Halfway between two centres both count the same
        const TerrainHeightSample between = TerrainHeightSampleAt( 4.f / sampleCount, sampleCount );
        CHECK( between._first == 3u );
        CHECK( between._blend == Catch::Approx( 0.5f ) );
        // Past the outer centres the edge's height holds
        const TerrainHeightSample start = TerrainHeightSampleAt( 0.f, sampleCount );
        CHECK( start._first == 0u );
        CHECK( start._blend == 0.f );
        const TerrainHeightSample end = TerrainHeightSampleAt( 1.f, sampleCount );
        CHECK( end._first == sampleCount - 2u );
        CHECK( end._blend == 1.f );
    }

    TEST_CASE("Grass camera push settings round-trip and reject invalid values", "[vegetation][serialization]")
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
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
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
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

    TEST_CASE( "Terrain normals cover every row a partition hands over, including the partition at the grid's edge", "[terrain]" )
    {
        // A slope rising towards +Z, split into partitions like the terrain loader's parallel loop
        constexpr U32 width = 6u;
        constexpr U32 height = 70u;
        constexpr U32 partitionRows = 64u;
        vector<VertexBuffer::Vertex> vertices( to_size( width ) * height );
        for ( U32 j = 0u; j < height; ++j )
        {
            for ( U32 i = 0u; i < width; ++i )
            {
                vertices[TER_COORD( i, j, width )]._position.set( to_F32( i ), 0.5f * to_F32( j ), to_F32( j ) );
            }
        }

        for ( U32 start = 0u; start < height; start += partitionRows )
        {
            TerrainComputeNormalRows( vertices, width, height, start, std::min( start + partitionRows, height ) );
        }

        const float3 expected = Normalized( float3{ 0.f, 1.f, -0.5f } );
        for ( U32 j = TERRAIN_NORMAL_SAMPLE_REACH; j + TERRAIN_NORMAL_SAMPLE_REACH < height; ++j )
        {
            for ( U32 i = TERRAIN_NORMAL_SAMPLE_REACH; i + TERRAIN_NORMAL_SAMPLE_REACH < width; ++i )
            {
                INFO( "row " << j << ", column " << i );
                const float3 normal = Util::UNPACK_VEC3( vertices[TER_COORD( i, j, width )]._normal );
                CHECK( Dot( normal, expected ) > 0.99f );
            }
        }
    }

    TEST_CASE( "Terrain normals leave grids too small for their sample reach untouched", "[terrain]" )
    {
        constexpr U32 small = 2u * TERRAIN_NORMAL_SAMPLE_REACH;
        const F32 untouched = Util::PACK_VEC3( float3{ 0.25f, 0.5f, 0.75f } );
        const std::array<std::pair<U32, U32>, 4> grids{ { { 3u, 3u }, { 3u, 70u }, { 70u, 3u }, { small, small } } };
        for ( const auto& [width, height] : grids )
        {
            INFO( "grid " << width << " x " << height );
            vector<VertexBuffer::Vertex> vertices( to_size( width ) * height );
            for ( VertexBuffer::Vertex& vertex : vertices )
            {
                vertex._normal  = untouched;
                vertex._tangent = untouched;
            }

            TerrainComputeNormalRows( vertices, width, height, 0u, height );

            for ( const VertexBuffer::Vertex& vertex : vertices )
            {
                CHECK( vertex._normal == untouched );
                CHECK( vertex._tangent == untouched );
            }
        }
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

    TEST_CASE( "Terrain layer relief follows the layer's tile and rejects unusable height ranges", "[terrain][parallax]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        const auto read = []( const std::initializer_list<std::pair<const char*, const char*>> attributes, const float2 tileFactors )
        {
            XML::Document tree;
            for ( const auto& [name, value] : attributes )
            {
                UnitTests::PutXML( tree.root(), Util::StringFormat( "tileFactor@{}", name ).c_str(), value );
            }
            return ReadTerrainLayerRelief( tree.root().child( "tileFactor" ), tileFactors, "relief" );
        };

        const TerrainLayerRelief defaults{};
        CHECK( read( {}, { 4.f, 4.f } ) == defaults );

        const TerrainLayerRelief authored = read( { { "reliefDepth", "0.08" }, { "reliefBottom", "0.25" }, { "reliefTop", "0.75" } }, { 2.f, 4.f } );
        CHECK( authored._depth == Catch::Approx( 0.02f ) );
        CHECK( authored._bottom == 0.25f );
        CHECK( authored._top == 0.75f );

        CHECK( read( { { "reliefDepth", "0" } }, { 1.f, 1.f } )._depth == 0.f );
        CHECK( read( { { "reliefDepth", "100" } }, { 1.f, 1.f } )._depth == Config::Terrain::MAX_RELIEF_DEPTH );
        CHECK( read( { { "reliefDepth", "-1" } }, { 1.f, 1.f } ) == defaults );
        CHECK( read( { { "reliefBottom", "0.6" }, { "reliefTop", "0.6" } }, { 1.f, 1.f } ) == defaults );
        CHECK( read( { { "reliefBottom", "0.8" }, { "reliefTop", "0.2" } }, { 1.f, 1.f } ) == defaults );
        CHECK( read( { { "reliefBottom", "-0.5" } }, { 1.f, 1.f } ) == defaults );
        CHECK( read( { { "reliefTop", "nan" } }, { 1.f, 1.f } ) == defaults );
        CHECK( read( { { "reliefDepth", "0,08" } }, { 1.f, 1.f } ) == defaults );

        // The narrowest valid range must not depend on how its ends round.
        for ( const auto& [bottom, top] : { std::pair{ "0.2", "0.25" }, std::pair{ "0.4", "0.45" }, std::pair{ "0.45", "0.5" } } )
        {
            CAPTURE( bottom, top );
            CHECK_FALSE( read( { { "reliefBottom", bottom }, { "reliefTop", top } }, { 1.f, 1.f } ) == defaults );
        }
    }

    TEST_CASE( "Terrain layer reliefs reach the shader in material and channel order", "[terrain][parallax]" )
    {
        TerrainDescriptor::LayerReliefs reliefs{};
        reliefs[0][1] = TerrainLayerRelief{ ._depth = 0.5f, ._bottom = 0.25f, ._top = 0.75f };
        reliefs[1][0] = TerrainLayerRelief{ ._depth = 0.125f, ._bottom = 0.f, ._top = 0.5f };

        const string source = BuildTerrainLayerReliefLookup( reliefs, 2u );
        CHECK( source.find( "if ( layer == 1u ) return vec3( 0.500000, 0.250000, 0.750000 );" ) != string::npos );
        CHECK( source.find( "if ( layer == 4u ) return vec3( 0.125000, 0.000000, 0.500000 );" ) != string::npos );

        const string defaultsOnly = BuildTerrainLayerReliefLookup( TerrainDescriptor::LayerReliefs{}, 2u );
        CHECK( defaultsOnly.find( "if" ) == string::npos );
        CHECK( defaultsOnly.find( "return vec3( " ) != string::npos );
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

    TEST_CASE( "World positions map to the terrain's own width and depth", "[terrain]" )
    {
        const float2 centre{ 10.f, -20.f };
        const vec2<U16> size{ 200u, 100u };
        const TerrainLayerMap map{ vector<U8>{ 0u, 1u, 2u, 3u }, 2u };
        const auto layerAt = [&centre, &size, &map]( const F32 x, const F32 z )
        {
            const float2 uv = TerrainMapCoordinates( { x, z }, centre, size );
            return map.at( uv.x, uv.y );
        };
        const float2 uv = TerrainMapCoordinates( { 60.f, 5.f }, centre, size );
        CHECK( uv.x == Catch::Approx( 0.75f ) );
        CHECK( uv.y == Catch::Approx( 0.75f ) );
        CHECK( layerAt( -80.f, -60.f ) == 0u );
        CHECK( layerAt( 100.f, -60.f ) == 1u );
        CHECK( layerAt( -80.f, 20.f ) == 2u );
        CHECK( layerAt( 100.f, 20.f ) == 3u );
        CHECK( layerAt( 10.f, 31.f ) == TerrainLayerMap::NO_LAYER );
        CHECK( layerAt( 111.f, -20.f ) == TerrainLayerMap::NO_LAYER );
    }

    TEST_CASE( "A terrain looks up texture layers only if its descriptor asks for it", "[terrain]" )
    {
        platformInitRunListener::PlatformInit();
        const ResourcePath source = Paths::g_heightmapLocation / "main";
        const ResourcePath folder = getTemporaryDirectory() / Util::StringFormat( "divide-terrain-{}", std::chrono::steady_clock::now().time_since_epoch().count() );
        REQUIRE( createDirectory( folder ) == FileError::NONE );
        SCOPE_EXIT
        {
            CHECK( removeDirectory( folder ) == FileError::NONE );
        };
        REQUIRE( copyFile( source, "alpha_maps.xml", folder, "alpha_maps.xml", true ) == FileError::NONE );

        const auto loadDescriptor = [&source, &folder]( const std::optional<bool> layerLookup )
        {
            XML::Document file;
            REQUIRE( XML::readXML( source / "descriptor.xml", file ) );
            if ( layerLookup.has_value() )
            {
                file.root().child( "alphaMaps" ).setAttribute( "layerLookup", *layerLookup );
            }
            REQUIRE( XML::writeXML( folder / "descriptor.xml", file ) );

            XML::Document node;
            UnitTests::PutXML( node.root(), "descriptor", folder.string().c_str() );
            TerrainDescriptor descriptor{};
            Init( descriptor, "TerrainLayerLookup" );
            REQUIRE( LoadFromXML( descriptor, node.root(), "TerrainLayerLookup" ) );
            return descriptor;
        };
        const TerrainDescriptor missing = loadDescriptor( std::nullopt );
        const TerrainDescriptor enabled = loadDescriptor( true );
        CHECK_FALSE( missing._layerLookup );
        CHECK_FALSE( loadDescriptor( false )._layerLookup );
        CHECK( enabled._layerLookup );
        CHECK( GetHash( missing ) != GetHash( enabled ) );
    }

    TEST_CASE( "Every blend map channel reads the texture slice of its own ground material", "[terrain]" )
    {
        platformInitRunListener::PlatformInit();
        TerrainDescriptor descriptor{};
        descriptor._textureLayers = 2u;

        SECTION( "Repeated materials share a slice and empty channels are hidden" )
        {
            AddVariable( descriptor, "green0_mat", "grass" );
            AddVariable( descriptor, "alpha0_mat", "mud" );
            AddVariable( descriptor, "red1_mat", "grass" );
            AddVariable( descriptor, "green1_mat", "cliffs" );

            CHECK( TerrainChannelMaterials( descriptor ) == vector<string>{ "", "grass", "", "mud", "grass", "cliffs", "", "" } );
            CHECK( TerrainSliceMaterials( descriptor ) == vector<string>{ "grass", "mud", "cliffs" } );
            const string lookup = BuildTerrainChannelLookup( descriptor );
            CHECK( lookup.contains( "if ( layer / 4u == 0u ) return ( 0x01000000u " ) );
            CHECK( lookup.contains( "if ( layer / 4u == 1u ) return ( 0x00000200u " ) );
            CHECK( lookup.contains( "if ( blendMap == 0 ) return vec4( 0, 1, 0, 1 )" ) );
            CHECK( lookup.contains( "if ( blendMap == 1 ) return vec4( 1, 1, 0, 0 )" ) );
        }

        SECTION( "Without any material there is nothing to sample" )
        {
            CHECK( TerrainSliceMaterials( descriptor ).empty() );
            CHECK_FALSE( BuildTerrainChannelLookup( descriptor ).contains( "vec4( 1" ) );
        }

        SECTION( "Many blend maps can all use different materials" )
        {
            descriptor._textureLayers = 10u;
            for ( const char* const channel : { "red", "green", "blue", "alpha" } )
            {
                for ( U8 blendMap = 0u; blendMap < 10u; ++blendMap )
                {
                    AddVariable( descriptor, Util::StringFormat( "{}{}_mat", channel, blendMap ), Util::StringFormat( "{}{}", channel, blendMap ) );
                }
            }

            const string lookup = BuildTerrainChannelLookup( descriptor );
            CHECK( lookup.contains( "if ( layer / 4u == 0u ) return ( 0x03020100u " ) );
            CHECK( lookup.contains( "if ( layer / 4u == 9u ) return ( 0x27262524u " ) );
            CHECK( lookup.contains( "if ( blendMap == 9 ) return vec4( 1, 1, 1, 1 )" ) );
        }
    }

    TEST_CASE( "Grass map parsing keeps its order, applies defaults and enforces the layer cap", "[terrain][vegetation]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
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

    TEST_CASE( "Tree canopy sky visibility stays a fraction and never closes going up or out", "[vegetation]" )
    {
        using glm::smoothstep;
        using std::max;
        using std::sqrt;

        const auto visibility = []( const F32 cullRadius, const F32 height, const F32 axisDistance, const F32 vertexHeight )
        {
            const F32 radius = TREE_CANOPY_RADIUS( cullRadius, height );
            return TREE_CANOPY_VISIBILITY( TREE_CANOPY_CORE_DISTANCE( axisDistance / radius, TREE_CANOPY_RISE( vertexHeight / height ) ) );
        };

        struct Tree
        {
            F32 _cullRadius;
            F32 _height;
        };
        // Broken content: a mesh that lies flat on the ground and one that hangs under its root have no height. The
        // shaders still get one to divide by.
        const BoundingBox flatBounds{ float3{ -4.f, 0.f, -3.f }, float3{ 3.f, 0.f, 5.f } };
        const BoundingBox buriedBounds{ float3{ -4.f, -6.f, -3.f }, float3{ 3.f, -1.f, 5.f } };
        const quatf upright{};
        CHECK( VegetationTreeHeight( flatBounds, upright ) == 0.f );
        CHECK( VegetationTreeHeight( buriedBounds, upright ) == 0.f );
        const F32 flatReach = VegetationTreeCullRadius( flatBounds );
        const F32 buriedReach = VegetationTreeCullRadius( buriedBounds );
        const Tree flatTree{ flatReach, VegetationTreeShaderHeight( 0.f, flatReach ) };
        const Tree buriedTree{ buriedReach, VegetationTreeShaderHeight( 0.f, buriedReach ) };
        CHECK( flatTree._height > 0.f );
        CHECK( buriedTree._height > 0.f );
        // A mesh with a height of its own keeps it.
        CHECK( VegetationTreeShaderHeight( 12.f, 15.f ) == 12.f );

        // A wide canopy, a mesh with no width, a cull radius that falls short of the height, a tree a millimetre tall and
        // the two without a height.
        for ( const Tree& tree : { Tree{ 15.f, 12.f }, Tree{ 12.f, 12.f }, Tree{ 3.f, 12.f }, Tree{ 1.2e-3f, 1e-3f },
                                   flatTree, buriedTree } )
        {
            const F32 radius = TREE_CANOPY_RADIUS( tree._cullRadius, tree._height );
            CHECK( radius > 0.f );
            // The lower trunk sees less sky than the crown.
            const F32 lowerTrunk = visibility( tree._cullRadius, tree._height, 0.f, tree._height * 0.1f );
            const F32 crown = visibility( tree._cullRadius, tree._height, 0.f, tree._height );
            CHECK( lowerTrunk < crown );

            // On the trunk axis and far outside the canopy, under the root and over the crown.
            for ( const F32 axisRatio : { 0.f, 1e-4f, 1.f, 1000.f } )
            {
                for ( const F32 heightRatio : { -1.f, 0.f, 0.5f, 1.f, 2.f } )
                {
                    const F32 current = visibility( tree._cullRadius, tree._height, radius * axisRatio, tree._height * heightRatio );
                    CHECK( std::isfinite( current ) );
                    CHECK( current >= 0.f );
                    CHECK( current <= 1.f );
                }
            }

            // Moving out from the trunk or up the tree never loses sky.
            for ( const F32 heightRatio : { 0.f, 0.3f, 0.6f, 0.9f } )
            {
                F32 previous = 0.f;
                for ( I32 i = 0; i <= 12; ++i )
                {
                    const F32 current = visibility( tree._cullRadius, tree._height, radius * to_F32( i ) * 0.1f, tree._height * heightRatio );
                    CHECK( current >= previous );
                    previous = current;
                }
            }
            for ( const F32 axisRatio : { 0.f, 0.4f, 0.8f } )
            {
                F32 previous = 0.f;
                for ( I32 i = 0; i <= 10; ++i )
                {
                    const F32 current = visibility( tree._cullRadius, tree._height, radius * axisRatio, tree._height * to_F32( i ) * 0.1f );
                    CHECK( current >= previous );
                    previous = current;
                }
            }
        }
    }

    TEST_CASE( "Tree wood is darkest at the root and closes again under the crown", "[vegetation]" )
    {
        using glm::mix;
        using glm::smoothstep;
        using std::max;
        using std::sqrt;

        const auto distance = []( const F32 axisRatio, const F32 heightRatio )
        {
            return TREE_CANOPY_CORE_DISTANCE( axisRatio, TREE_CANOPY_RISE( heightRatio ) );
        };
        const auto wood = [&distance]( const F32 axisRatio, const F32 heightRatio )
        {
            return TREE_WOOD_VISIBILITY( heightRatio, distance( axisRatio, heightRatio ) );
        };

        const F32 root = wood( 0.f, 0.f );
        const F32 open = wood( 0.f, TREE_TRUNK_ROOT_END );
        const F32 underCrown = wood( 0.f, TREE_CANOPY_CORE_HEIGHT );
        CHECK( root > 0.f );
        CHECK( root < underCrown );
        CHECK( underCrown < open );
        // Roots that run on under the ground are as dark as the ones that meet it
        CHECK( wood( 0.f, -1.f ) == root );

        // Opens from the root to the clear trunk, then closes up to the core
        F32 previous = root;
        for ( I32 i = 1; i <= 10; ++i )
        {
            const F32 current = wood( 0.f, TREE_TRUNK_ROOT_END * to_F32( i ) * 0.1f );
            CHECK( current >= previous );
            previous = current;
        }
        for ( I32 i = 1; i <= 10; ++i )
        {
            const F32 current = wood( 0.f, mix( TREE_TRUNK_ROOT_END, TREE_CANOPY_CORE_HEIGHT, to_F32( i ) * 0.1f ) );
            CHECK( current <= previous );
            previous = current;
        }

        for ( const F32 heightRatio : { -1.f, 0.f, 0.05f, 0.3f, 0.5f, 0.8f, 1.f, 2.f } )
        {
            for ( const F32 axisRatio : { 0.f, 0.2f, 0.5f, 1.f, 1000.f } )
            {
                const F32 current = wood( axisRatio, heightRatio );
                CHECK( std::isfinite( current ) );
                CHECK( current > 0.f );
                CHECK( current <= 1.f );
                // Limbs that have left the trunk share the visibility of the leaves they carry
                const F32 coreDistance = distance( axisRatio, heightRatio );
                if ( coreDistance >= TREE_TRUNK_END )
                {
                    CHECK( current == Catch::Approx( TREE_CANOPY_VISIBILITY( coreDistance ) ) );
                }
            }
        }
    }

    TEST_CASE( "Tree canopy direction faces up at the crown, down at the root and away from the trunk", "[vegetation]" )
    {
        using glm::mix;
        using glm::smoothstep;
        using std::max;
        using std::sqrt;

        CHECK( TREE_CANOPY_DIRECTION_UP( 1.f ) > 0.f );
        CHECK( TREE_CANOPY_DIRECTION_UP( 0.f ) < 0.f );
        // Going up never turns the direction down, under the root and over the crown included.
        F32 previousUp = TREE_CANOPY_DIRECTION_UP( -1.f );
        CHECK( std::isfinite( previousUp ) );
        for ( I32 i = -9; i <= 20; ++i )
        {
            const F32 up = TREE_CANOPY_DIRECTION_UP( to_F32( i ) * 0.1f );
            CHECK( std::isfinite( up ) );
            CHECK( up > previousUp );
            previousUp = up;
        }

        // The direction leaves the trunk on the side the leaf is on and has no sideways part on the axis.
        CHECK( TREE_CANOPY_DIRECTION_OUT( 0.f ) == 0.f );
        for ( const F32 axisOffset : { 1e-4f, 0.5f, 1.f, 1000.f } )
        {
            CHECK( std::isfinite( TREE_CANOPY_DIRECTION_OUT( axisOffset ) ) );
            CHECK( TREE_CANOPY_DIRECTION_OUT( axisOffset ) > 0.f );
            CHECK( TREE_CANOPY_DIRECTION_OUT( -axisOffset ) == -TREE_CANOPY_DIRECTION_OUT( axisOffset ) );
        }

        // The trunk under the core keeps its own normal down to the root. Moving out or up never hands the normal back,
        // and the crown has given some of it up.
        for ( const F32 heightRatio : { -1.f, 0.f, 0.25f, TREE_CANOPY_CORE_HEIGHT } )
        {
            CHECK( TREE_CANOPY_NORMAL_OWN_SHARE( TREE_CANOPY_CORE_DISTANCE( 0.f, TREE_CANOPY_RISE( heightRatio ) ) ) == 1.f );
        }
        CHECK( TREE_CANOPY_NORMAL_OWN_SHARE( TREE_CANOPY_CORE_DISTANCE( 0.f, TREE_CANOPY_RISE( 1.f ) ) ) < 1.f );
        for ( const F32 heightRatio : { 0.f, 0.6f, 2.f } )
        {
            F32 previousShare = 1.f;
            for ( I32 i = 0; i <= 30; ++i )
            {
                const F32 share = TREE_CANOPY_NORMAL_OWN_SHARE( TREE_CANOPY_CORE_DISTANCE( to_F32( i ) * 0.1f, TREE_CANOPY_RISE( heightRatio ) ) );
                CHECK( std::isfinite( share ) );
                CHECK( share <= previousShare );
                CHECK( share >= 0.f );
                previousShare = share;
            }
        }

        // A card's own normal counts on the canopy's side, so the blend of the two never cancels: it keeps at least half
        // its length whichever way the card faces. Trunk geometry keeps all of its own normal and is never turned.
        for ( I32 i = -20; i <= 20; ++i )
        {
            const F32 alignment = to_F32( i ) * 0.05f;
            CHECK_FALSE( TREE_CANOPY_NORMAL_TURNS( alignment, 1.f ) );
            for ( I32 j = 0; j <= 20; ++j )
            {
                const F32 ownShare = to_F32( j ) * 0.05f;
                const F32 turned = TREE_CANOPY_NORMAL_TURNS( alignment, ownShare ) ? -alignment : alignment;
                const F32 lengthSq = ( 1.f - ownShare ) * ( 1.f - ownShare ) + ownShare * ownShare + 2.f * ownShare * ( 1.f - ownShare ) * turned;
                CHECK( lengthSq >= 0.25f );
            }
        }
        // A leaf that takes most of the canopy's direction sides with it whenever it faces away.
        for ( const F32 ownShare : { 0.f, 0.25f, 0.5f } )
        {
            CHECK( TREE_CANOPY_NORMAL_TURNS( -1.f, ownShare ) );
            CHECK( TREE_CANOPY_NORMAL_TURNS( -0.01f, ownShare ) );
            CHECK_FALSE( TREE_CANOPY_NORMAL_TURNS( 0.f, ownShare ) );
            CHECK_FALSE( TREE_CANOPY_NORMAL_TURNS( 1.f, ownShare ) );
        }
    }

    TEST_CASE( "Tree leaves pass light on from the crown and none from the trunk under the core", "[vegetation]" )
    {
        using glm::smoothstep;
        using std::max;
        using std::sqrt;

        const auto transmission = []( const F32 axisRatio, const F32 heightRatio )
        {
            return TREE_LEAF_TRANSMISSION( TREE_CANOPY_CORE_DISTANCE( axisRatio, TREE_CANOPY_RISE( heightRatio ) ) );
        };

        // Trunk geometry in the leaf material is wood down to the root.
        for ( const F32 heightRatio : { -1.f, 0.f, 0.25f, TREE_CANOPY_CORE_HEIGHT } )
        {
            CHECK( transmission( 0.f, heightRatio ) == 0.f );
        }
        CHECK( transmission( 0.f, 1.f ) > 0.f );
        CHECK( transmission( 1.f, 0.f ) > 0.f );

        // The share is a fraction of the light and never falls going out from the trunk or up the tree.
        for ( const F32 heightRatio : { -1.f, 0.f, 0.6f, 2.f } )
        {
            F32 previous = 0.f;
            for ( I32 i = 0; i <= 30; ++i )
            {
                const F32 current = transmission( to_F32( i ) * 0.1f, heightRatio );
                CHECK( std::isfinite( current ) );
                CHECK( current >= previous );
                CHECK( current <= 1.f );
                previous = current;
            }
        }
        for ( const F32 axisRatio : { 0.f, 0.4f, 1000.f } )
        {
            F32 previous = 0.f;
            for ( I32 i = -10; i <= 20; ++i )
            {
                const F32 current = transmission( axisRatio, to_F32( i ) * 0.1f );
                CHECK( std::isfinite( current ) );
                CHECK( current >= previous );
                CHECK( current <= 1.f );
                previous = current;
            }
        }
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
            // Its radius is the blade reach plus the push, which moves no point further than the factor times its
            // distance from the root.
            const F32 furthestFromRoot = centreOffset + grassExtents.w * scale;
            const F32 grassRadius = grassExtents.w * scale + furthestFromRoot * cameraPushFactor;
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

    TEST_CASE( "A terrain knows the texture layer that covers most of each place", "[terrain]" )
    {
        vector<string> materials( 8u, string{ "grass" } );
        std::array<FColour4, 2> weights{ FColour4{ 10.f, 40.f, 40.f, 0.f }, FColour4{ 0.f, 0.f, 0.f, 30.f } };
        CHECK( TerrainDominantLayer( weights, materials ) == 1u );
        weights[1].a = 41.f;
        CHECK( TerrainDominantLayer( weights, materials ) == 7u );
        // The shader hides channels without a material, and an image without alpha reads as fully painted there
        materials[7].clear();
        weights[1].a = 255.f;
        CHECK( TerrainDominantLayer( weights, materials ) == 1u );
        weights[0] = FColour4{ 0.f, 0.f, 0.f, 0.f };
        CHECK( TerrainDominantLayer( weights, materials ) == TerrainLayerMap::NO_LAYER );
        materials[7] = "grass";
        weights.fill( FColour4{ 0.f, 0.f, 0.f, 0.f } );
        CHECK( TerrainDominantLayer( weights, materials ) == TerrainLayerMap::NO_LAYER );

        const TerrainLayerMap map{ vector<U8>{ 0u, 1u, 2u, 3u }, 2u };
        CHECK( map.at( 0.f, 0.f ) == 0u );
        CHECK( map.at( 0.49f, 0.49f ) == 0u );
        CHECK( map.at( 0.51f, 0.f ) == 1u );
        CHECK( map.at( 0.f, 0.51f ) == 2u );
        CHECK( map.at( 1.f, 1.f ) == 3u );
        CHECK( map.at( -0.01f, 0.5f ) == TerrainLayerMap::NO_LAYER );
        CHECK( map.at( 0.5f, 1.01f ) == TerrainLayerMap::NO_LAYER );
        CHECK( TerrainLayerMap{}.at( 0.5f, 0.5f ) == TerrainLayerMap::NO_LAYER );
    }
}
