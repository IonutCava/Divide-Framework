// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "Environment/Terrain/Headers/Terrain.h"
#include "Environment/Terrain/Headers/TerrainDescriptor.h"
#include "Environment/Vegetation/Headers/Vegetation.h"
#include "Environment/Vegetation/Headers/VegetationPlacement.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Scenes/Headers/SceneWind.h"
#include "UnitTests/Test-Engine/ConsoleScope.h"
#include "UnitTests/Test-Engine/XMLTestHelpers.h"
#include "../../../Assets/Shaders/glsl/common/renderClock.cmn"
#include "../../../Assets/Shaders/glsl/common/vegetationWind.cmn"
#include "../../../Assets/Shaders/glsl/common/vegetationCanopy.cmn"
#include "../../../Assets/Shaders/glsl/common/terrainTessellation.cmn"

#include <chrono>
#include <glm/common.hpp>
#include <sstream>

namespace Divide
{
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

    TEST_CASE("Tree wind animates near trees only and pads their culling bounds for every part of the motion", "[vegetation][wind]")
    {
        CHECK_FALSE(TREE_WIND_ANIMATED(1u, 0.f));
        CHECK_FALSE(TREE_WIND_ANIMATED(1u, -0.5f));
        CHECK(TREE_WIND_ANIMATED(1u, 0.01f));
        CHECK_FALSE(TREE_WIND_ANIMATED(2u, 20.f));

        // Turned upside down by its model rotation, the mesh's lowest point becomes its top.
        const BoundingBox meshBounds{float3{-2.6f, -13.f, -2.3f}, float3{2.7f, 0.1f, 3.4f}};
        CHECK(VegetationTreeHeight(meshBounds, quatf{}) == Catch::Approx(0.1f));
        const F32 height = VegetationTreeHeight(meshBounds, quatf(WORLD_X_AXIS, Angle::to_RADIANS(Angle::DEGREES_F(180.f))));
        CHECK(height == Catch::Approx(13.f));
        const F32 cullRadius = VegetationTreeCullRadius(meshBounds);
        CHECK(height <= cullRadius);

        // Still air and still trees need no padding
        TreeWindSettings still{};
        still._lean = still._sway = still._branch = still._flutter = 0.f;
        CHECK(TreeWindPadding(still) == 0.f);
        CHECK(VegetationTreeReach(cullRadius, 1.f, 1.f, -1.f, TreeWindPadding(still)) == Catch::Approx(cullRadius));

        // The wind moves every part of a tree along, across and up the wind at once. Trees are no taller than their
        // cull radius, so half the padding must cover the furthest each part goes for the limpest tree: the trunk's lean
        // and sway, a limb with both beats at their peak and a leaf trembling along all three axes.
        const TreeWindSettings settings{};
        const F32 padding = TreeWindPadding(settings);
        const F32 furthest = settings._lean * (1.f + settings._variety) +
                             settings._sway * std::sqrt(1.f + 0.5f * 0.5f) +
                             settings._branch * std::sqrt(1.f + 0.5f * 0.5f + 0.18f * 0.18f) +
                             settings._flutter * std::sqrt(3.f);
        CHECK(padding >= 2.f * furthest);
        // A tree tuned to flutter hard is padded for it too
        TreeWindSettings trembling = settings;
        trembling._flutter = TreeWindSettings::MAX_SHARE;
        CHECK(TreeWindPadding(trembling) - padding >= 2.f * std::sqrt(3.f) * (trembling._flutter - settings._flutter));
        CHECK(VegetationTreeReach(cullRadius, 1.f, 0.f, 0.f, padding) == Catch::Approx(cullRadius));
        for (const float2 wind : {float2{0.1f, 0.7f}, float2{1.f, -1.f}})
        {
            for (const F32 scale : {0.05f, 1.f, 8.f})
            {
                CHECK(VegetationTreeReach(cullRadius, scale, wind.x, wind.y, padding) >= (cullRadius + height * furthest * wind.length()) * scale);
            }
        }

        // Each part of the motion widens the padding
        for (F32 TreeWindSettings::* amplitude : {&TreeWindSettings::_lean, &TreeWindSettings::_sway, &TreeWindSettings::_branch, &TreeWindSettings::_flutter, &TreeWindSettings::_variety})
        {
            TreeWindSettings wider = settings;
            wider.*amplitude += 0.05f;
            CHECK(TreeWindPadding(wider) > padding);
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

        GrassWindSettings still{};
        still._lean = still._sway = still._flutter = 0.f;
        CHECK(GrassWindMaxTurn(still) == 0.f);

        // A card's lean, its sway and its flutter turn the same way at their extremes
        const GrassWindSettings settings{};
        const F32 maxTurn = GrassWindMaxTurn(settings);
        const F32 tipTurn = Angle::to_RADIANS(Angle::DEGREES_F{settings._lean * (1.f + settings._variety) + settings._sway + settings._flutter}).value;
        CHECK(maxTurn >= tipTurn);
        for (F32 GrassWindSettings::* amplitude : {&GrassWindSettings::_lean, &GrassWindSettings::_sway, &GrassWindSettings::_flutter, &GrassWindSettings::_variety})
        {
            GrassWindSettings wider = settings;
            wider.*amplitude += 0.25f;
            CHECK(GrassWindMaxTurn(wider) > maxTurn);
        }

        const float4 grassExtents{1.f, 1.f, 1.f, 1.6f};
        for (const float2 wind : {float2{0.1f, 0.7f}, float2{1.f, -1.f}, float2{0.f, 1.f}, float2{0.f, 0.f}})
        {
            // The bounds pad for the wind's turn on top of the view lean, as the cull shader does
            const F32 swayFactor = VegetationGrassSwayFactor(wind.x, wind.y, maxTurn);
            CHECK(swayFactor == Catch::Approx(GRASS_BEND_REACH(maxTurn * wind.length() + GRASS_VIEW_LEAN_TURN)));
            CHECK(swayFactor >= VegetationGrassSwayFactor(wind.x, wind.y, 0.f));
            for (const F32 scale : {0.25f, 1.f, 3.f})
            {
                CHECK(VegetationGrassReach(grassExtents, scale, wind.x, wind.y, maxTurn) >= grassExtents.w * scale * (1.f + swayFactor));
            }
        }
    }

    TEST_CASE("The grass wind reaches the shader in radians with an ordered blade fade", "[vegetation][wind]")
    {
        GrassWindSettings settings{};
        settings._lean = 90.f;
        settings._sway = 45.f;
        settings._flutter = 30.f;
        const GrassWindUniforms packed = PackGrassWind(settings, 20.f, 10.f);
        CHECK(packed[0].x == Catch::Approx(std::numbers::pi_v<F32> * 0.5f));
        CHECK(packed[0].y == Catch::Approx(settings._calm));
        CHECK(packed[0].z == Catch::Approx(std::numbers::pi_v<F32> * 0.25f));
        CHECK(packed[0].w == Catch::Approx(std::numbers::pi_v<F32> / 6.f));
        CHECK(packed[1] == float4{settings._swayFrequency, settings._flutterFrequency, settings._variety, settings._lullSway});
        CHECK(packed[2].x == Catch::Approx(settings._stiffness));
        CHECK(packed[2].y == Catch::Approx(settings._gustHighlight));
        // The shader divides by the fade's length
        CHECK(packed[2].z == Catch::Approx(20.f));
        CHECK(packed[2].w > packed[2].z);
    }

    TEST_CASE("Vegetation wind tuning defaults when absent, clamps values out of range and changes the descriptor hash", "[terrain][vegetation][serialization]")
    {
        const GrassWindSettings grassDefaults{};
        const TreeWindSettings treeDefaults{};

        SECTION("A descriptor without the elements keeps every default")
        {
            XML::Document node;
            CHECK(ReadGrassWind(node.root(), "test") == grassDefaults);
            CHECK(ReadTreeWind(node.root(), "test") == treeDefaults);
        }

        SECTION("Present values replace the defaults and absent ones keep them")
        {
            XML::Document node;
            UnitTests::PutXML(node.root(), "grassWind@lean", 20.f);
            UnitTests::PutXML(node.root(), "grassWind@calm", 0.5f);
            UnitTests::PutXML(node.root(), "grassWind@sway", 3.f);
            UnitTests::PutXML(node.root(), "grassWind@swayFrequency", 1.25f);
            UnitTests::PutXML(node.root(), "grassWind@flutter", 0.75f);
            UnitTests::PutXML(node.root(), "grassWind@flutterFrequency", 3.5f);
            UnitTests::PutXML(node.root(), "grassWind@lullSway", 0.1f);
            UnitTests::PutXML(node.root(), "grassWind@variety", 0.6f);
            UnitTests::PutXML(node.root(), "grassWind@stiffness", 0.2f);
            UnitTests::PutXML(node.root(), "grassWind@gustHighlight", 0.3f);
            const GrassWindSettings grass = ReadGrassWind(node.root(), "test");
            CHECK(grass._lean == Catch::Approx(20.f));
            CHECK(grass._calm == Catch::Approx(0.5f));
            CHECK(grass._sway == Catch::Approx(3.f));
            CHECK(grass._swayFrequency == Catch::Approx(1.25f));
            CHECK(grass._flutter == Catch::Approx(0.75f));
            CHECK(grass._flutterFrequency == Catch::Approx(3.5f));
            CHECK(grass._lullSway == Catch::Approx(0.1f));
            CHECK(grass._variety == Catch::Approx(0.6f));
            CHECK(grass._stiffness == Catch::Approx(0.2f));
            CHECK(grass._gustHighlight == Catch::Approx(0.3f));
            CHECK(ReadTreeWind(node.root(), "test") == treeDefaults);

            UnitTests::PutXML(node.root(), "treeWind@lean", 0.05f);
            UnitTests::PutXML(node.root(), "treeWind@calm", 0.4f);
            UnitTests::PutXML(node.root(), "treeWind@sway", 0.02f);
            UnitTests::PutXML(node.root(), "treeWind@swayFrequency", 0.5f);
            UnitTests::PutXML(node.root(), "treeWind@branch", 0.01f);
            UnitTests::PutXML(node.root(), "treeWind@branchFrequency", 1.5f);
            UnitTests::PutXML(node.root(), "treeWind@flutter", 0.004f);
            UnitTests::PutXML(node.root(), "treeWind@flutterFrequency", 4.f);
            UnitTests::PutXML(node.root(), "treeWind@variety", 0.1f);
            const TreeWindSettings trees = ReadTreeWind(node.root(), "test");
            CHECK(trees._lean == Catch::Approx(0.05f));
            CHECK(trees._calm == Catch::Approx(0.4f));
            CHECK(trees._sway == Catch::Approx(0.02f));
            CHECK(trees._swayFrequency == Catch::Approx(0.5f));
            CHECK(trees._branch == Catch::Approx(0.01f));
            CHECK(trees._branchFrequency == Catch::Approx(1.5f));
            CHECK(trees._flutter == Catch::Approx(0.004f));
            CHECK(trees._flutterFrequency == Catch::Approx(4.f));
            CHECK(trees._variety == Catch::Approx(0.1f));

            UnitTests::PutXML(node.root(), "grassWind@sway", "strong");
            CHECK(ReadGrassWind(node.root(), "test")._sway == Catch::Approx(grassDefaults._sway));
        }

        SECTION("Values out of range are clamped")
        {
            XML::Document node;
            UnitTests::PutXML(node.root(), "grassWind@lean", 400.f);
            UnitTests::PutXML(node.root(), "grassWind@sway", -3.f);
            UnitTests::PutXML(node.root(), "grassWind@swayFrequency", 0.f);
            UnitTests::PutXML(node.root(), "grassWind@flutterFrequency", 100.f);
            UnitTests::PutXML(node.root(), "grassWind@variety", 5.f);
            UnitTests::PutXML(node.root(), "grassWind@stiffness", 2.f);
            UnitTests::PutXML(node.root(), "treeWind@lean", 3.f);
            UnitTests::PutXML(node.root(), "treeWind@branchFrequency", -1.f);
            UnitTests::PutXML(node.root(), "treeWind@variety", 1.f);
            const GrassWindSettings grass = ReadGrassWind(node.root(), "test");
            CHECK(grass._lean == Catch::Approx(GrassWindSettings::MAX_TURN_DEGREES));
            CHECK(grass._sway == Catch::Approx(0.f));
            CHECK(grass._swayFrequency == Catch::Approx(GrassWindSettings::MIN_FREQUENCY));
            CHECK(grass._flutterFrequency == Catch::Approx(GrassWindSettings::MAX_FREQUENCY));
            CHECK(grass._variety == Catch::Approx(GrassWindSettings::MAX_VARIETY));
            CHECK(grass._stiffness == Catch::Approx(1.f));
            const TreeWindSettings trees = ReadTreeWind(node.root(), "test");
            CHECK(trees._lean == Catch::Approx(TreeWindSettings::MAX_SHARE));
            CHECK(trees._branchFrequency == Catch::Approx(TreeWindSettings::MIN_FREQUENCY));
            CHECK(trees._variety == Catch::Approx(TreeWindSettings::MAX_VARIETY));
        }

        SECTION("Every field takes part in the hash")
        {
            const auto hashOf = [](const GrassWindSettings& grass, const TreeWindSettings& trees)
            {
                size_t hash = 17u;
                HashVegetationWind(hash, grass, trees);
                return hash;
            };
            const size_t baseHash = hashOf(grassDefaults, treeDefaults);
            for (F32 GrassWindSettings::* field : {&GrassWindSettings::_lean, &GrassWindSettings::_calm, &GrassWindSettings::_sway,
                                                    &GrassWindSettings::_swayFrequency, &GrassWindSettings::_flutter,
                                                    &GrassWindSettings::_flutterFrequency, &GrassWindSettings::_lullSway,
                                                    &GrassWindSettings::_variety, &GrassWindSettings::_stiffness, &GrassWindSettings::_gustHighlight})
            {
                GrassWindSettings changed = grassDefaults;
                changed.*field += 0.125f;
                CHECK(hashOf(changed, treeDefaults) != baseHash);
            }
            for (F32 TreeWindSettings::* field : {&TreeWindSettings::_lean, &TreeWindSettings::_calm, &TreeWindSettings::_sway,
                                                   &TreeWindSettings::_swayFrequency, &TreeWindSettings::_branch,
                                                   &TreeWindSettings::_branchFrequency, &TreeWindSettings::_flutter,
                                                   &TreeWindSettings::_flutterFrequency, &TreeWindSettings::_variety})
            {
                TreeWindSettings changed = treeDefaults;
                changed.*field += 0.125f;
                CHECK(hashOf(grassDefaults, changed) != baseHash);
            }
        }
    }

    TEST_CASE("Tree mesh ground and moss settings default to none, clamp values out of range and change the descriptor hash", "[terrain][vegetation][serialization]")
    {
        const TreeSurfaceSettings none{};

        XML::Document node;
        CHECK(ReadTreeSurface(node.root(), "test") == none);
        CHECK(ReadTreeMoss(node.root(), "test")._colourMap.empty());
        CHECK(ReadTreeMoss(node.root(), "test")._tileSize > 0.f);

        UnitTests::PutXML(node.root(), "treeMesh1@ground", 0.35f);
        UnitTests::PutXML(node.root(), "treeMesh1@moss", 0.6f);
        UnitTests::PutXML(node.root(), "treeMesh2@ground", -1.f);
        UnitTests::PutXML(node.root(), "treeMesh2@moss", 4.f);
        UnitTests::PutXML(node.root(), "treeMoss@surface", string{"surface.png"});
        UnitTests::PutXML(node.root(), "treeMoss@tile", 0.f);

        const TreeSurfaceSettings surface = ReadTreeSurface(node.root().child("treeMesh1"), "test");
        CHECK(surface._groundHeight == Catch::Approx(0.35f));
        CHECK(surface._moss == Catch::Approx(0.6f));

        const TreeSurfaceSettings clamped = ReadTreeSurface(node.root().child("treeMesh2"), "test");
        CHECK(clamped._groundHeight == Catch::Approx(0.f));
        CHECK(clamped._moss == Catch::Approx(1.f));

        const TreeMossSettings moss = ReadTreeMoss(node.root(), "test");
        CHECK(moss._surfaceMap == "surface.png");
        CHECK(moss._tileSize > 0.f);

        TerrainDescriptor plain{};
        TerrainDescriptor grounded{};
        grounded._treeSurfaces[3] = surface;
        TerrainDescriptor mossy{};
        mossy._treeMoss = moss;
        CHECK(GetHash(plain) != GetHash(grounded));
        CHECK(GetHash(plain) != GetHash(mossy));
    }

    TEST_CASE("Scene wind gusts round-trip, default when absent and correct invalid values", "[scene][wind][serialization]")
    {
        const WindGustSettings defaults{};

        XML::Document empty;
        CHECK(LoadWindGustSettings(empty.root()) == defaults);

        WindGustSettings settings{};
        settings._size = 40.f;
        settings._stretch = 3.f;
        settings._speed = 6.5f;
        settings._coverage = 0.3f;
        settings._softness = 0.7f;
        XML::Document tree;
        UnitTests::PutXML(tree.root(), "wind.windSpeed", 2.f);
        SaveWindGustSettings(tree.root(), settings);
        CHECK(LoadWindGustSettings(tree.root()) == settings);
        CHECK(UnitTests::GetXML<F32>(tree.root(), "wind.windSpeed") == Catch::Approx(2.f));

        UnitTests::PutXML(tree.root(), "wind.gustSize", 0.f);
        UnitTests::PutXML(tree.root(), "wind.gustStretch", 100.f);
        UnitTests::PutXML(tree.root(), "wind.gustSpeed", -4.f);
        UnitTests::PutXML(tree.root(), "wind.gustCoverage", 1.5f);
        UnitTests::PutXML(tree.root(), "wind.gustSoftness", 0.f);
        const WindGustSettings corrected = LoadWindGustSettings(tree.root());
        CHECK(corrected._size == Catch::Approx(WindGustSettings::MIN_SIZE));
        CHECK(corrected._stretch == Catch::Approx(WindGustSettings::MAX_STRETCH));
        CHECK(corrected._speed == Catch::Approx(0.f));
        CHECK(corrected._coverage == Catch::Approx(1.f));
        CHECK(corrected._softness == Catch::Approx(WindGustSettings::MIN_SOFTNESS));

        WindGustSettings broken{};
        broken._size = std::numeric_limits<F32>::quiet_NaN();
        CHECK(SanitizeWindGustSettings(broken)._size == Catch::Approx(defaults._size));

        // The wind speed is a rate: it cannot run backwards, and still air is a valid speed
        CHECK(SanitizeWindSpeed(2.5f) == 2.5f);
        CHECK(SanitizeWindSpeed(0.f) == 0.f);
        CHECK(SanitizeWindSpeed(-3.f) == 0.f);
        CHECK(SanitizeWindSpeed(std::numeric_limits<F32>::infinity()) == DEFAULT_WIND_SPEED);
        CHECK(SanitizeWindSpeed(std::numeric_limits<F32>::quiet_NaN()) == DEFAULT_WIND_SPEED);
        // Values set after the load, from a script or the editor, are corrected the same way before shaders read them
        CHECK(ValidWindSpeed(2.5f) == 2.5f);
        CHECK(ValidWindSpeed(-3.f) == 0.f);
        CHECK(ValidWindSpeed(std::numeric_limits<F32>::quiet_NaN()) == DEFAULT_WIND_SPEED);

        // Wider coverage starts the gusts at lower noise values, and the rise always has a width to divide by
        WindGustSettings sparse = defaults;
        sparse._coverage = 0.2f;
        WindGustSettings wide = defaults;
        wide._coverage = 0.8f;
        CHECK(PackWindGusts(wide)._range.x < PackWindGusts(sparse)._range.x);
        CHECK(PackWindGusts(corrected)._range.y > PackWindGusts(corrected)._range.x);
        CHECK(PackWindGusts(settings)._gust.x == Catch::Approx(1.f / 40.f));
        CHECK(PackWindGusts(settings)._gust.y == Catch::Approx(1.f / 120.f));
        CHECK(PackWindGusts(settings)._gust.z == Catch::Approx(6.5f / 40.f));
    }

    TEST_CASE("Render time follows the interpolated simulation between ticks and holds while frozen", "[scene][wind][fixed_step]")
    {
        constexpr U64 tick = 33'333u;
        constexpr U64 elapsed = 10u * tick;
        STATIC_REQUIRE(RenderGameTimeUS(elapsed, tick, 1.0, false) == elapsed);
        STATIC_REQUIRE(RenderGameTimeUS(elapsed, tick, 0.0, false) == elapsed - tick);
        STATIC_REQUIRE(RenderGameTimeUS(elapsed, tick, 0.5, false) == elapsed - tick / 2u);
        STATIC_REQUIRE(RenderGameTimeUS(elapsed, tick, 0.25, true) == elapsed);
        // Out-of-range factors stay inside the last tick and time never runs backwards past zero
        STATIC_REQUIRE(RenderGameTimeUS(elapsed, tick, 7.0, false) == elapsed);
        STATIC_REQUIRE(RenderGameTimeUS(elapsed, tick, -2.0, false) == elapsed - tick);
        STATIC_REQUIRE(RenderGameTimeUS(0u, tick, 0.0, false) == 0u);

        // Frames between two ticks advance, and the next tick continues from where they stopped
        U64 previous = 0u;
        for (U64 ticks = 1u; ticks <= 3u; ++ticks)
        {
            for (const D64 alpha : {0.25, 0.5, 0.75, 1.0})
            {
                const U64 now = RenderGameTimeUS(ticks * tick, tick, alpha, false);
                CHECK(now > previous);
                previous = now;
            }
        }
    }

    TEST_CASE("The render clock stays precise however long a scene runs and restarts where shaders expect", "[scene][wind][fixed_step]")
    {
        STATIC_REQUIRE(to_F32(RENDER_CLOCK_PERIOD_US) / 1'000'000.f == RENDER_CLOCK_PERIOD);
        constexpr F32 period = RENDER_CLOCK_PERIOD;
        constexpr U64 frame = 4'000u;
        // Seconds between two clock values, the short way round the period
        const auto elapsed = [](const F32 from, const F32 to)
        {
            const F32 forward = to - from;
            return forward < -0.5f * period ? forward + period : forward;
        };

        for (const U64 hours : {0ull, 10ull, 1000ull})
        {
            // Start a little before a restart, so every run crosses one
            const U64 start = (hours * 3600ull * 1'000'000ull / RENDER_CLOCK_PERIOD_US + 1ull) * RENDER_CLOCK_PERIOD_US - 20ull * frame;
            F32 previous = RenderClockSeconds(start);
            for (U64 step = 1u; step <= 40u; ++step)
            {
                const F32 now = RenderClockSeconds(start + step * frame);
                CHECK(now >= 0.f);
                CHECK(now <= period);
                // Every frame advances the clock by its own length: no stall and no jump, across the restart too
                CHECK(elapsed(previous, now) == Catch::Approx(0.004f).margin(0.0005f));
                previous = now;
            }
        }
        CHECK(RenderClockSeconds(RENDER_CLOCK_PERIOD_US) == 0.f);
        CHECK(RenderClockSeconds(1000ull * 3600ull * 1'000'000ull + 500'000u) == Catch::Approx(RenderClockSeconds(1000ull * 3600ull * 1'000'000ull) + 0.5f).margin(0.0005f));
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
        // A wind speed of zero only stops the gusts travelling: trees still sway in a wind that has a direction
        CHECK(state.update(6u, 16667u, float3{0.3f, 0.5f, 0.f}, true));
        CHECK(state.update(7u, 16667u, float3{0.3f, 0.5f, 0.f}, true));
        // Still air has no direction, whatever its speed
        CHECK(state.update(8u, 16667u, float3{0.f, 0.f, 3.f}, true));
        CHECK_FALSE(state.update(9u, 16667u, float3{0.f, 0.f, 3.f}, true));
        // Switching the animation off and on redraws once each way, at any wind speed
        CHECK(state.update(10u, 16667u, float3{0.3f, 0.5f, 0.f}, true));
        CHECK(state.update(11u, 16667u, float3{0.3f, 0.5f, 0.f}, false));
        CHECK_FALSE(state.update(12u, 16667u, float3{0.3f, 0.5f, 0.f}, false));
        CHECK(state.update(13u, 0u, float3{0.3f, 0.5f, 0.f}, true));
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
        CHECK( TREE_WIND_ENABLED( 1.99f ) ); // The fraction holds the shade of the crowns overhead
        CHECK_FALSE( TREE_WIND_ENABLED( 0.99f ) );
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

        SECTION( "The cover layer follows the painted layers and takes the share each one gives" )
        {
            AddVariable( descriptor, "red0_mat", "grass" );
            AddVariable( descriptor, "blue1_mat", "cliffs" );
            CHECK_FALSE( BuildTerrainChannelLookup( descriptor ).contains( "layer / 4u == 2u" ) );

            XML::Document alphaMaps;
            REQUIRE( alphaMaps.parse( "<alphaMaps><tileFactor material='1' channel='2' cover='0.25'/>"
                                      "<coverLayer s='3' t='0.5' startOpenness='0.5' fullOpenness='0.8' dryness='0.5' brightness='0.25'>leaves</coverLayer></alphaMaps>",
                                      XML::Whitespace::TRIM, "cover layer" ) );
            descriptor._coverLayer = ReadTerrainCoverLayer( alphaMaps.root().child( "alphaMaps" ), "test" );
            CHECK( descriptor._coverLayer._tileFactors == float2{ 3.f, 1.f } );
            CHECK( descriptor._coverLayer._openness.y < descriptor._coverLayer._openness.x );
            CHECK( descriptor._coverLayer._variation == float2{ 0.5f, 0.25f } );

            CHECK( TerrainSliceMaterials( descriptor ) == vector<string>{ "grass", "cliffs", "leaves" } );
            const string lookup = BuildTerrainChannelLookup( descriptor );
            CHECK( lookup.contains( "if ( layer / 4u == 2u ) return 2u;" ) );
            CHECK( lookup.contains( "if ( blendMap == 1 ) return vec4( 1.000, 1.000, 0.250, 1.000 )" ) );

            // A cover layer that is painted too shares its slice
            descriptor._coverLayer._material = "cliffs";
            CHECK( TerrainSliceMaterials( descriptor ) == vector<string>{ "grass", "cliffs" } );
            CHECK( BuildTerrainChannelLookup( descriptor ).contains( "if ( layer / 4u == 2u ) return 1u;" ) );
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
                child.setAttribute( "heightScale", 0.6f );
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
                CHECK( clutter[i]._heightScale == Catch::Approx( 0.6f ) );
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

        SECTION( "A tiny patch size becomes the smallest one, and zero stays off" )
        {
            XML::Document node;
            addClutter( node.root(), "tiny.png" ).setAttribute( "patchSize", 0.000001f );
            addClutter( node.root(), "off.png" ).setAttribute( "patchSize", 0.f );
            REQUIRE( ParseGrassClutter( node.root(), clutter, "test" ) );
            REQUIRE( clutter.size() == 2u );
            CHECK( clutter[0]._patchSize == GrassClutterEntry::MIN_PATCH_SIZE );
            CHECK( clutter[1]._patchSize == 0.f );
        }

        SECTION( "A card reads its own sheen and has none without one" )
        {
            XML::Document node;
            addClutter( node.root(), "plain.png" );
            const XML::Node shiny = addClutter( node.root(), "shiny.png" );
            shiny.setAttribute( "sheen", 0.4f );
            shiny.setAttribute( "sheenRoughness", 0.7f );
            shiny.setAttribute( "sheenTint", 0.2f );
            REQUIRE( ParseGrassClutter( node.root(), clutter, "test" ) );
            REQUIRE( clutter.size() == 2u );
            CHECK( clutter[0]._sheen._strength == 0.f );
            CHECK( clutter[1]._sheen._strength == Catch::Approx( 0.4f ) );
            CHECK( clutter[1]._sheen._roughness == Catch::Approx( 0.7f ) );
            CHECK( clutter[1]._sheen._tint == Catch::Approx( 0.2f ) );
        }

        SECTION( "A card lies flat only when it says so, and stays upright when it says something else" )
        {
            XML::Document node;
            addClutter( node.root(), "upright.png" );
            addClutter( node.root(), "flat.png" ).setAttribute( "flat", "true" );
            addClutter( node.root(), "standing.png" ).setAttribute( "flat", "false" );
            addClutter( node.root(), "sideways.png" ).setAttribute( "flat", "sideways" );
            REQUIRE( ParseGrassClutter( node.root(), clutter, "test" ) );
            REQUIRE( clutter.size() == 4u );
            CHECK_FALSE( clutter[0]._liesFlat );
            CHECK( clutter[1]._liesFlat );
            CHECK_FALSE( clutter[2]._liesFlat );
            CHECK_FALSE( clutter[3]._liesFlat );
        }

        SECTION( "Cards keep their shares when those add up to more than every placement, because rules can keep the cards apart" )
        {
            XML::Document node;
            addClutter( node.root(), "a.png" ).setAttribute( "share", 0.9f );
            addClutter( node.root(), "b.png" ).setAttribute( "share", 0.3f );
            REQUIRE( ParseGrassClutter( node.root(), clutter, "test" ) );
            REQUIRE( clutter.size() == 2u );
            CHECK( clutter[0]._share == Catch::Approx( 0.9f ) );
            CHECK( clutter[1]._share == Catch::Approx( 0.3f ) );
        }
    }

    TEST_CASE( "Grass layers have no sheen unless the descriptor gives them one", "[terrain][vegetation]" )
    {
        SECTION( "A layer without sheen attributes is off" )
        {
            XML::Document node;
            const GrassLayerSheen sheen = ReadGrassLayerSheen( node.root().appendChild( "grassBillboard1" ), "test" );
            CHECK( sheen._strength == 0.f );
            CHECK( sheen._roughness >= GrassLayerSheen::MIN_ROUGHNESS );
            CHECK( sheen._roughness <= 1.f );
            CHECK_FALSE( GrassSheenEnabled( GrassLayerSheens{} ) );
        }

        SECTION( "Out-of-range sheen tuning is clamped" )
        {
            XML::Document node;
            const XML::Node layer = node.root().appendChild( "grassBillboard1" );
            layer.setAttribute( "sheen", 3.f );
            layer.setAttribute( "sheenRoughness", 0.f );
            layer.setAttribute( "sheenTint", -1.f );
            const GrassLayerSheen sheen = ReadGrassLayerSheen( layer, "test" );
            CHECK( sheen._strength == 1.f );
            CHECK( sheen._roughness == Catch::Approx( GrassLayerSheen::MIN_ROUGHNESS ) );
            CHECK( sheen._tint == 0.f );
        }

        SECTION( "Each sheen follows its billboard or card to its layer in the arrays" )
        {
            TerrainDescriptor descriptor;
            Init( descriptor, "GrassSheenLayers" );
            // Billboards 2 and 3 are not named, so billboard 4 draws from layer 1 and the card from layer 2
            AddVariable( descriptor, "grassBillboard1", "a.png" );
            AddVariable( descriptor, "grassBillboard4", "d.png" );
            descriptor._grassSheen[1]._strength = 0.9f;
            descriptor._grassSheen[3] = GrassLayerSheen{ ._strength = 0.5f, ._roughness = 0.8f, ._tint = 0.1f };
            descriptor._grassClutter.push_back( GrassClutterEntry{ ._albedo = "f.png", ._sheen = GrassLayerSheen{ ._strength = 0.25f } } );

            const GrassBillboardLists lists = BuildGrassBillboardLists( descriptor );
            CHECK( lists._sheen[0]._strength == 0.f );
            CHECK( lists._sheen[1]._strength == 0.5f );
            CHECK( lists._sheen[1]._roughness == 0.8f );
            CHECK( lists._sheen[2]._strength == 0.25f );
            CHECK( lists._sheen[3]._strength == 0.f );
            CHECK( GrassSheenEnabled( lists._sheen ) );

            const GrassLayerSheenData data = BuildGrassLayerSheenData( lists._sheen );
            CHECK( data[1] == float4{ 0.5f, 0.8f, 0.1f, 0.f } );
            CHECK( data[0].x == 0.f );
        }

        SECTION( "Without clutter the layers past the last billboard take its sheen, as they draw it" )
        {
            TerrainDescriptor descriptor;
            Init( descriptor, "GrassSheenSkippedSlots" );
            AddVariable( descriptor, "grassBillboard1", "a.png" );
            AddVariable( descriptor, "grassBillboard4", "d.png" );
            // Slot 2 names no billboard, so its sheen belongs to no layer
            descriptor._grassSheen[1] = GrassLayerSheen{ ._strength = 0.9f };
            descriptor._grassSheen[3] = GrassLayerSheen{ ._strength = 0.5f };

            const GrassBillboardLists lists = BuildGrassBillboardLists( descriptor );
            CHECK( lists._sheen[0]._strength == 0.f );
            CHECK( lists._sheen[1]._strength == 0.5f );
            CHECK( lists._sheen[2]._strength == 0.5f );
            CHECK( lists._sheen[3]._strength == 0.5f );
            CHECK( lists._sheen[4]._strength == 0.f );
        }
    }

    TEST_CASE( "Only settings that place grass rename its placement caches", "[vegetation]" )
    {
        VegetationDescriptor descriptor{};
        descriptor.grassClutter.push_back( GrassClutterCard{ ._share = 0.2f, ._scale = 0.7f, ._patchSize = 9.f, ._layer = 4u } );
        const U64 placed = VegetationGrassPlacementHash( descriptor );

        SECTION( "How a placed clump is drawn keeps the caches" )
        {
            VegetationDescriptor shaded = descriptor;
            shaded.grassSheen[0] = GrassLayerSheen{ ._strength = 0.4f, ._roughness = 0.5f, ._tint = 1.f };
            shaded.grassSheen[4]._strength = 0.2f;
            shaded.grassHeightScales.set( 0.6f );
            shaded.grassClutter[0]._heightScale = 0.5f;
            shaded.grassClutter[0]._bend = 0.25f;
            shaded.grassGroundBlend._rootStrength = 0.1f;
            shaded.grassCameraPush._radius = 3.f;
            shaded.grassWind._lean = 10.f;
            shaded.grassWind._gustHighlight = 0.1f;
            shaded.treeWind._sway = 0.01f;
            shaded.grassPlacement._upright = 0.9f;
            shaded.grassPlacement._tuft = 0.8f;
            CHECK( VegetationGrassPlacementHash( shaded ) == placed );
        }

        SECTION( "Where clumps stand, which card they draw and how large they are renames them" )
        {
            const auto renames = [&descriptor, placed]( const auto change )
            {
                VegetationDescriptor moved = descriptor;
                change( moved );
                return VegetationGrassPlacementHash( moved ) != placed;
            };
            CHECK( renames( []( VegetationDescriptor& moved ) { moved.grassScales.y = 0.5f; } ) );
            CHECK( renames( []( VegetationDescriptor& moved ) { moved.grassClutter[0]._share = 0.3f; } ) );
            CHECK( renames( []( VegetationDescriptor& moved ) { moved.grassClutter[0]._scale = 0.6f; } ) );
            CHECK( renames( []( VegetationDescriptor& moved ) { moved.grassPlacement._jitter = 0.2f; } ) );
            CHECK( renames( []( VegetationDescriptor& moved ) { moved.grassPlacement._density = 1.5f; } ) );
            CHECK( renames( []( VegetationDescriptor& moved ) { moved.placementSeed = 7u; } ) );
            CHECK( renames( []( VegetationDescriptor& moved ) { moved.grassClutter[0]._liesFlat = true; } ) );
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

        SECTION( "A layer takes the settings of the billboard it draws, whichever slot named it" )
        {
            // Slots 2 and 3 carry settings but name no billboard, as a descriptor edited down to two billboards does
            AddVariableF( descriptor, "grassScale1", 0.5f );
            AddVariableF( descriptor, "grassScale2", 7.f );
            AddVariableF( descriptor, "grassScale3", 9.f );
            AddVariableF( descriptor, "grassScale4", 2.f );
            AddVariableF( descriptor, "grassLean1", 1.f );
            AddVariableF( descriptor, "grassLean2", 0.7f );
            AddVariableF( descriptor, "grassLean3", 0.9f );
            AddVariableF( descriptor, "grassLean4", 0.25f );
            AddVariableF( descriptor, "grassHeightScale1", 0.6f );
            AddVariableF( descriptor, "grassHeightScale2", 1.7f );
            AddVariableF( descriptor, "grassHeightScale3", 1.9f );
            AddVariableF( descriptor, "grassHeightScale4", 0.8f );
            const GrassBillboardLists lists = BuildGrassBillboardLists( descriptor );
            // Billboard 4 draws from layer 1. A clump rolled past it draws it too, so the later layers repeat it.
            CHECK( lists._scales == float4{ 0.5f, 2.f, 2.f, 2.f } );
            CHECK( lists._leans == float4{ 1.f, 0.25f, 0.25f, 0.25f } );
            CHECK( lists._heightScales == float4{ 0.6f, 0.8f, 0.8f, 0.8f } );
            // The shader reads layer 1 for billboard 4's cards
            CHECK( BuildGrassLayerHeights( lists._heightScales, {} )[0].y == 0.8f );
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

        SECTION( "Later cards give way where the shares pass one" )
        {
            const std::array<F32, 3u> crowded{ 0.7f, 0.6f, 0.5f };
            CHECK( GrassClutterPick( crowded, 0.69f ) == 0u );
            CHECK( GrassClutterPick( crowded, 0.71f ) == 1u );
            CHECK( GrassClutterPick( crowded, 0.999f ) == 1u );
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

    TEST_CASE( "Vegetation placement draws are the same on every run and platform", "[vegetation][placement]" )
    {
        SECTION( "The generator gives the reference SplitMix64 sequence" )
        {
            VegetationPlacementRandom random( 0u );
            CHECK( random.next() == 0xE220A8397B1DCDAFull );
            CHECK( random.next() == 0x6E789E6AA1B965F4ull );
            CHECK( random.next() == 0x06C45D188009454Full );
        }

        SECTION( "A unit draw is the top 24 bits of the next value, so it is exact and below one" )
        {
            VegetationPlacementRandom random( 0u );
            CHECK( random.unit() == to_F32( 0xE220A8u ) / 16777216.f );
            for ( U32 i = 0u; i < 4096u; ++i )
            {
                const F32 unit = random.unit();
                REQUIRE( unit >= 0.f );
                REQUIRE( unit < 1.f );
                const F32 signedUnit = random.signedUnit();
                REQUIRE( signedUnit >= -1.f );
                REQUIRE( signedUnit < 1.f );
                REQUIRE( random.below( 7u ) < 7u );
            }
            CHECK( random.below( 0u ) == 0u );
        }

        SECTION( "A weighted pick follows the weights and never lands on an empty one" )
        {
            const std::array<F32, 4u> weights{ 1.f, 0.f, 3.f, -2.f };
            std::array<U32, 4u> counts{};
            VegetationPlacementRandom random( 42u );
            constexpr U32 PICK_COUNT = 8000u;
            for ( U32 i = 0u; i < PICK_COUNT; ++i )
            {
                const size_t pick = random.pick( weights );
                REQUIRE( pick < weights.size() );
                ++counts[pick];
            }
            CHECK( counts[1] == 0u );
            CHECK( counts[3] == 0u );
            CHECK( to_F32( counts[0] ) / PICK_COUNT == Catch::Approx( 0.25f ).margin( 0.03f ) );
            CHECK( to_F32( counts[2] ) / PICK_COUNT == Catch::Approx( 0.75f ).margin( 0.03f ) );

            const std::array<F32, 2u> none{ 0.f, -1.f };
            CHECK( random.pick( none ) == none.size() );
            CHECK( random.pick( {} ) == 0u );
        }
    }

    TEST_CASE( "A chunk's placement follows from the terrain's seed, the chunk and the kind of vegetation alone", "[vegetation][placement]" )
    {
        VegetationDescriptor descriptor{};
        descriptor.grassScales.set( 0.8f, 1.f, 0.65f, 0.9f );
        descriptor.grassClutter.push_back( GrassClutterCard{ ._share = 0.2f, ._scale = 0.7f, ._patchSize = 9.f, ._layer = 4u } );
        descriptor.grassPlacement._jitter         = 0.5f;
        descriptor.grassPlacement._patchVariation = 0.3f;
        descriptor.grassPlacement._clumpVariation = 0.1f;
        descriptor.grassPlacement._leanDegrees    = 8.f;

        struct PlacedClump
        {
            float2 _position;
            float3 _up;
            F32 _scale = 0.f;
            F32 _spin = 0.f;
            U8 _layer = 0u;

            [[nodiscard]] bool operator==( const PlacedClump& ) const = default;
        };
        constexpr U32 POINT_COUNT = 256u;
        const float2 chunkMin{ 64.f, -128.f };
        const float2 chunkMax{ 96.f, -96.f };
        // What computeTransforms draws for every point of a chunk's pattern, in its order
        const auto placeChunk = [&]( const U32 terrainSeed, const U32 chunkID )
        {
            const U64 seed = VegetationPlacementSeed( terrainSeed, chunkID, VegetationPlacementKind::GRASS );
            vector<PlacedClump> clumps;
            for ( U32 i = 0u; i < POINT_COUNT; ++i )
            {
                VegetationPlacementRandom random = VegetationPointRandom( seed, i );
                const float2 point = chunkMin + float2{ to_F32( i % 16u ), to_F32( i / 16u ) } * 2.f;
                PlacedClump& placed = clumps.emplace_back();
                placed._position = GrassPlacementJitter( random, descriptor.grassPlacement, point, chunkMin, chunkMax );
                const GrassClump clump = ChooseGrassClump( random, descriptor, placed._position, to_U8( i % 4u ), 255u );
                placed._scale = clump._scale;
                placed._layer = clump._layer;
                placed._spin  = random.unit();
                placed._up    = GrassClumpUp( random, descriptor.grassPlacement, clump._leanShare, WORLD_Y_AXIS );
            }
            return clumps;
        };

        SECTION( "The same seed and chunk lay the chunk out the same way" )
        {
            CHECK( placeChunk( 0u, 17u ) == placeChunk( 0u, 17u ) );
            CHECK( placeChunk( 7u, 0u ) == placeChunk( 7u, 0u ) );
        }

        SECTION( "Another chunk, another seed or another kind lays out differently" )
        {
            CHECK( placeChunk( 0u, 17u ) != placeChunk( 0u, 18u ) );
            CHECK( placeChunk( 0u, 17u ) != placeChunk( 1u, 17u ) );
            // A chunk and a seed that trade places still differ
            CHECK( placeChunk( 3u, 5u ) != placeChunk( 5u, 3u ) );
            CHECK( VegetationPlacementSeed( 0u, 17u, VegetationPlacementKind::GRASS ) != VegetationPlacementSeed( 0u, 17u, VegetationPlacementKind::TREES ) );
        }

        SECTION( "A point keeps its draws whatever the other points of its chunk do" )
        {
            const U64 seed = VegetationPlacementSeed( 0u, 17u, VegetationPlacementKind::GRASS );
            VegetationPlacementRandom first = VegetationPointRandom( seed, 5u );
            VegetationPlacementRandom again = VegetationPointRandom( seed, 5u );
            VegetationPlacementRandom other = VegetationPointRandom( seed, 6u );
            const U64 draw = first.next();
            CHECK( draw == again.next() );
            CHECK( draw != other.next() );
        }

        SECTION( "The seeds are pinned, so a cached layout means the same thing on every platform" )
        {
            STATIC_REQUIRE( VegetationPlacementSeed( 0u, 0u, VegetationPlacementKind::GRASS ) == 0xE220A8397B1DCDAFull );
            STATIC_REQUIRE( VegetationPlacementSeed( 0u, 0u, VegetationPlacementKind::TREES ) == (0xE220A8397B1DCDAFull ^ 0xD1342543DE82EF95ull) );
        }
    }

    TEST_CASE( "The grass placement pattern fills its chunk at every density", "[vegetation][placement]" )
    {
        // The reach of the pattern's rings only just covers a chunk this large, so rings that stop short show here
        constexpr U32 chunkSize = 256u;
        // Points of the pattern that fall in each cell of a grid laid over it
        constexpr U32 cells = 8u;
        const auto pointsPerCell = []( const vector<float2>& pattern )
        {
            std::array<U32, cells * cells> counts{};
            for ( const float2 point : pattern )
            {
                const U32 x = std::min( to_U32( (point.x + chunkSize) / (2.f * chunkSize) * cells ), cells - 1u );
                const U32 y = std::min( to_U32( (point.y + chunkSize) / (2.f * chunkSize) * cells ), cells - 1u );
                ++counts[y * cells + x];
            }
            return counts;
        };

        const vector<float2> base = GrassPlacementPattern( chunkSize, 1.f );

        SECTION( "A density of one is the pattern terrains had before the setting existed" )
        {
            // Counted on the pattern as it was built before a density could change it. Cached placements index it.
            CHECK( base.size() == 52069u );
            CHECK( std::ranges::is_sorted( base, []( const float2 lhs, const float2 rhs ) { return lhs.y != rhs.y ? lhs.y < rhs.y : lhs.x < rhs.x; } ) );
            CHECK( std::ranges::all_of( base, []( const float2 point ) { return std::abs( point.x ) < chunkSize && std::abs( point.y ) < chunkSize; } ) );
            CHECK( GrassPlacementPattern( chunkSize, 1.f ) == base );
        }

        SECTION( "The points grow with the density and no part of the chunk is left bare" )
        {
            for ( const F32 density : { 0.25f, 0.5f, 1.f, 2.f, 4.f } )
            {
                CAPTURE( density );
                const vector<float2> pattern = GrassPlacementPattern( chunkSize, density );
                CHECK( to_F32( pattern.size() ) == Catch::Approx( density * to_F32( base.size() ) ).epsilon( 0.1 ) );

                // An even spread gives every cell its share. A pattern whose rings stop short leaves cells empty.
                const F32 share = to_F32( pattern.size() ) / (cells * cells);
                for ( const U32 count : pointsPerCell( pattern ) )
                {
                    REQUIRE( to_F32( count ) > 0.5f * share );
                    REQUIRE( to_F32( count ) < 1.5f * share );
                }
            }
        }

        SECTION( "Densities out of range build the nearest pattern in range" )
        {
            CHECK( GrassPlacementPattern( chunkSize, 0.f ).size() == GrassPlacementPattern( chunkSize, Config::Vegetation::GRASS_MIN_DENSITY ).size() );
            CHECK( GrassPlacementPattern( chunkSize, 100.f ).size() == GrassPlacementPattern( chunkSize, Config::Vegetation::GRASS_MAX_DENSITY ).size() );
        }
    }

    TEST_CASE( "A grass clump takes the scale of the billboard or card it draws", "[vegetation][placement]" )
    {
        VegetationDescriptor descriptor{};
        descriptor.grassScales.set( 1.f, 2.f, 4.f, 8.f );
        descriptor.grassLeans.set( 1.f, 0.5f, 0.25f, 0.f );

        SECTION( "Whichever density-map channel grows the clump, its scale is its own billboard's" )
        {
            for ( U8 channel = 0u; channel < 4u; ++channel )
            {
                std::array<bool, MAX_GRASS_BILLBOARDS> drawn{};
                for ( U32 i = 0u; i < 512u; ++i )
                {
                    VegetationPlacementRandom random = VegetationPointRandom( 99u, i );
                    const GrassClump clump = ChooseGrassClump( random, descriptor, float2{ to_F32( i ), 3.f }, channel, 255u );
                    REQUIRE( clump._layer < MAX_GRASS_BILLBOARDS );
                    REQUIRE( clump._scale == descriptor.grassScales[clump._layer] );
                    REQUIRE( clump._leanShare == descriptor.grassLeans[clump._layer] );
                    REQUIRE_FALSE( clump._isClutter );
                    drawn[clump._layer] = true;
                }
                // Every channel mixes in every billboard, so the channel's number cannot stand in for the layer
                CHECK( std::ranges::all_of( drawn, []( const bool wasDrawn ) { return wasDrawn; } ) );
            }
        }

        SECTION( "A clutter card brings its own scale" )
        {
            descriptor.grassClutter.push_back( GrassClutterCard{ ._share = 1.f, ._scale = 16.f, ._layer = 4u } );
            VegetationPlacementRandom random = VegetationPointRandom( 99u, 0u );
            const GrassClump clump = ChooseGrassClump( random, descriptor, float2{ 1.f, 3.f }, 0u, 255u );
            CHECK( clump._layer == 4u );
            CHECK( clump._scale == 16.f );
            CHECK( clump._isClutter );
        }

        SECTION( "A flat card follows the ground without leaning and takes the same draws as an upright one" )
        {
            descriptor.grassClutter.push_back( GrassClutterCard{ ._share = 0.5f, ._scale = 2.f, ._layer = 4u } );
            VegetationDescriptor flat = descriptor;
            flat.grassClutter[0]._liesFlat = true;
            bool drewCard = false;
            for ( U32 i = 0u; i < 256u; ++i )
            {
                VegetationPlacementRandom uprightRandom = VegetationPointRandom( 99u, i );
                VegetationPlacementRandom flatRandom = VegetationPointRandom( 99u, i );
                const GrassClump upright = ChooseGrassClump( uprightRandom, descriptor, float2{ to_F32( i ), 3.f }, 0u, 255u );
                const GrassClump lying = ChooseGrassClump( flatRandom, flat, float2{ to_F32( i ), 3.f }, 0u, 255u );
                REQUIRE( lying._layer == upright._layer );
                REQUIRE( lying._scale == upright._scale );
                REQUIRE( lying._leanShare == (lying._layer == 4u ? 0.f : upright._leanShare) );
                REQUIRE( flatRandom.next() == uprightRandom.next() );
                drewCard = drewCard || lying._layer == 4u;
            }
            CHECK( drewCard );
        }

        SECTION( "A terrain with fewer billboards than a clump can roll scales it by the billboard it lands on" )
        {
            descriptor.grassClutter.push_back( GrassClutterCard{ ._share = 0.f, ._layer = 2u } );
            for ( U32 i = 0u; i < 256u; ++i )
            {
                VegetationPlacementRandom random = VegetationPointRandom( 99u, i );
                const GrassClump clump = ChooseGrassClump( random, descriptor, float2{ to_F32( i ), 3.f }, 3u, 255u );
                REQUIRE( clump._layer < 2u );
                REQUIRE( clump._scale == descriptor.grassScales[clump._layer] );
            }
        }

        SECTION( "The density map, the patch and the clump's own variation stay inside the scale placement promises" )
        {
            descriptor.grassPlacement._patchVariation = Config::Vegetation::GRASS_MAX_PATCH_VARIATION;
            descriptor.grassPlacement._clumpVariation = Config::Vegetation::GRASS_MAX_CLUMP_VARIATION;
            const F32 maxScale = GrassPlacementMaxScale( descriptor.grassPlacement );
            for ( U32 i = 0u; i < 2048u; ++i )
            {
                VegetationPlacementRandom random = VegetationPointRandom( 7u, i );
                const float2 position{ to_F32( i % 64u ) * 1.7f - 40.f, to_F32( i / 64u ) * 1.3f - 20.f };
                const GrassClump clump = ChooseGrassClump( random, descriptor, position, to_U8( i % 4u ), to_U8( i % 256u ) );
                REQUIRE( clump._scale > 0.f );
                REQUIRE( clump._scale <= maxScale * descriptor.grassScales[clump._layer] );
            }
        }
    }

    TEST_CASE( "Grass placement moves, sizes and leans clumps only as far as its settings allow", "[vegetation][placement]" )
    {
        const float2 chunkMin{ -32.f, 100.f };
        const float2 chunkMax{ 0.f, 132.f };

        SECTION( "Without jitter a clump stays on its pattern point" )
        {
            VegetationPlacementRandom random( 1u );
            const float2 point{ -10.f, 110.f };
            CHECK( GrassPlacementJitter( random, GrassPlacementSettings{}, point, chunkMin, chunkMax ) == point );
        }

        SECTION( "A jittered clump stays within the jitter of its point and inside its chunk" )
        {
            const GrassPlacementSettings settings{ ._jitter = 1.5f };
            VegetationPlacementRandom random( 1u );
            bool hasMoved = false;
            for ( U32 i = 0u; i < 1024u; ++i )
            {
                // Points on the chunk's edge and corners fold back inside
                const float2 point{ chunkMin.x + to_F32( i % 33u ), chunkMin.y + to_F32( (i / 33u) % 33u ) };
                const float2 moved = GrassPlacementJitter( random, settings, point, chunkMin, chunkMax );
                REQUIRE( std::abs( moved.x - point.x ) <= settings._jitter );
                REQUIRE( std::abs( moved.y - point.y ) <= settings._jitter );
                REQUIRE( moved.x >= chunkMin.x );
                REQUIRE( moved.x <= chunkMax.x );
                REQUIRE( moved.y >= chunkMin.y );
                REQUIRE( moved.y <= chunkMax.y );
                hasMoved = hasMoved || moved != point;
            }
            CHECK( hasMoved );
        }

        SECTION( "Patches grow taller grass within the variation, and neighbours grow alike" )
        {
            CHECK( GrassPatchScale( float2{ 12.f, -7.f }, GrassPlacementSettings{} ) == 1.f );

            const GrassPlacementSettings settings{ ._patchSize = 8.f, ._patchVariation = 0.3f };
            F32 shortest = 1.f;
            F32 tallest = 1.f;
            F32 largestStep = 0.f;
            for ( I32 x = -128; x < 128; ++x )
            {
                for ( I32 z = -128; z < 128; ++z )
                {
                    const float2 position{ to_F32( x ) * 0.5f, to_F32( z ) * 0.5f };
                    const F32 scale = GrassPatchScale( position, settings );
                    REQUIRE( scale >= 1.f );
                    REQUIRE( scale <= 1.f + settings._patchVariation );
                    shortest = std::min( shortest, scale );
                    tallest = std::max( tallest, scale );
                    largestStep = std::max( largestStep, std::abs( scale - GrassPatchScale( position + float2{ 0.25f, 0.f }, settings ) ) );
                }
            }
            CHECK( shortest == 1.f );
            CHECK( tallest > 1.f + 0.5f * settings._patchVariation );
            // A quarter of a metre is a small part of a patch, so it crosses a small part of the range
            CHECK( largestStep < 0.25f * settings._patchVariation );
        }

        SECTION( "A clump leans off the ground's normal by no more than the lean" )
        {
            VegetationPlacementRandom random( 3u );
            const float3 slope = Normalized( float3{ 0.3f, 1.f, -0.2f } );
            CHECK( GrassClumpUp( random, GrassPlacementSettings{}, 1.f, slope ) == slope );

            const GrassPlacementSettings settings{ ._leanDegrees = 10.f };
            F32 largestLean = 0.f;
            for ( U32 i = 0u; i < 1024u; ++i )
            {
                const float3 up = GrassClumpUp( random, settings, 1.f, WORLD_Y_AXIS );
                REQUIRE( up.length() == Catch::Approx( 1.f ) );
                largestLean = std::max( largestLean, Angle::to_DEGREES( Angle::RADIANS_F( std::acos( std::clamp( Dot( up, WORLD_Y_AXIS ), -1.f, 1.f ) ) ) ).value );
            }
            CHECK( largestLean <= settings._leanDegrees + 0.01f );
            CHECK( largestLean > 0.5f * settings._leanDegrees );

            // A billboard that takes a share of the lean stays within that share, and one that takes none stands on the normal
            F32 largestSharedLean = 0.f;
            for ( U32 i = 0u; i < 1024u; ++i )
            {
                const float3 up = GrassClumpUp( random, settings, 0.25f, WORLD_Y_AXIS );
                largestSharedLean = std::max( largestSharedLean, Angle::to_DEGREES( Angle::RADIANS_F( std::acos( std::clamp( Dot( up, WORLD_Y_AXIS ), -1.f, 1.f ) ) ) ).value );
            }
            CHECK( largestSharedLean <= 0.25f * settings._leanDegrees + 0.01f );
            CHECK( GrassClumpUp( random, settings, 0.f, slope ) == slope );
        }
    }

    TEST_CASE( "Grass placement settings default when absent and clamp values out of range", "[terrain][vegetation][placement][serialization]" )
    {
        const GrassPlacementSettings defaults{};

        SECTION( "A descriptor without the element places grass as it did before the settings existed" )
        {
            XML::Document node;
            const GrassPlacementSettings settings = ReadGrassPlacement( node.root(), "test" );
            CHECK( settings._jitter == 0.f );
            CHECK( settings._patchVariation == 0.f );
            CHECK( settings._clumpVariation == 0.f );
            CHECK( settings._leanDegrees == 0.f );
            CHECK( settings._density == 1.f );
            CHECK( settings._upright == 0.f );
            CHECK( settings._tuft == 0.f );
            CHECK( settings._patchSize == Catch::Approx( defaults._patchSize ) );
            CHECK( GrassPlacementMaxScale( settings ) == Catch::Approx( Config::Vegetation::GRASS_MAX_DENSITY_SCALE ) );
            CHECK( ReadVegetationPlacementSeed( node.root(), "test" ) == 0u );
        }

        SECTION( "Present values replace the defaults" )
        {
            XML::Document node;
            UnitTests::PutXML( node.root(), "grassPlacement@jitter", 0.5f );
            UnitTests::PutXML( node.root(), "grassPlacement@patchSize", 12.f );
            UnitTests::PutXML( node.root(), "grassPlacement@patchVariation", 0.25f );
            UnitTests::PutXML( node.root(), "grassPlacement@clumpVariation", 0.125f );
            UnitTests::PutXML( node.root(), "grassPlacement@lean", 6.f );
            UnitTests::PutXML( node.root(), "grassPlacement@density", 1.5f );
            UnitTests::PutXML( node.root(), "grassPlacement@upright", 0.75f );
            UnitTests::PutXML( node.root(), "grassPlacement@tuft", 0.25f );
            const GrassPlacementSettings settings = ReadGrassPlacement( node.root(), "test" );
            CHECK( settings._jitter == Catch::Approx( 0.5f ) );
            CHECK( settings._patchSize == Catch::Approx( 12.f ) );
            CHECK( settings._patchVariation == Catch::Approx( 0.25f ) );
            CHECK( settings._clumpVariation == Catch::Approx( 0.125f ) );
            CHECK( settings._leanDegrees == Catch::Approx( 6.f ) );
            CHECK( settings._density == Catch::Approx( 1.5f ) );
            CHECK( settings._upright == Catch::Approx( 0.75f ) );
            CHECK( settings._tuft == Catch::Approx( 0.25f ) );
        }

        SECTION( "Values out of range are clamped and unreadable ones keep the default" )
        {
            XML::Document node;
            UnitTests::PutXML( node.root(), "grassPlacement@jitter", -1.f );
            UnitTests::PutXML( node.root(), "grassPlacement@patchSize", 0.f );
            UnitTests::PutXML( node.root(), "grassPlacement@patchVariation", 4.f );
            UnitTests::PutXML( node.root(), "grassPlacement@clumpVariation", "some" );
            UnitTests::PutXML( node.root(), "grassPlacement@lean", 80.f );
            UnitTests::PutXML( node.root(), "grassPlacement@density", 0.f );
            UnitTests::PutXML( node.root(), "grassPlacement@upright", 2.f );
            UnitTests::PutXML( node.root(), "grassPlacement@tuft", -1.f );
            const GrassPlacementSettings settings = ReadGrassPlacement( node.root(), "test" );
            CHECK( settings._jitter == 0.f );
            CHECK( settings._patchSize == Catch::Approx( Config::Vegetation::GRASS_MIN_PATCH_SIZE ) );
            CHECK( settings._patchVariation == Catch::Approx( Config::Vegetation::GRASS_MAX_PATCH_VARIATION ) );
            CHECK( settings._clumpVariation == Catch::Approx( defaults._clumpVariation ) );
            CHECK( settings._leanDegrees == Catch::Approx( Config::Vegetation::GRASS_MAX_LEAN_DEGREES ) );
            CHECK( settings._density == Catch::Approx( Config::Vegetation::GRASS_MIN_DENSITY ) );
            CHECK( settings._upright == 1.f );
            CHECK( settings._tuft == 0.f );
        }

        SECTION( "The placement seed is a whole number a terrain variable holds exactly" )
        {
            XML::Document node;
            const XML::Node vegetation = UnitTests::PutXML( node.root(), "vegetation@placementSeed", 1234567 );
            CHECK( ReadVegetationPlacementSeed( vegetation, "test" ) == 1234567u );
            UnitTests::PutXML( node.root(), "vegetation@placementSeed", -3 );
            CHECK( ReadVegetationPlacementSeed( vegetation, "test" ) == 0u );
            UnitTests::PutXML( node.root(), "vegetation@placementSeed", 4294967295.0 );
            CHECK( ReadVegetationPlacementSeed( vegetation, "test" ) == Config::Vegetation::MAX_PLACEMENT_SEED );
            CHECK( to_U32( to_F32( Config::Vegetation::MAX_PLACEMENT_SEED ) ) == Config::Vegetation::MAX_PLACEMENT_SEED );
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

    TEST_CASE( "Each billboard layer takes the height scale of the billboard or card that owns it", "[vegetation]" )
    {
        SECTION( "A height scale out of range is clamped on a billboard and on a clutter card alike, and a broken one is ignored" )
        {
            XML::Document node;
            const XML::Node billboard = UnitTests::PutXML( node.root(), "grassBillboard1@heightScale", 0.f );
            CHECK( ReadGrassHeightScale( billboard, "test" ) == Catch::Approx( Config::Vegetation::GRASS_MIN_HEIGHT_SCALE ) );
            UnitTests::PutXML( node.root(), "grassBillboard1@heightScale", 50.f );
            CHECK( ReadGrassHeightScale( billboard, "test" ) == Catch::Approx( Config::Vegetation::GRASS_MAX_HEIGHT_SCALE ) );
            // Text that is not a number and numbers that are not finite both fall back to no height change
            for ( const char* broken : { "tall", "nan", "inf" } )
            {
                UnitTests::PutXML( node.root(), "grassBillboard1@heightScale", broken );
                CHECK( ReadGrassHeightScale( billboard, "test" ) == 1.f );
            }
            CHECK( ClampVegetationTuning( "heightScale",
                                          std::numeric_limits<F32>::quiet_NaN(),
                                          1.f,
                                          Config::Vegetation::GRASS_MIN_HEIGHT_SCALE,
                                          Config::Vegetation::GRASS_MAX_HEIGHT_SCALE,
                                          "test" ) == 1.f );

            XML::Document clutterNode;
            for ( const F32 heightScale : { 0.f, 50.f } )
            {
                const XML::Node card = clutterNode.root().appendChild( "grassClutter" );
                card.setText( "card.png" );
                card.setAttribute( "heightScale", heightScale );
            }
            TerrainDescriptor::GrassClutter clutter;
            REQUIRE( ParseGrassClutter( clutterNode.root(), clutter, "test" ) );
            REQUIRE( clutter.size() == 2u );
            CHECK( clutter[0]._heightScale == Catch::Approx( Config::Vegetation::GRASS_MIN_HEIGHT_SCALE ) );
            CHECK( clutter[1]._heightScale == Catch::Approx( Config::Vegetation::GRASS_MAX_HEIGHT_SCALE ) );
        }

        SECTION( "Without height scales every layer keeps the height its scale gives it and the bounds do not grow" )
        {
            const GrassLayerHeights heights = BuildGrassLayerHeights( VegetationDescriptor{}.grassHeightScales, {} );
            CHECK( heights[0] == float4{ 1.f } );
            CHECK( heights[1] == float4{ 1.f } );
            CHECK( GrassLayerHeightReach( heights ) == 1.f );
        }

        SECTION( "A clutter card's height scale replaces the billboard's on the layer it takes" )
        {
            const std::array<GrassClutterCard, 2u> cards{ GrassClutterCard{ ._heightScale = 0.5f, ._layer = 3u },
                                                          GrassClutterCard{ ._heightScale = 1.5f, ._layer = 6u } };
            const GrassLayerHeights heights = BuildGrassLayerHeights( float4{ 0.6f, 0.7f, 0.8f, 0.9f }, cards );
            CHECK( heights[0] == float4{ 0.6f, 0.7f, 0.8f, 0.5f } );
            CHECK( heights[1] == float4{ 1.f, 1.f, 1.5f, 1.f } );
            // Only cards drawn taller than their scale grow the bounds
            CHECK( GrassLayerHeightReach( heights ) == Catch::Approx( 1.5f ) );
            CHECK( GrassLayerHeightReach( BuildGrassLayerHeights( float4{ 0.5f }, {} ) ) == 1.f );
        }

        SECTION( "A flat card's height is a length along the ground, so it grows the bounds' reach and not their height" )
        {
            const std::array<GrassClutterCard, 3u> cards{ GrassClutterCard{ ._heightScale = 2.f, ._layer = 4u, ._liesFlat = true },
                                                          GrassClutterCard{ ._heightScale = 1.5f, ._layer = 6u },
                                                          GrassClutterCard{ ._heightScale = 4.f, ._layer = 9u, ._liesFlat = true } };
            const U32 flatLayers = GrassFlatLayerMask( cards );
            CHECK( flatLayers == ((1u << 4u) | (1u << 9u)) );
            const GrassLayerHeights heights = BuildGrassLayerHeights( float4{ 1.f }, cards );
            CHECK( GrassLayerHeightReach( heights, flatLayers ) == Catch::Approx( 1.5f ) );
            // Half the card's width is one clump scale and half its length is half its height scale
            CHECK( GrassFlatCardReach( cards ) == Catch::Approx( std::hypot( 1.f, 2.f ) ) );

            const std::array<GrassClutterCard, 1u> upright{ GrassClutterCard{ ._heightScale = 4.f, ._layer = 9u } };
            CHECK( GrassFlatLayerMask( upright ) == 0u );
            CHECK( GrassFlatCardReach( upright ) == 0.f );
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

    TEST_CASE( "Vegetation chunks pack end to end in the buffers they share", "[vegetation][render_smoke]" )
    {
        constexpr std::array<U32, 4u> placed{ 7u, 0u, 10u, 3u };
        const vector<U32> bases = PackVegetationChunks( placed, 1u );

        // One entry per chunk, then the total the buffers are sized by
        REQUIRE( bases.size() == placed.size() + 1u );
        CHECK( bases == vector<U32>{ 0u, 7u, 7u, 17u, 20u } );

        for ( size_t i = 0u; i < placed.size(); ++i )
        {
            const BufferRange<> range = VegetationBufferRange( bases[i], placed[i] );
            CHECK( range._startOffset == size_t{ bases[i] } * sizeof( VegetationData ) );
            CHECK( range._length == placed[i] * sizeof( VegetationData ) );
            // A chunk ends where the next begins, so no two chunks share an element and none is left between them
            CHECK( range._startOffset + range._length == bases[i + 1u] * sizeof( VegetationData ) );
        }
        CHECK_FALSE( Overlaps( VegetationBufferRange( bases[0], placed[0] ), VegetationBufferRange( bases[2], placed[2] ) ) );

        // A terrain that placed nothing asks for no buffer
        CHECK( PackVegetationChunks( {}, 4u ) == vector<U32>{ 0u } );
        CHECK( PackVegetationChunks( std::array<U32, 2u>{ 0u, 0u }, 4u ).back() == 0u );
    }

    TEST_CASE( "Vegetation chunks start where the device can bind and write", "[vegetation][render_smoke]" )
    {
        constexpr std::array<U32, 4u> placed{ 7u, 0u, 10u, 3u };
        for ( const size_t offsetAlignment : { 0u, 4u, 16u, 32u, 64u, 256u } )
        {
            const vector<U32> bases = PackVegetationChunks( placed, VegetationChunkAlignment( offsetAlignment ) );
            for ( size_t i = 0u; i < placed.size(); ++i )
            {
                CHECK( bases[i] * sizeof( VegetationData ) % std::max( offsetAlignment, size_t{ 1u } ) == 0u );
                CHECK( bases[i] + placed[i] <= bases[i + 1u] );
            }
            CHECK( bases.back() * sizeof( VegetationData ) % std::max( offsetAlignment, size_t{ 1u } ) == 0u );
        }
        // Devices whose alignment an instance already meets lose nothing to it
        CHECK( VegetationChunkAlignment( 16u ) == 1u );
        CHECK( VegetationChunkAlignment( 64u ) == 4u );
    }

    TEST_CASE( "Vegetation that outgrows a buffer thins out evenly", "[vegetation][render_smoke]" )
    {
        vector<VegetationData> plants( 1000u );
        for ( size_t i = 0u; i < plants.size(); ++i )
        {
            plants[i]._data.x = to_F32( i );
        }
        ThinVegetation( plants, 0.4 );
        REQUIRE( plants.size() == 400u );
        for ( size_t i = 1u; i < plants.size(); ++i )
        {
            CHECK( plants[i]._data.x - plants[i - 1u]._data.x <= 3.f );
        }
        ThinVegetation( plants, 1. );
        CHECK( plants.size() == 400u );
    }

    TEST_CASE( "Tree culling bounds enclose vertices around the instance origin", "[vegetation][render_smoke]" )
    {
        const BoundingBox bounds{ float3{ -3.f, -4.f, -2.f }, float3{ 1.f, 2.f, 6.f } };
        CHECK( VegetationTreeCullRadius( bounds ) == Catch::Approx( std::sqrt( 61.f ) ) );
        CHECK( VegetationTreeCullRadius( BoundingBox{ float3{ -1.f }, float3{ 1.f } } ) == Catch::Approx( std::sqrt( 3.f ) ) );
    }

    TEST_CASE( "Only a plant that stands has leaves that face down", "[vegetation]" )
    {
        using glm::mix;
        using glm::smoothstep;

        const auto rootFacesUp = []( const F32 radius, const F32 height )
        {
            return TREE_CANOPY_DIRECTION_UP( TREE_CANOPY_HEIGHT_RATIO( 0.f, radius, height ) ) > 0.f;
        };
        CHECK( rootFacesUp( 1.4f, 0.2f ) );
        CHECK_FALSE( rootFacesUp( 1.8f, 2.3f ) );
        CHECK_FALSE( rootFacesUp( 4.f, 12.f ) );
        // A standing plant keeps the height of each leaf
        CHECK( TREE_CANOPY_HEIGHT_RATIO( 3.f, 4.f, 12.f ) == Catch::Approx( 0.25f ) );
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

        const F32 grassMaxTurn = GrassWindMaxTurn( GrassWindSettings{} );
        const F32 treePadding = TreeWindPadding( TreeWindSettings{} );
        const F32 cameraPushFactor = VegetationGrassCameraPushFactor( 70.f );
        CHECK( cameraPushFactor > 0.f );
        CHECK( VegetationGrassCameraPushFactor( -10.f ) == 0.f );
        const BoundingBox grassBox = bounds.padded( VegetationGrassReach( grassExtents, bounds._maxScale, wind.x, wind.y, grassMaxTurn, cameraPushFactor ) );
        const BoundingBox treeBox = bounds.padded( VegetationTreeReach( cullRadius, bounds._maxScale, wind.x, wind.y, treePadding ) );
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
            const F32 bendReach = (1.f + VegetationGrassSwayFactor( wind.x, wind.y, grassMaxTurn )) * (1.f + cameraPushFactor) - 1.f;
            const F32 grassRadius = grassExtents.w * scale + furthestFromRoot * bendReach;
            for ( const float3& direction : { WORLD_X_AXIS, WORLD_Y_AXIS, WORLD_Z_AXIS, WORLD_X_NEG_AXIS, WORLD_Y_NEG_AXIS, WORLD_Z_NEG_AXIS } )
            {
                CHECK( holds( grassBox, origin + direction * centreOffset, grassRadius ) );
            }

            const F32 treeRadius = cullRadius * scale;
            CHECK( holds( treeBox, origin, treeRadius * (1.f + treePadding * wind.length()) ) );
        }

        CHECK( VegetationGrassReach( grassExtents, 1.f, 0.5f, 0.9f, grassMaxTurn ) > VegetationGrassReach( grassExtents, 1.f, wind.x, wind.y, grassMaxTurn ) );
        CHECK( VegetationTreeReach( cullRadius, 1.f, 0.5f, 0.9f, treePadding ) > VegetationTreeReach( cullRadius, 1.f, wind.x, wind.y, treePadding ) );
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
            CHECK( settings._footLift == Catch::Approx( 0.f ) );
            CHECK( settings._tintColour == defaults._tintColour );
            CHECK( settings._tintStrength == Catch::Approx( defaults._tintStrength ) );
            CHECK( settings._tintStart == Catch::Approx( defaults._tintStart ) );
            CHECK( settings._tintEnd == Catch::Approx( defaults._tintEnd ) );
        }

        SECTION( "Present values replace the defaults and absent ones keep them" )
        {
            XML::Document node;
            UnitTests::PutXML( node.root(), "groundBlend@rootHeight", 0.5f );
            UnitTests::PutXML( node.root(), "groundBlend@footLift", 0.6f );
            UnitTests::PutXML( node.root(), "groundBlend@tintGreen", 0.75f );
            UnitTests::PutXML( node.root(), "groundBlend@tintStart", 0.25f );
            UnitTests::PutXML( node.root(), "groundBlend@tintEnd", 0.5f );
            const GrassGroundBlendSettings settings = ReadGrassGroundBlend( node.root(), "test" );
            CHECK( settings._rootHeight == Catch::Approx( 0.5f ) );
            CHECK( settings._footLift == Catch::Approx( 0.6f ) );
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
            UnitTests::PutXML( node.root(), "groundBlend@footLift", 2.f );
            UnitTests::PutXML( node.root(), "groundBlend@tintStrength", "strong" );
            const GrassGroundBlendSettings settings = ReadGrassGroundBlend( node.root(), "test" );
            CHECK( settings._rootHeight == Catch::Approx( GrassGroundBlendSettings::MIN_ROOT_HEIGHT ) );
            CHECK( settings._rootStrength == Catch::Approx( 1.f ) );
            CHECK( settings._rootOcclusion == Catch::Approx( 0.f ) );
            CHECK( settings._footLift == Catch::Approx( 1.f ) );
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

    TEST_CASE( "Ground variation is off by default, clamps its values and reads each layer's shares", "[terrain][serialization]" )
    {
        XML::Document plain;
        const GroundVariationSettings off = ReadGroundVariation( plain.root(), "test" );
        CHECK( off._dryness == Catch::Approx( 0.f ) );
        CHECK( off._brightness == Catch::Approx( 0.f ) );
        CHECK( off._layerDryness[0].x == Catch::Approx( 1.f ) );
        CHECK( off._layerBrightness[0].x == Catch::Approx( 1.f ) );

        XML::Document node;
        UnitTests::PutXML( node.root(), "groundVariation@patchSize", 0.f );
        UnitTests::PutXML( node.root(), "groundVariation@dryness", 0.5f );
        UnitTests::PutXML( node.root(), "groundVariation@brightness", 3.f );
        UnitTests::PutXML( node.root(), "alphaMaps.tileFactor@material", 1 );
        UnitTests::PutXML( node.root(), "alphaMaps.tileFactor@channel", 2 );
        UnitTests::PutXML( node.root(), "alphaMaps.tileFactor@dryness", 0.25f );
        UnitTests::PutXML( node.root(), "alphaMaps.tileFactor@brightness", 0.5f );
        const GroundVariationSettings settings = ReadGroundVariation( node.root(), "test" );
        CHECK( settings._patchSize == Catch::Approx( Config::Terrain::GROUND_VARIATION_MIN_PATCH_SIZE ) );
        CHECK( settings._dryness == Catch::Approx( 0.5f ) );
        CHECK( settings._brightness == Catch::Approx( 1.f ) );
        CHECK( settings._layerDryness[1].z == Catch::Approx( 0.25f ) );
        CHECK( settings._layerBrightness[1].z == Catch::Approx( 0.5f ) );
        CHECK( settings._layerDryness[1].y == Catch::Approx( 1.f ) );
        CHECK( settings._layerDryness[0].z == Catch::Approx( 1.f ) );
    }

    TEST_CASE( "Ground colours are read per material and unusable ones are left out", "[terrain][serialization]" )
    {
        platformInitRunListener::PlatformInit();
        const ConsoleScope console{};

        XML::Document document;
        const auto add = [&document]( const char* name, const char* r, const char* g, const char* b )
        {
            const XML::Node material = document.root().appendChild( "material" );
            CHECK( material.setAttribute( "name", name ) );
            CHECK( material.setAttribute( "r", r ) );
            CHECK( material.setAttribute( "g", g ) );
            CHECK( material.setAttribute( "b", b ) );
        };
        add( "grass", "0.1", "0.2", "0" );
        add( "", "0.1", "0.2", "0.3" );
        add( "bright", "0.1", "1.5", "0.3" );
        add( "negative", "0.1", "0.2", "-0.1" );
        add( "text", "0.1", "green", "0.3" );
        add( "nothing", "0.1", "nan", "0.3" );
        add( "snow", "1", "1", "1" );

        const vector<GroundMaterialColour> colours = ReadGroundMaterialColours( document.root(), "test" );
        REQUIRE( colours.size() == 2u );
        CHECK( colours[0]._material == "grass" );
        CHECK( colours[0]._average == FColour3{ 0.1f, 0.2f, 0.f } );
        CHECK( colours[1]._material == "snow" );
    }

    TEST_CASE( "Every listed ground colour belongs to a ground material", "[terrain]" )
    {
        platformInitRunListener::PlatformInit();
        XML::Document document;
        REQUIRE( XML::readXML( Paths::g_heightmapLocation / "ground_colours.xml", document ) );
        const XML::Node list = document.root().child( "groundColours" );
        REQUIRE( list.valid() );
        const vector<GroundMaterialColour> colours = ReadGroundMaterialColours( list, "ground_colours.xml" );
        REQUIRE_FALSE( colours.empty() );
        const auto entries = list.children( "material" );
        CHECK( to_size( std::ranges::distance( entries.begin(), entries.end() ) ) == colours.size() );
        for ( const GroundMaterialColour& colour : colours )
        {
            CAPTURE( colour._material );
            CHECK( fileExists( Paths::g_climatesLowResLocation / colour._material / "Albedo_roughness.png" ) );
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
        SECTION( "A layer average is the mean of the decoded colours and of the roughness as it is" )
        {
            const std::array<U8, 8> texels{ 255u, 0u, 51u, 255u,
                                            0u,   0u, 51u, 0u };
            const FColour4 average = TerrainLayerAverage( texels );
            CHECK( average.r == Catch::Approx( 0.5f ) );
            CHECK( average.g == Catch::Approx( 0.f ) );
            CHECK( average.b == Catch::Approx( Util::SRGBToLinear( 0.2f ) ) );
            CHECK( average.a == Catch::Approx( 0.5f ) );
            CHECK( TerrainLayerAverage( {} ) == FColour4{ 0.f, 0.f, 0.f, 0.f } );
        }

        SECTION( "A scale takes a layer to the colour wanted from it, within a limit" )
        {
            const FColour3 average{ 0.2f, 0.4f, 0.01f };
            const FColour3 scaled = average * GroundColourScale( average, FColour3{ 0.3f, 0.1f, 0.02f } );
            CHECK( scaled.r == Catch::Approx( 0.3f ) );
            CHECK( scaled.g == Catch::Approx( 0.1f ) );
            CHECK( scaled.b == Catch::Approx( 0.02f ) );

            const FColour3 dark = GroundColourScale( FColour3{ 0.f, 0.001f, 0.f }, FColour3{ 0.5f, 0.5f, 0.f } );
            CHECK( dark.r == Catch::Approx( Config::Terrain::MAX_GROUND_COLOUR_SCALE ) );
            CHECK( dark.g == Catch::Approx( Config::Terrain::MAX_GROUND_COLOUR_SCALE ) );
            CHECK( std::isfinite( dark.b ) );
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
            CHECK( TerrainGroundColourTexel( weights, layers ) == UColour4{ 137u, 225u, 0u, 128u } ); // 0.25 and 0.75 as sRGB
        }

        SECTION( "No weight at all, or a layer without an average, counts as black" )
        {
            CHECK( TerrainGroundColourTexel( weights, layers ) == UColour4{ 0u, 0u, 0u, 0u } );

            weights[1].a = 1.f;
            CHECK( TerrainGroundColourTexel( weights, { layers.data(), 4u } ) == UColour4{ 0u, 0u, 0u, 0u } );
        }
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
