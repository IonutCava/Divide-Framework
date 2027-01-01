/*
   Copyright (c) 2026 DIVIDE-Studio
   Copyright (c) 2009-2026 Ionut Cava

   This file is part of DIVIDE Framework.
   SPDX-License-Identifier: MIT
*/

#include "UnitTests/unitTestCommon.h"
#include "Core/Math/BoundingVolumes/Headers/BoundingSphere.h"
#include "Core/Math/Headers/MathHelper.h"
#include "Core/Math/Headers/Quaternion.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "Rendering/Lighting/Headers/CascadeGridAnchor.h"
#include "Rendering/Lighting/Headers/ClusteredLighting.h"
#include "Rendering/Lighting/Headers/LocalShadowGeometry.h"
#include "Rendering/Lighting/Headers/LightUploadState.h"
#include "Rendering/Lighting/Headers/MovedShadowCasters.h"
#include "Rendering/Lighting/Headers/ShadowCasterBounds.h"
#include "Rendering/Lighting/Headers/ShadowPassState.h"
#include "Rendering/Lighting/Headers/SpotLightGeometry.h"
#include "Rendering/Lighting/ShadowMapping/Headers/ShadowMap.h"
#include "Rendering/RenderPass/Headers/RenderPassCuller.h"
#include "Graphs/Headers/SceneNodeRenderState.h"
#include "Platform/Video/Headers/CubeFaces.h"
#include "Platform/Video/Headers/DepthConvention.h"
#include "Scenes/Headers/SceneEnvironmentProbePool.h"
#include "Scenes/Headers/SceneState.h"
#include "Utility/Headers/XMLNode.h"
#include "Platform/Video/Headers/Commands.h"
#include "ECS/Components/Headers/DirectionalLightComponent.h"
#include "ECS/Components/Headers/EnvironmentProbeComponent.h"
#include "Environment/Sky/Headers/Sun.h"
#include "../../../Assets/Shaders/glsl/common/shadowStrength.cmn"
#include "../../../Assets/Shaders/glsl/common/spotShadowProjection.cmn"
#include "../../../Assets/Shaders/glsl/common/softShadows.cmn"

#include <algorithm>
#include <set>
#include <glm/common.hpp>

namespace Divide
{
    TEST_CASE( "A failed replacement keeps only an untouched resident lighting pair", "[lighting][ibl][warmup]" )
    {
        SceneEnvironmentProbePool::FilterQueue filters;
        constexpr U16 SKY = Config::MAX_REFLECTIVE_PROBES_PER_PASS;
        const bool prefilterFailed  = GENERATE( true, false );
        const bool irradianceFailed = GENERATE( true, false );
        const bool intact = prefilterFailed == irradianceFailed;
        filters.enqueue( 0u, 10 );
        filters.advance();
        filters.advance();
        REQUIRE( filters.sampleLayer( 10 ) == 0u );

        filters.enqueue( 0u, 10 );
        filters.advance();
        filters.advance();
        REQUIRE( filters.empty() );
        filters.beginPass();
        SceneEnvironmentProbePool::FilterResult result{};
        result._issued   = ( prefilterFailed ? 0u : 1u ) + ( irradianceFailed ? 0u : 1u );
        result._expected = 2u;
        filters.finishFilter( 0u, result );
        if ( !prefilterFailed && !irradianceFailed )
        {
            CHECK( filters.empty() );
            CHECK( filters.sampleLayer( 10 ) == 0u );
            return;
        }
        CHECK( filters.sampleLayer( 10 ) == ( intact ? 0u : SKY ) );
        CHECK( filters.allocateSlice( false, 0u, 10 ) == SKY );
        filters.advance();
        CHECK( filters.sampleLayer( 10 ) == ( intact ? 0u : SKY ) );
        filters.advance();
        CHECK( filters.sampleLayer( 10 ) == ( intact ? 0u : SKY ) );
        result._expected = 2u;
        filters.finishFilter( 0u, result );
        CHECK( filters.sampleLayer( 10 ) == ( intact ? 0u : SKY ) );
        filters.advance();
        filters.advance();
        result._issued   = 2u;
        result._expected = 2u;
        filters.finishFilter( 0u, result );
        CHECK( filters.sampleLayer( 10 ) == 0u );
    }

    TEST_CASE( "Discarding a repair keeps mixed lighting hidden until all dispatches run", "[lighting][ibl][warmup]" )
    {
        SceneEnvironmentProbePool::FilterQueue filters;
        SceneEnvironmentProbePool::FilterResult result{};
        constexpr U16 SKY = Config::MAX_REFLECTIVE_PROBES_PER_PASS;
        GFX::DispatchShaderTaskCommand prefilter{};
        GFX::DispatchShaderTaskCommand irradiance{};
        prefilter._issuedCount  = &result._issued;
        irradiance._issuedCount = &result._issued;

        filters.enqueue( 0u, 10 );
        filters.advance();
        filters.advance();
        result._expected = 3u;
        prefilter.noteIssued();
        // A skipped prefilter mip must block publication even when irradiance succeeded.
        irradiance.noteIssued();
        filters.finishFilter( 0u, result );
        REQUIRE( filters.pending( 0u ) );
        REQUIRE( filters.sampleLayer( 10 ) == SKY );

        filters.advance();
        filters.advance();
        // Acquisition failed. No dispatch reached the backend.
        result._expected = 3u;
        filters.finishFilter( 0u, result );
        REQUIRE( filters.pending( 0u ) );
        CHECK( filters.sampleLayer( 10 ) == SKY );
        filters.advance();
        filters.advance();
        CHECK( filters.sampleLayer( 10 ) == SKY );
        result._expected = 3u;
        prefilter.noteIssued();
        prefilter.noteIssued();
        irradiance.noteIssued();
        filters.finishFilter( 0u, result );
        CHECK( filters.empty() );
        CHECK( filters.sampleLayer( 10 ) == 0u );
    }

    TEST_CASE( "Filter retries preserve ownership and defer to newer captures", "[lighting][ibl][warmup]" )
    {
        SceneEnvironmentProbePool::FilterQueue filters;
        SceneEnvironmentProbePool::FilterResult result{};
        constexpr U16 SKY = Config::MAX_REFLECTIVE_PROBES_PER_PASS;
        filters.enqueue( 0u, 10 );
        filters.advance();
        filters.advance();
        result._expected = 2u;
        filters.finishFilter( 0u, result );
        CHECK( filters.ownedLayer( 10 ) == 0u );
        CHECK( filters.sampleLayer( 10 ) == SKY );
        filters.advance();
        filters.advance();
        result._issued   = 2u;
        result._expected = 2u;
        filters.finishFilter( 0u, result );
        CHECK( filters.sampleLayer( 10 ) == 0u );

        filters.enqueue( 0u, 10 );
        filters.advance();
        filters.advance();
        filters.enqueue( 0u, 11 );
        result._issued   = GENERATE( 0u, 1u, 2u );
        result._expected = 2u;
        filters.finishFilter( 0u, result );
        CHECK( filters.ownedLayer( 10 ) == SKY );
        CHECK( filters.ownedLayer( 11 ) == 0u );
        CHECK( filters.sampleLayer( 11 ) == SKY );
        REQUIRE( filters.pending( 0u ) );
        filters.advance();
        filters.advance();
        CHECK( filters.empty() );
        filters.forgetLayer( 0u );
        result._expected = 2u;
        filters.finishFilter( 0u, result );
        CHECK( filters.empty() );
        result._expected = 2u;
        filters.finishFilter( SKY, result );
        CHECK( filters.pending( SKY ) );
    }

    TEST_CASE( "Re-enabled one-shot probes compete once even when oversubscribed", "[lighting][ibl]" )
    {
        SceneEnvironmentProbePool::FilterQueue filters;
        constexpr U16 SKY = Config::MAX_REFLECTIVE_PROBES_PER_PASS;
        filters.enqueue( 0u, 10 );
        filters.advance();
        filters.advance();
        REQUIRE( filters.sampleLayer( 10 ) == 0u );

        filters.forgetLayer( 0u );
        REQUIRE( filters.allocateSlice( true, 0u, 11 ) == 0u );
        const bool full = GENERATE( false, true );
        if ( full )
        {
            for ( U16 layer = 2u; layer < SKY; ++layer )
            {
                filters.enqueue( layer, 20 + layer );
                filters.advance();
                filters.advance();
            }
        }
        filters.enqueue( 1u, 12 );
        filters.beginPass();
        REQUIRE_FALSE( filters.fitsOnDemand( SKY ) );
        REQUIRE( EnvironmentProbeComponent::NeedsCaptureOnEnable( false, true ) );
        CHECK( filters.sampleLayer( 10 ) == SKY );
        REQUIRE( filters.allocateSlice( false, 0u, 10 ) == 2u );
        filters.enqueue( 2u, 10 );
        CHECK( filters.sampleLayer( 10 ) == SKY );
        CHECK( filters.ownedLayer( 22 ) == SKY );
        CHECK( filters.pending( 1u ) );
        CHECK( filters.ownedLayer( 12 ) == 1u );
        filters.advance();
        filters.advance();
        filters.advance();
        filters.advance();
        CHECK( filters.sampleLayer( 10 ) == 2u );
        CHECK_FALSE( EnvironmentProbeComponent::NeedsCaptureOnEnable( true, true ) );
        CHECK_FALSE( EnvironmentProbeComponent::NeedsCaptureOnEnable( true, false ) );
    }

    TEST_CASE( "Frequent recaptures retain the previous lighting pair until both outputs update", "[lighting][ibl]" )
    {
        using Stage = SceneEnvironmentProbePool::ComputationStages;
        SceneEnvironmentProbePool::FilterQueue filters;
        REQUIRE( filters.allocateSlice( true, 0u, 10 ) == 0u );
        filters.enqueue( 0u, 10 );
        filters.advance();
        filters.advance();
        for ( U8 cycle = 0u; cycle < 3u; ++cycle )
        {
            filters.enqueue( 1u, 11 );
            filters.enqueue( 0u, 10 );
            CHECK( filters.sampleLayer( 10 ) == 0u );
            filters.advance();
            filters.advance();
            REQUIRE( filters.front() == 0u );
            CHECK( filters.stage() == Stage::MIP_MAP_SOURCE );
            CHECK( filters.sampleLayer( 10 ) == 0u );
            filters.advance();
            filters.enqueue( 0u, 10 );
            CHECK( filters.stage() == Stage::FILTER_LIGHTING );
            CHECK( filters.sampleLayer( 10 ) == 0u );
            CHECK( filters.pending( 0u ) );
            filters.advance();
            CHECK( filters.empty() );
            CHECK( filters.sampleLayer( 10 ) == 0u );
        }
    }

    TEST_CASE( "Retired probe captures are not sampled until they are captured again", "[lighting][ibl]" )
    {
        SceneEnvironmentProbePool::FilterQueue filters;
        constexpr U16 SKY = Config::MAX_REFLECTIVE_PROBES_PER_PASS;
        filters.enqueue( 0u, 10 );
        filters.advance();
        filters.advance();
        REQUIRE( filters.sampleLayer( 10 ) == 0u );
        // Still queued when the captures are retired
        filters.enqueue( 1u, 11 );
        filters.advance();

        filters.retireFiltered();
        CHECK( filters.sampleLayer( 10 ) == SKY );
        CHECK( filters.sampleLayer( 11 ) == SKY );
        filters.advance();
        CHECK( filters.empty() );
        CHECK( filters.sampleLayer( 11 ) == SKY );
        CHECK( filters.ownedLayer( 10 ) == 0u );
        CHECK( filters.ownedLayer( 11 ) == 1u );

        filters.enqueue( 1u, 11 );
        filters.advance();
        CHECK( filters.sampleLayer( 11 ) == 1u );
        filters.advance();
        CHECK( filters.sampleLayer( 11 ) == 1u );
        CHECK( filters.sampleLayer( 10 ) == SKY );
    }

    TEST_CASE( "A retired capture whose filter partly fails is not repaired", "[lighting][ibl]" )
    {
        SceneEnvironmentProbePool::FilterQueue filters;
        SceneEnvironmentProbePool::FilterResult result{};
        constexpr U16 SKY = Config::MAX_REFLECTIVE_PROBES_PER_PASS;
        REQUIRE( filters.allocateSlice( false, 0u, 10 ) == 0u );
        filters.enqueue( 0u, 10 );
        filters.advance();
        filters.retireFiltered();
        filters.advance();
        result._expected = 2u;
        result._issued   = 1u;
        filters.finishFilter( 0u, result );
        // The probe is drawn again anyway, so the retired capture is neither repaired nor shown
        CHECK( filters.empty() );
        CHECK( filters.sampleLayer( 10 ) == SKY );

        filters.beginPass();
        REQUIRE( filters.allocateSlice( false, 0u, 10 ) == 0u );
        filters.enqueue( 0u, 10 );
        filters.advance();
        filters.advance();
        result._expected = 2u;
        result._issued   = 2u;
        filters.finishFilter( 0u, result );
        CHECK( filters.empty() );
        CHECK( filters.sampleLayer( 10 ) == 0u );
    }

    TEST_CASE( "A probe whose retired capture is still queued captures again once it is filtered", "[lighting][ibl]" )
    {
        SceneEnvironmentProbePool::FilterQueue filters;
        constexpr U16 SKY     = Config::MAX_REFLECTIVE_PROBES_PER_PASS;
        constexpr U16 INVALID = Config::MAX_REFLECTIVE_PROBES_PER_PASS;
        // The revised sky light is queued first, and a probe captured in the same frame waits behind it
        filters.enqueue( SKY );
        REQUIRE( filters.allocateSlice( false, 0u, 10 ) == 0u );
        filters.enqueue( 0u, 10 );
        filters.advance();
        REQUIRE( filters.filtering( SKY ) );
        filters.retireFiltered();

        // The dirty probe cannot capture over a source that is still queued, so it stays dirty until that entry drains
        for ( U8 step = 0u; step < 3u; ++step )
        {
            filters.beginPass();
            CHECK( filters.pending( 0u ) );
            CHECK( filters.allocateSlice( false, 0u, 10 ) == INVALID );
            CHECK( filters.sampleLayer( 10 ) == SKY );
            filters.advance();
        }
        REQUIRE( filters.empty() );
        CHECK( filters.sampleLayer( 10 ) == SKY );

        filters.beginPass();
        REQUIRE( filters.allocateSlice( false, 0u, 10 ) == 0u );
        filters.enqueue( 0u, 10 );
        filters.advance();
        CHECK( filters.sampleLayer( 10 ) == 0u );
        filters.advance();
        CHECK( filters.sampleLayer( 10 ) == 0u );
    }

    TEST_CASE( "Recovery accounts for disabled probes that retain their reservation", "[lighting][ibl]" )
    {
        SceneEnvironmentProbePool::FilterQueue filters;
        constexpr size_t COUNT = Config::MAX_REFLECTIVE_PROBES_PER_PASS;
        REQUIRE( filters.allocateSlice( true, 0u, 10 ) == 0u );
        filters.enqueue( 0u, 10 );
        filters.forgetLayer( 0u );
        filters.beginPass();
        CHECK_FALSE( filters.fitsOnDemand( COUNT ) );
        CHECK( filters.fitsOnDemand( COUNT - 1u ) );
        filters.unlockSlice( 0u );
        CHECK( filters.fitsOnDemand( COUNT ) );
        CHECK( filters.pending( 0u ) );
    }

    TEST_CASE( "Probe fallback skips pending and locked layers and leaves room for a displaced neighbour", "[lighting][ibl]" )
    {
        SceneEnvironmentProbePool::FilterQueue filters;
        constexpr U16 SKY = Config::MAX_REFLECTIVE_PROBES_PER_PASS;
        filters.enqueue( 0u, 10 );
        REQUIRE( filters.allocateSlice( true, 1u, 11 ) == 1u );
        REQUIRE( filters.allocateSlice( false, SKY, 12 ) == 2u );
        filters.enqueue( 2u, 12 );
        REQUIRE( filters.allocateSlice( false, 2u, 13 ) == 3u );
        filters.enqueue( 3u, 13 );
        REQUIRE( filters.allocateSlice( false, 1u, 14 ) == 4u );
        filters.enqueue( 4u, 14 );
        filters.beginPass();
        CHECK( filters.allocateSlice( false, SKY, 15 ) == 5u );
        CHECK( filters.allocateSlice( false, SKY, 16 ) == SKY );
        CHECK( filters.sampleLayer( 12 ) == SKY );
        CHECK( filters.sampleLayer( 0 ) == SKY );
        for ( I64 owner : { 10, 12, 13, 14 } )
        {
            const U16 layer = filters.front();
            filters.advance();
            CHECK( filters.sampleLayer( owner ) == layer );
            filters.advance();
            CHECK( filters.sampleLayer( owner ) == layer );
        }
        filters.beginPass();
        REQUIRE( filters.allocateSlice( false, SKY, 19 ) == 5u );
        filters.enqueue( 5u, 19 );
        CHECK( filters.sampleLayer( 10 ) == 0u );
        REQUIRE( filters.allocateSlice( false, SKY, 20 ) == 0u );
        filters.enqueue( 0u, 20 );
        CHECK( filters.sampleLayer( 10 ) == SKY );
        CHECK( filters.sampleLayer( 20 ) == SKY );
        CHECK( filters.sampleLayer( 13 ) == 3u );
        REQUIRE( filters.allocateSlice( false, 0u, 21 ) == 2u );
        filters.enqueue( 2u, 21 );
        CHECK( filters.sampleLayer( 12 ) == SKY );
        filters.forgetLayer( 3u );
        CHECK( filters.sampleLayer( 13 ) == SKY );
        filters.beginPass();
        CHECK( filters.allocateSlice( false, 0u, 13 ) == 3u );
    }

    TEST_CASE( "Locking and releasing a captured probe does not release its pending reads", "[lighting][ibl][warmup]" )
    {
        SceneEnvironmentProbePool::FilterQueue filters;
        REQUIRE( filters.allocateSlice( false, 0u, 10 ) == 0u );
        filters.enqueue( 0u, 10 );
        REQUIRE( filters.allocateSlice( true, 0u, 10 ) == 0u );
        filters.beginPass();
        CHECK( filters.pending( 0u ) );
        filters.unlockSlice( 0u );
        CHECK( filters.allocateSlice( false, 0u, 10 ) == Config::MAX_REFLECTIVE_PROBES_PER_PASS );
        filters.advance();
        filters.advance();
        CHECK( filters.allocateSlice( false, 0u, 10 ) == 0u );
    }

    TEST_CASE( "Deferred probes keep their material layer when an earlier probe becomes clean", "[lighting][ibl][warmup]" )
    {
        SceneEnvironmentProbePool::FilterQueue filters;
        constexpr U16 INVALID = Config::MAX_REFLECTIVE_PROBES_PER_PASS;
        REQUIRE( filters.allocateSlice( false, 0u, 10 ) == 0u );
        REQUIRE( filters.allocateSlice( false, 1u, 11 ) == 1u );
        filters.enqueue( 0u, 10 );
        filters.enqueue( 1u, 11 );
        filters.advance();
        filters.beginPass();
        CHECK( filters.allocateSlice( false, 0u, 10 ) == INVALID );
        CHECK( filters.allocateSlice( false, 1u, 11 ) == INVALID );
        CHECK( filters.allocateSlice( false, 2u, 12 ) == 2u );
        filters.advance();
        filters.beginPass();
        REQUIRE( filters.allocateSlice( false, 0u, 10 ) == 0u );
        filters.enqueue( 0u, 10 );
        CHECK( filters.allocateSlice( false, 1u, 11 ) == INVALID );
        filters.advance();
        filters.advance();
        filters.beginPass();
        CHECK( filters.allocateSlice( false, 1u, 11 ) == 1u );
        CHECK( filters.pending( 0u ) );
    }

    TEST_CASE( "Probe layers remain reserved through the last filter read", "[lighting][ibl][warmup]" )
    {
        using Stage = SceneEnvironmentProbePool::ComputationStages;
        SceneEnvironmentProbePool::FilterQueue filters;
        const U16 sky = SceneEnvironmentProbePool::SkyProbeLayerIndex();
        filters.enqueue( 0u );
        filters.enqueue( sky );
        CHECK_FALSE( filters.pending( 1u ) );

        for ( const Stage stage : { Stage::MIP_MAP_SOURCE, Stage::FILTER_LIGHTING } )
        {
            REQUIRE_FALSE( filters.empty() );
            CHECK( filters.front() == 0u );
            CHECK( filters.stage() == stage );
            CHECK( filters.pending( 0u ) );
            CHECK( filters.pending( sky ) );
            filters.enqueue( 0u );
            filters.advance();
        }

        CHECK_FALSE( filters.pending( 0u ) );
        REQUIRE_FALSE( filters.empty() );
        CHECK( filters.front() == sky );
        filters.enqueue( 0u );
        for ( U16 layer : { sky, U16{ 0u } } )
        {
            for ( const Stage stage : { Stage::MIP_MAP_SOURCE, Stage::FILTER_LIGHTING } )
            {
                REQUIRE_FALSE( filters.empty() );
                CHECK( filters.front() == layer );
                CHECK( filters.stage() == stage );
                filters.advance();
            }
        }
        CHECK( filters.empty() );
    }

    TEST_CASE("Probe roughness maps onto the mips large enough to hold a specular lobe", "[lighting][ibl]")
    {
        CHECK(SceneEnvironmentProbePool::RoughnessMipCount(256u) == 8u - Config::REFLECTION_PROBE_ROUGHNESS_TAIL_MIPS);
        CHECK(SceneEnvironmentProbePool::RoughnessMipCount(128u) == 7u - Config::REFLECTION_PROBE_ROUGHNESS_TAIL_MIPS);

        // A probe too small to spare the tail still needs one mip step, or every roughness would read mip 0.
        CHECK(SceneEnvironmentProbePool::RoughnessMipCount(4u) == 1u);
        CHECK(SceneEnvironmentProbePool::RoughnessMipCount(1u) == 1u);
        CHECK(SceneEnvironmentProbePool::RoughnessMipCount(0u) == 1u);
    }

    TEST_CASE("A world AO ceiling clips the rendered span, including the margin above static geometry", "[lighting][shadows][worldAO]")
    {
        using Span = std::array<F32, 2>;
        WorldAOCacheKey key{ ._height = { -10.f, 80.f } };
        CHECK(WorldAOVerticalSpan(key, 50.f) == Span{ -60.f, 130.f });
        key._ceiling = 500.f;
        CHECK(WorldAOVerticalSpan(key, 50.f) == Span{ -60.f, 130.f });
        // A moving roof can sit above everything static
        key._ceiling = 90.f;
        CHECK(WorldAOVerticalSpan(key, 50.f) == Span{ -60.f, 90.f });
        key._ceiling = 12.f;
        CHECK(WorldAOVerticalSpan(key, 50.f) == Span{ -60.f, 12.f });
        // A moving roof can also sit below everything static
        key._ceiling = -20.f;
        CHECK(WorldAOVerticalSpan(key, 50.f) == Span{ -60.f, -20.f });
        // The span never turns over
        key._ceiling = -500.f;
        CHECK(WorldAOVerticalSpan(key, 50.f) == Span{ -501.f, -500.f });
    }

    TEST_CASE("The world AO ceiling round-trips through scene XML and rejects bad values", "[scene][worldAO][xml]")
    {
        platformInitRunListener::PlatformInit();

        XML::Document scene;
        CHECK(LoadSceneWorldAOCeiling(scene.root()) == F32_MAX);
        SaveSceneWorldAOCeiling(scene.root(), F32_MAX);
        CHECK_FALSE(scene.root().child("options").child("worldAOCeiling").valid());
        SaveSceneWorldAOCeiling(scene.root(), 12.5f);
        CHECK(LoadSceneWorldAOCeiling(scene.root()) == 12.5f);
        SaveSceneWorldAOCeiling(scene.root(), F32_MAX);
        CHECK_FALSE(scene.root().child("options").child("worldAOCeiling").valid());

        for (const std::string_view value : { "inf", "nan", "high", "-100000000" })
        {
            CAPTURE(value);
            scene.root().ensureChild("options").ensureChild("worldAOCeiling").setText(value);
            CHECK(LoadSceneWorldAOCeiling(scene.root()) == F32_MAX);
        }
    }

    TEST_CASE("Scene rain round-trips through scene XML, clamps and rejects bad values", "[scene][weather][xml]")
    {
        platformInitRunListener::PlatformInit();

        XML::Document scene;
        CHECK(LoadSceneRain(scene.root()) == 0.f);
        SaveSceneRain(scene.root(), 0.35f);
        CHECK(LoadSceneRain(scene.root()) == 0.35f);
        SaveSceneRain(scene.root(), 0.f);
        CHECK_FALSE(scene.root().child("weather").child("rain").valid());

        for (const auto& [text, expected] : { std::pair{ "2", 1.f }, std::pair{ "-1", 0.f }, std::pair{ "nan", 0.f }, std::pair{ "heavy", 0.f } })
        {
            CAPTURE(text);
            scene.root().ensureChild("weather").ensureChild("rain").setText(text);
            CHECK(LoadSceneRain(scene.root()) == expected);
        }
    }

    TEST_CASE("World AO reuses coverage until content or its retained footprint changes", "[lighting][shadows][worldAO]")
    {
        WorldAOCacheKey key
        {
            ._sceneGUID = 42,
            ._revision = 7u,
            ._center = {100.f, -200.f},
            ._height = {-10.f, 80.f},
            ._renderMask = 7u
        };
        const U8 level = to_U8(GENERATE(range(0, to_I32(Config::Lighting::WORLD_AO_LEVEL_COUNT))));
        const F32 recenterDistance = WorldAORecenterDistance(level);
        WorldAOCacheState cache{};
        CHECK(cache.needsRefresh(key, false, recenterDistance));
        cache._key = key;
        cache._valid = true;
        CHECK_FALSE(cache.needsRefresh(key, false, recenterDistance));
        CHECK(cache.needsRefresh(key, true, recenterDistance));

        SECTION("A new ceiling changes what a level contains")
        {
            key._ceiling = 12.f;
            CHECK(cache.needsRefresh(key, false, recenterDistance));
            cache._key = key;
            CHECK_FALSE(cache.needsRefresh(key, false, recenterDistance));
        }
        SECTION("Small camera movements preserve the original footprint and matrix")
        {
            key._center[0] += recenterDistance - 1.f;
            key._center[1] -= recenterDistance - 1.f;
            CHECK_FALSE(cache.needsRefresh(key, false, recenterDistance));
            CHECK(cache._key._center == std::array<F32, 2>{{100.f, -200.f}});
        }
        SECTION("Each horizontal boundary forces a new footprint")
        {
            for (size_t axis = 0u; axis < 2u; ++axis)
            {
                for (const F32 sign : {-1.f, 1.f})
                {
                    auto moved = key;
                    moved._center[axis] += sign * recenterDistance;
                    CHECK(cache.needsRefresh(moved, false, recenterDistance));
                }
            }
        }
        SECTION("Scene changes cannot reuse another scene's shared level")
        {
            ++key._sceneGUID;
            CHECK(cache.needsRefresh(key, false, recenterDistance));
        }
        SECTION("Geometry and material revisions invalidate coverage")
        {
            ++key._revision;
            CHECK(cache.needsRefresh(key, false, recenterDistance));
        }
        SECTION("Height and debug visibility changes invalidate coverage")
        {
            key._height[1] += 1.f;
            CHECK(cache.needsRefresh(key, false, recenterDistance));
            key._height = cache._key._height;
            key._renderMask ^= 1u;
            CHECK(cache.needsRefresh(key, false, recenterDistance));
        }
        SECTION("Target recreation invalidates an otherwise matching cache")
        {
            cache._valid = false;
            CHECK(cache.needsRefresh(key, false, recenterDistance));
        }
    }

    TEST_CASE("World AO levels are ordered from fine to coarse and recentre on whole texels", "[lighting][shadows][worldAO]")
    {
        for (U8 level = 0u; level < Config::Lighting::WORLD_AO_LEVEL_COUNT; ++level)
        {
            CAPTURE(level);
            const F32 texel = WorldAOTexelSize(level);
            if (level > 0u)
            {
                CHECK(WorldAOLevelExtent(level) > WorldAOLevelExtent(level - 1u));
            }

            const std::array<F32, 2> snapped = WorldAOSnapCenter({1234.567f, -987.654f}, level);
            for (size_t axis = 0u; axis < 2u; ++axis)
            {
                const F32 texels = snapped[axis] / texel;
                CHECK(texels == Catch::Approx(std::round(texels)).margin(1e-3f));
            }
            CHECK(std::abs(snapped[0] - 1234.567f) <= texel * 0.5f + 1e-3f);
            CHECK(std::abs(snapped[1] + 987.654f) <= texel * 0.5f + 1e-3f);
            // Snapping a snapped centre is stable, so a still camera keeps its level.
            CHECK(WorldAOSnapCenter(snapped, level) == snapped);
        }
    }

    TEST_CASE("World AO renders one stale level per frame and lets every stale level take its turn", "[lighting][shadows][worldAO]")
    {
        constexpr U8 count = Config::Lighting::WORLD_AO_LEVEL_COUNT;
        constexpr U8 coarsest = count - 1u;

        WorldAOStaleLevels stale{};
        for (U8 last = 0u; last < count; ++last)
        {
            CHECK(WorldAONextLevel(stale, last) == count);
        }

        for (U8 level = 0u; level < count; ++level)
        {
            stale.fill(false);
            stale[level] = true;
            for (U8 last = 0u; last < count; ++last)
            {
                CHECK(WorldAONextLevel(stale, last) == level);
            }
        }

        // A scene that invalidates every level on every frame still refreshes all of them.
        stale.fill(true);
        std::array<U8, count> rendered{};
        U8 last = coarsest;
        for (U8 frame = 0u; frame < count * 3u; ++frame)
        {
            const U8 level = WorldAONextLevel(stale, last);
            REQUIRE(level < count);
            CHECK(level != last);
            ++rendered[level];
            last = level;
        }
        for (const U8 times : rendered)
        {
            CHECK(times == 3u);
        }

        // The first refresh after start-up is the coarsest level, which covers the whole view.
        CHECK(WorldAONextLevel(stale, to_U8(count - 2u)) == coarsest);
    }

    TEST_CASE("Coverage passes exclude vegetation, skinned geometry and terrain independently", "[lighting][shadows][worldAO]")
    {
        constexpr U16 vegetation = to_base(CullOptions::CULL_VEGETATION_NODES);
        constexpr U16 skinned = to_base(CullOptions::CULL_SKINNED_NODES);
        constexpr U16 terrain = to_base(CullOptions::CULL_TERRAIN_NODES);
        for (const bool isVegetation : {false, true})
        {
            for (const bool isSkinned : {false, true})
            {
                for (const bool isTerrain : {false, true})
                {
                    CHECK_FALSE(RenderPassCuller::CullGeometryCategory(0u, isVegetation, isSkinned, isTerrain));
                    CHECK(RenderPassCuller::CullGeometryCategory(vegetation, isVegetation, isSkinned, isTerrain) == isVegetation);
                    CHECK(RenderPassCuller::CullGeometryCategory(skinned, isVegetation, isSkinned, isTerrain) == isSkinned);
                    CHECK(RenderPassCuller::CullGeometryCategory(terrain, isVegetation, isSkinned, isTerrain) == isTerrain);
                    CHECK(RenderPassCuller::CullGeometryCategory(vegetation | skinned | terrain, isVegetation, isSkinned, isTerrain) ==
                          (isVegetation || isSkinned || isTerrain));
                }
            }
        }

        constexpr U16 trees = to_base(CullOptions::CULL_TREE_NODES);
        CHECK_FALSE(RenderPassCuller::CullGeometryCategory(trees, true, false, false, false, false));
        CHECK(RenderPassCuller::CullGeometryCategory(trees, false, false, false, false, true));
        CHECK_FALSE(RenderPassCuller::CullGeometryCategory(0u, false, false, false, false, true));
    }

    TEST_CASE("Local contact casters respect shadow variant exclusions and instance overrides", "[lighting][shadows][local]")
    {
        const RenderStagePass cube = ShadowMap::LocalCasterPass(ShadowType::CUBEMAP);
        const RenderStagePass spot = ShadowMap::LocalCasterPass(ShadowType::SINGLE);
        SceneNodeRenderState source{};
        SceneNodeRenderState instance{};
        source.addToDrawExclusionMask(RenderStage::SHADOW, RenderPassType::COUNT, static_cast<RenderStagePass::VariantType>(ShadowType::CUBEMAP));
        CHECK_FALSE(instance.drawState(cube, true, &source));
        CHECK(instance.drawState(spot, true, &source));
        source.addToDrawExclusionMask(RenderStage::SHADOW, RenderPassType::COUNT, static_cast<RenderStagePass::VariantType>(ShadowType::SINGLE));
        CHECK_FALSE(instance.drawState(spot, true, &source));
        CHECK(instance.drawState(ShadowMap::WorldAOStagePass(), true, &source));
        instance.setDrawStateOverride(cube, true);
        CHECK(instance.drawState(cube, true, &source));
        CHECK_FALSE(instance.drawState(spot, true, &source));
    }

    TEST_CASE("Local contact casters conservatively reject per-light and cubemap-face exclusions", "[lighting][shadows][local]")
    {
        const RenderStagePass cube = ShadowMap::LocalCasterPass(ShadowType::CUBEMAP);
        const RenderStagePass spot = ShadowMap::LocalCasterPass(ShadowType::SINGLE);

        {
            SceneNodeRenderState source{};
            SceneNodeRenderState instance{};
            // CSM / World AO exclusions must leave unrestricted local shadow casters eligible.
            source.addToDrawExclusionMask(RenderStage::SHADOW, RenderPassType::COUNT,
                                          static_cast<RenderStagePass::VariantType>(ShadowType::CSM));
            source.addToDrawExclusionMask(RenderStage::SHADOW, RenderPassType::COUNT,
                                          ShadowMap::WORLD_AO_VARIANT,
                                          ShadowMap::WORLD_AO_PASS_INDEX);
            CHECK(instance.drawStateForAllSubPasses(cube, true, &source));
            CHECK(instance.drawStateForAllSubPasses(spot, true, &source));

            // Excluding one spot light index must keep the shared local-caster flag conservative.
            source.addToDrawExclusionMask(RenderStage::SHADOW, RenderPassType::COUNT,
                                          static_cast<RenderStagePass::VariantType>(ShadowType::SINGLE), 0u);
            CHECK(instance.drawStateForAllSubPasses(cube, true, &source));
            CHECK_FALSE(instance.drawStateForAllSubPasses(spot, true, &source));

            // An explicit instance override re-enabling that light restores shared eligibility.
            instance.setDrawStateOverride({RenderStage::SHADOW, RenderPassType::COUNT, 0u,
                                           static_cast<RenderStagePass::VariantType>(ShadowType::SINGLE),
                                           RenderStagePass::PassIndex::COUNT}, true);
            CHECK(instance.drawStateForAllSubPasses(spot, true, &source));
        }

        {
            SceneNodeRenderState source{};
            SceneNodeRenderState instance{};
            instance.addToDrawExclusionMask(RenderStage::SHADOW, RenderPassType::COUNT,
                                            static_cast<RenderStagePass::VariantType>(ShadowType::CUBEMAP),
                                            g_AllIndicesID, RenderStagePass::PassIndex::PASS_2);
            CHECK_FALSE(instance.drawStateForAllSubPasses(cube, true, &source));
            CHECK(instance.drawStateForAllSubPasses(spot, true, &source));
        }
    }

    TEST_CASE("Generic draw masks resolve defaults and per-instance overrides without changing shared resources", "[rendering][worldAO]")
    {
        SceneNodeRenderState source{};
        SceneNodeRenderState first{};
        SceneNodeRenderState second{};
        const RenderStagePass coverage = ShadowMap::WorldAOStagePass();
        RenderStagePass mainPass = coverage;
        mainPass._passType = RenderPassType::MAIN_PASS;
        source.addToDrawExclusionMask(RenderStage::SHADOW);
        CHECK_FALSE(first.drawState(coverage, true, &source));
        CHECK_FALSE(first.drawState(mainPass, true, &source));
        first.setDrawStateOverride(coverage, true);
        CHECK(first.drawState(coverage, false, &source));
        CHECK(first.drawState(mainPass, false, &source));
        CHECK_FALSE(second.drawState(coverage, false, &source));
        CHECK_FALSE(source.drawState(coverage));
        CHECK(first.drawState({RenderStage::DISPLAY, RenderPassType::MAIN_PASS}, true, &source));
        CHECK(first.drawState({RenderStage::REFLECTION, RenderPassType::MAIN_PASS}, true, &source));
        CHECK_FALSE(first.drawState({RenderStage::SHADOW, RenderPassType::MAIN_PASS, 0u, coverage._variant}, true, &source));

        source.drawState(false);
        CHECK_FALSE(first.drawState(coverage, true, &source));
        source.drawState(true);
        first.setDrawStateOverride(coverage, false);
        CHECK_FALSE(first.drawState(coverage, true, &source));
        first.clearDrawStateOverride(coverage);
        CHECK_FALSE(first.drawStateOverride(coverage).has_value());
        CHECK_FALSE(first.drawState(coverage, true, &source));
    }

    TEST_CASE("Draw mask specificity takes precedence over broad rules and revisions track real edits", "[rendering][worldAO]")
    {
        SceneNodeRenderState state{};
        const RenderStagePass coverage = ShadowMap::WorldAOStagePass();
        const RenderStagePass shadows{RenderStage::SHADOW, RenderPassType::COUNT, g_AllIndicesID,
                                     RenderStagePass::VariantType::COUNT, RenderStagePass::PassIndex::COUNT};
        state.setDrawStateOverride(coverage, true);
        state.setDrawStateOverride(shadows, false);
        CHECK(state.drawState(coverage, false));
        const U64 revision = state.coverageRevision();
        state.setDrawStateOverride(coverage, true);
        CHECK(state.coverageRevision() == revision);
        state.setDrawStateOverride(coverage, false);
        CHECK(state.coverageRevision() == revision + 1u);
        CHECK_FALSE(state.drawState(coverage, true));
        state.setDrawStateOverride(coverage, true);
        CHECK(state.drawState(coverage, false));
        state.clearDrawStateOverride(coverage);
        CHECK_FALSE(state.drawState(coverage, true));
        const U64 afterClear = state.coverageRevision();
        state.clearDrawStateOverride(coverage);
        CHECK(state.coverageRevision() == afterClear);
        state.clearDrawStateOverride(shadows);
        CHECK(state.drawState(coverage, true));
        CHECK_FALSE(state.drawState(coverage, false));
    }

    TEST_CASE("World AO category exclusions are defaults rather than irreversible bans", "[rendering][worldAO]")
    {
        const U16 flags = ShadowMap::WorldAOCullFlags();
        const RenderStagePass coverage = ShadowMap::WorldAOStagePass();
        for (U8 categories = 0u; categories < 16u; ++categories)
        {
            SceneNodeRenderState state{};
            const bool defaultState = !RenderPassCuller::CullGeometryCategory(flags,
                (categories & 1u) != 0u, (categories & 2u) != 0u, (categories & 4u) != 0u, (categories & 8u) != 0u);
            CHECK(defaultState == (categories == 0u));
            CHECK(state.drawState(coverage, defaultState) == defaultState);
            state.setDrawStateOverride(coverage, true);
            CHECK(state.drawState(coverage, defaultState));
            state.setDrawStateOverride(coverage, false);
            CHECK_FALSE(state.drawState(coverage, defaultState));
            state.clearDrawStateOverride(coverage);
            CHECK(state.drawState(coverage, defaultState) == defaultState);
        }
    }

    TEST_CASE("Node coverage revisions track visibility and new pass exclusions", "[lighting][shadows][worldAO]")
    {
        SceneNodeRenderState state{};
        const U64 initial = state.coverageRevision();
        state.drawState(true);
        CHECK(state.coverageRevision() == initial);
        state.drawState(false);
        CHECK(state.coverageRevision() == initial + 1u);
        state.drawState(false);
        CHECK(state.coverageRevision() == initial + 1u);
        state.drawState(true);
        CHECK(state.coverageRevision() == initial + 2u);
        state.addToDrawExclusionMask(RenderStage::SHADOW);
        CHECK(state.coverageRevision() == initial + 3u);
        state.addToDrawExclusionMask(RenderStage::SHADOW);
        CHECK(state.coverageRevision() == initial + 3u);
    }

    TEST_CASE("Imported foliage can exclude world AO without changing directional shadows", "[lighting][shadows][worldAO]")
    {
        SceneNodeRenderState state{};
        const RenderStagePass worldAO = ShadowMap::WorldAOStagePass();
        state.addToDrawExclusionMask(RenderStage::SHADOW, RenderPassType::COUNT, worldAO._variant, worldAO._index);
        CHECK_FALSE(state.drawState(worldAO));
        CHECK_FALSE(state.drawState({RenderStage::SHADOW, RenderPassType::MAIN_PASS, worldAO._index, worldAO._variant}));
        CHECK(state.drawState({RenderStage::SHADOW, RenderPassType::MAIN_PASS, 0u, static_cast<RenderStagePass::VariantType>(ShadowType::CSM)}));
        CHECK(state.drawState({RenderStage::DISPLAY, RenderPassType::MAIN_PASS}));
        CHECK(state.drawState({RenderStage::REFLECTION, RenderPassType::MAIN_PASS}));
    }

    TEST_CASE( "Shadow matrices apply the XY bias after projection", "[lighting][shadows]" )
    {
        const mat4<F32> view = Camera::LookAt( float3{ 4.f, 3.f, 6.f }, float3{ 0.f, 0.f, 0.f }, float3{ 0.f, 1.f, 0.f } );
        const mat4<F32> projection = Camera::Perspective( 90.f, 1.f, 0.1f, 100.f );
        const mat4<F32> viewProjection = mat4<F32>::Multiply( projection, view );
        const mat4<F32> biased = ShadowMap::BiasedViewProjection( viewProjection );
        const mat4<F32> wrongOrder = mat4<F32>::Multiply( viewProjection, MAT4_BIAS_ZERO_ONE_Z );

        for ( const float4& world : std::array<float4, 3>{ float4{ 0.f, 0.f, 0.f, 1.f },
                                                          float4{ 1.f, 0.f, 0.f, 1.f },
                                                          float4{ 0.f, 1.f, 1.f, 1.f } } )
        {
            const float4 clip = viewProjection * world;
            const float4 result = biased * world;
            REQUIRE( clip.w > 0.f );
            CHECK( result.x == Catch::Approx( 0.5f * ( clip.x + clip.w ) ).margin( 0.0001f ) );
            CHECK( result.y == Catch::Approx( 0.5f * ( clip.y + clip.w ) ).margin( 0.0001f ) );
            const F32 forwardDepth = ToDeviceDepth( clip.z / clip.w );
            CHECK( result.z == Catch::Approx( clip.w * forwardDepth ).margin( 0.0001f ) );
            CHECK( result.w == Catch::Approx( clip.w ).margin( 0.0001f ) );
        }

        const float4 reference{ 0.f, 0.f, 0.f, 1.f };
        CHECK( ( wrongOrder * reference ).x != Catch::Approx( ( biased * reference ).x ) );
    }

    TEST_CASE("Shadow strength attenuates occlusion without dimming lit pixels", "[lighting][shadows]")
    {
        const auto visibility = [](const F32 shadow, const F32 strength)
        {
            return std::clamp(SHADOW_VISIBILITY_WITH_STRENGTH(shadow, strength), 0.f, 1.f);
        };

        for (const F32 strength : { 0.f, 0.25f, 1.f, 2.f, 10.f })
        {
            CHECK(visibility(1.f, strength) == 1.f);
        }
        for (const F32 shadow : { 0.f, 0.25f, 0.5f, 1.f })
        {
            CHECK(visibility(shadow, 0.f) == 1.f);
            CHECK(visibility(shadow, 1.f) == Catch::Approx(shadow));
        }
        CHECK(visibility(0.f, 0.25f) == Catch::Approx(0.75f));
        CHECK(visibility(0.5f, 0.5f) == Catch::Approx(0.75f));
        CHECK(visibility(0.75f, 2.f) == Catch::Approx(0.5f));
        CHECK(visibility(0.f, 10.f) == 0.f);
    }

    TEST_CASE("Maximum light bleed bias has a finite limiting visibility", "[lighting][shadows]")
    {
        const auto reduce = [](const F32 bound, const F32 bias)
        {
            using std::clamp;
            return SHADOW_REDUCE_LIGHT_BLEED(bound, bias);
        };
        const F32 almostOne = std::nextafter(1.f, 0.f);
        for (const F32 bound : { 0.f, 0.25f, 0.5f, 0.75f, almostOne, 1.f })
        {
            for (const F32 bias : { 0.f, 0.02f, 0.5f, almostOne, 1.f })
            {
                const F32 visibility = reduce(bound, bias);
                CHECK(std::isfinite(visibility));
                CHECK(visibility >= 0.f);
                CHECK(visibility <= 1.f);
            }
            CHECK(reduce(bound, 0.f) == Catch::Approx(bound));
            CHECK(reduce(bound, 1.f) == (bound == 1.f ? 1.f : 0.f));
        }
        CHECK(reduce(0.5f, 0.2f) == Catch::Approx(0.375f));
        CHECK(reduce(1.f, almostOne) == 1.f);
        CHECK(reduce(almostOne, almostOne) == 0.f);
    }

    TEST_CASE("Cascade blur preserves slopes and nearer casters while rejecting distant background", "[lighting][shadows][csm]")
    {
        using std::clamp;
        using std::max;
        using std::min;
        using std::sqrt;
        constexpr F32 slope = 0.006f;
        for (U8 split = 0u; split < Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT; ++split)
        {
            const F32 spacing = ShadowBlurTexelScale(split);
            constexpr F32 planeVariance = 0.25f * slope * slope;
            const F32 stepSq = CSM_BLUR_STEP_SQ(planeVariance, planeVariance, spacing * spacing);
            // A flat surface can acquire slightly negative variance from rounding.
            const F32 flatStepSq = CSM_BLUR_STEP_SQ(-1e-8f, 0.f, spacing * spacing);
            const F32 width = CSM_BLUR_DEPTH_WIDTH(2048.f) * spacing;
            const F32 floorSq = width * width;
            CHECK(CSM_BLUR_WEIGHT(0.f, flatStepSq, 1.f, floorSq) == 1.f);
            for (const F32 offset : { 1.f, 2.f, 3.f })
            {
                const F32 distance = offset * spacing;
                const F32 fraction = distance - std::floor(distance);
                const F32 tapVariance = planeVariance + fraction * (1.f - fraction) * slope * slope;
                const F32 delta = CSM_BLUR_DEPTH_DELTA(distance * slope, 0.f, tapVariance, planeVariance);
                CHECK(CSM_BLUR_WEIGHT(delta * delta, stepSq, offset * offset, floorSq) == Catch::Approx(1.f));
                const F32 jump = 0.05f * std::min(offset * spacing, 1.f);
                CHECK(CSM_BLUR_WEIGHT(jump * jump, flatStepSq, offset * offset, floorSq) == 0.f);
            }
            // Two MSAA samples at depths 0.4 and 0.6 resolve to a mean of 0.5 and variance of 0.01.
            const F32 mixedStepSq = CSM_BLUR_STEP_SQ(0.01f, 0.f, spacing * spacing);
            const F32 foreground = CSM_BLUR_DEPTH_DELTA(0.4f, 0.5f, 0.f, 0.01f);
            const F32 background = CSM_BLUR_DEPTH_DELTA(0.6f, 0.5f, 0.f, 0.01f);
            CHECK(CSM_BLUR_WEIGHT(foreground * foreground, mixedStepSq, 1.f, floorSq) == 1.f);
            CHECK(CSM_BLUR_WEIGHT(background * background, mixedStepSq, 1.f, floorSq) == 0.f);
            const F32 transition = CSM_BLUR_WEIGHT(2.f * floorSq, stepSq, 1.f, floorSq);
            CHECK(transition > 0.f);
            CHECK(transition < 1.f);
        }
    }

    TEST_CASE("Cube capture cameras match the cube sampler on every face and shared edge", "[lighting][shadows][local][ibl]")
    {
        // Shadow, reflection and sky light captures all aim their face cameras through CubeFaceDirection
        // and CubeFaceUp, so one basis holds for every cube a shader samples by direction.
        // Invert the cube sampler's (s,t) coordinates on each face, including all
        // twelve edges. Off-centre witnesses distinguish mirrored seams.
        for (const F32 s : { -1.f, 0.25f, 1.f })
        {
            for (const F32 t : { -1.f, -0.5f, 1.f })
            {
                const std::array<float3, 6> rays
                {{
                    { 1.f, -t, -s }, { -1.f, -t, s }, { s, 1.f, t },
                    { s, -1.f, -t }, { s, -t, 1.f }, { -s, -t, -1.f }
                }};
                for (size_t i = 0u; i < rays.size(); ++i)
                {
                    CAPTURE(i, s, t);
                    const float3& direction = CubeFaceDirection(to_U8(i));
                    const mat4<F32> view = Camera::LookAt(VECTOR3_ZERO, direction, CubeFaceUp(direction));
                    const float4 position = view * float4(rays[i], 1.f);
                    CHECK(position.x == Catch::Approx(s));
                    CHECK(position.y == Catch::Approx(t));
                    CHECK(position.z == Catch::Approx(-1.f));
                }
            }
        }
    }

    TEST_CASE("Spot shadow projection follows the light through both vertical directions", "[lighting][shadows][local][render_smoke]")
    {
        Camera camera{ "spot-shadow-test", Camera::Mode::STATIC };
        const float3 eye{ 3.f, 7.f, -2.f };
        const auto checkProjection = [&](const F32 pitch, const F32 yaw, const F32 roll)
        {
            CAPTURE(pitch, yaw, roll);
            const quatf rotation(Angle::to_RADIANS(Angle::DEGREES_F{ pitch }),
                                 Angle::to_RADIANS(Angle::DEGREES_F{ yaw }),
                                 Angle::to_RADIANS(Angle::DEGREES_F{ roll }));
            ConfigureSpotShadowCamera(camera, eye, rotation, 20.f);

            // A centre ray alone cannot reveal a quarter-turn of the sampling pattern.
            const float3 witness = eye + Rotate(float3{ 1.f, -0.5f, -4.f }, rotation);
            const mat4<F32> biased = ShadowMap::BiasedViewProjection(mat4<F32>::Multiply(camera.projectionMatrix(), camera.viewMatrix()));
            const float4 projected = biased * float4(witness, 1.f);
            REQUIRE(projected.w == Catch::Approx(4.f).margin(1e-4f));
            CHECK(projected.x / projected.w == Catch::Approx(0.625f).margin(1e-4f));
            CHECK(projected.y / projected.w == Catch::Approx(0.4375f).margin(1e-4f));
        };

        for (const F32 pitch : { -90.f, 90.f })
        {
            // With the beam vertical, world Z tilts it and world Y spins it in place.
            for (const F32 tilt : { -8.2f, -8.1f, -0.1f, 0.f, 0.1f, 8.1f, 8.2f })
            {
                checkProjection(pitch, 0.f, tilt);
            }
            checkProjection(pitch, 90.f, 0.f);
        }
        checkProjection(-20.f, 37.f, 15.f);
    }

    TEST_CASE("A subpixel penumbra does not hide an overlapping blocker from the contact search", "[lighting][shadows][local]")
    {
        using glm::mix;
        using glm::smoothstep;
        using std::max;
        using std::min;
        constexpr F32 receiver = 0.5f;
        constexpr F32 nearGap = 0.005f;
        constexpr F32 wideGap = 0.2f;
        constexpr F32 pixelWidth = 0.02f;
        const auto searchGap = [receiver](const F32 gap, const F32 wide)
        {
            return LOCAL_SHADOW_TRACE_GAP(gap, wide, receiver, LOCAL_SHADOW_CONTACT_WEIGHT(gap, receiver));
        };

        // A 1 m source radius, a receiver 5 m from the light and a 10 m far plane.
        CHECK(LOCAL_SHADOW_SCALE(nearGap, receiver, 1.f, 10.f) < pixelWidth);
        CHECK(LOCAL_SHADOW_SCALE(searchGap(nearGap, wideGap), receiver, 1.f, 10.f) > pixelWidth);
        CHECK(searchGap(nearGap, nearGap) == Catch::Approx(nearGap));
        CHECK(searchGap(wideGap, 0.4f) == Catch::Approx(wideGap));
        CHECK(searchGap(nearGap, 0.8f) <= receiver);

        // Only a nearby intersection may darken the lit half of a penumbra.
        using std::clamp;
        CHECK(LOCAL_SHADOW_CONTACT_SUPPORT(0.7f, nearGap, receiver) > 0.f);
        CHECK(LOCAL_SHADOW_CONTACT_SUPPORT(0.7f, wideGap, receiver) == 0.f);
        CHECK(LOCAL_SHADOW_CONTACT_SUPPORT(1.f, nearGap, receiver) == 0.f);
        CHECK(LOCAL_SHADOW_CONTACT_SUPPORT(0.f, wideGap, receiver) == 1.f);
    }

    TEST_CASE("A slanted contact plane stays fixed as the projected ray crosses a depth texel boundary", "[lighting][shadows][local]")
    {
        using glm::fract;
        // In a camera with a two-pixel focal length, the texels half a pixel
        // either side of the optical axis see the plane X + depth = 4 here.
        constexpr F32 leftDepth = 16.f / 3.f;
        constexpr F32 rightDepth = 16.f / 5.f;
        for (const F32 pixel : { 99.51f, 99.999f, 100.f, 100.001f, 100.49f })
        {
            CAPTURE(pixel);
            const F32 depth = pixel < 100.f ? leftDepth : rightDepth;
            const F32 rayX = (pixel - 100.f) * depth / 2.f;
            const F32 sampleX = rayX - LOCAL_SHADOW_TEXEL_OFFSET(pixel, depth, 2.f);
            CHECK(sampleX + depth == Catch::Approx(4.f).margin(1e-5f));
        }
    }

    TEST_CASE("Local shadow samples stay continuous across pixel scales and cell edges", "[lighting][shadows][local]")
    {
        using std::abs;
        using std::log2;
        using std::max;
        using glm::fract;
        using glm::mix;
        using glm::smoothstep;
        const auto noise = [](const F32 position, const F32 pixelWidth)
        {
            using std::exp2;
            using std::floor;
            const F32 octave = LOCAL_SHADOW_OCTAVE(pixelWidth * pixelWidth);
            const F32 wave = LOCAL_SHADOW_ANCHOR(position, octave);
            return LOCAL_SHADOW_NOISE(wave, octave);
        };

        for (const F32 position : { -3.137f, 0.183f, 12.34f })
        {
            CHECK(std::isfinite(noise(position, 0.f)));
            for (const F32 width : { 0.03125f, 0.25f, 1.f, 2.f })
            {
                const F32 left = noise(position, width * 0.9999f);
                const F32 right = noise(position, width * 1.0001f);
                CHECK(left == Catch::Approx(right).margin(1e-5f));
                CHECK(left == Catch::Approx(noise(2.f * position, 2.f * width * 0.9999f)).margin(1e-5f));
            }
        }
        for (const F32 edge : { -2.f, 0.f, 0.5f, 3.f })
        {
            CHECK(LOCAL_SHADOW_WAVE(edge - 1e-4f) == Catch::Approx(LOCAL_SHADOW_WAVE(edge + 1e-4f)).margin(1e-5f));
        }
    }

    TEST_CASE("Local penumbrae follow radial blocker distance and stay finite near the source", "[lighting][shadows][local]")
    {
        using std::max;
        using std::min;
        constexpr F32 floorVariance = LOCAL_SHADOW_MIN_VARIANCE(0.5f, 1e-7f);
        CHECK(LOCAL_SHADOW_GAP(0.5f, floorVariance, 0.5f, floorVariance) == 0.f);
        CHECK(LOCAL_SHADOW_GAP(0.6f, floorVariance, 0.5f, floorVariance) == 0.f);
        CHECK(LOCAL_SHADOW_GAP(0.4998f, floorVariance, 0.5f, floorVariance) == 0.f);
        CHECK(LOCAL_SHADOW_GAP(0.49f, 0.09f, 0.5f, floorVariance) <= 0.02f);
        // A 25 cm radius source and blocker at 2 m cast a 25 cm half-shadow at 4 m.
        CHECK(LOCAL_SHADOW_SCALE(0.2f, 0.4f, 0.25f, 10.f) * 0.25f == Catch::Approx(0.25f));
        CHECK(LOCAL_SHADOW_SCALE(0.1f, 0.2f, 0.25f, 20.f) == Catch::Approx(1.f));
        // A 5 cm source, blocker at 20 cm and receiver at 4 m need a search
        // reaching the full 95 cm penumbra on the lit side.
        const F32 wideScale = LOCAL_SHADOW_SCALE(0.38f, 0.4f, 0.05f, 10.f);
        CHECK(wideScale * 0.05f == Catch::Approx(0.95f));
        CHECK(LOCAL_SHADOW_SEARCH(0.4f, 0.05f, 10.f) >= wideScale);
        CHECK(LOCAL_SHADOW_SCALE(0.f, 0.4f, 0.25f, 10.f) == 0.f);
        CHECK(LOCAL_SHADOW_SCALE(0.4f, 0.4f, 0.25f, 10.f) * 0.25f == Catch::Approx(1.f));
    }

    TEST_CASE("A slope clears the depth its own shadow texel holds, however the light meets it", "[lighting][shadows][csm]")
    {
        using std::clamp;
        // Lit head-on, a receiver stays put, and rounding of the cosine changes nothing
        CHECK(CSM_RECEIVER_OFFSET_TEXELS(1.f) == 0.f);
        CHECK(CSM_RECEIVER_OFFSET_TEXELS(1.0001f) == 0.f);
        CHECK(CSM_RECEIVER_OFFSET_TEXELS(-0.25f) == CSM_RECEIVER_OFFSET_TEXELS(0.25f));

        for (F32 degrees = 1.f; degrees < 89.f; degrees += 1.f)
        {
            CAPTURE(degrees);
            const F32 incidence = Angle::to_RADIANS(Angle::DEGREES_F(degrees)).value;
            const F32 texels = CSM_RECEIVER_OFFSET_TEXELS(std::cos(incidence));
            // More would shrink the shadows of thin casters without need
            CHECK(texels <= 1.f);
            // Along the light, a step along the normal clears the slope by its length over the cosine
            const F32 clearance = texels / std::cos(incidence);
            const F32 slopeAcrossTexel = std::tan(incidence);
            CHECK(clearance == Catch::Approx(slopeAcrossTexel).epsilon(1e-3));
            // The moments still clear the half texel between a texel's centre and its edge, with room for their blur
            CHECK(clearance * CSM_MOMENTS_OFFSET_SCALE > 0.5f * slopeAcrossTexel);
        }
    }

    TEST_CASE("The shadow lookup moves off its own surface, whichever way the triangle is wound", "[lighting][shadows][csm]")
    {
        using std::abs;
        constexpr bool ONE_SIDED = false, TWO_SIDED = true;
        const auto dot = [](const float2 a, const float2 b) { return Dot(a, b); };
        // In a plane, by angle from straight up. The light falls straight down.
        const auto direction = [](const F32 degrees)
        {
            const F32 angle = Angle::to_RADIANS(Angle::DEGREES_F(degrees)).value;
            return float2(std::sin(angle), std::cos(angle));
        };
        const float2 light = -direction(0.f);
        const auto moved = [&light, &dot](const bool isTwoSided, const float2 face, const float2 shading)
        {
            return CSM_RECEIVER_NORMAL(isTwoSided, face, shading, light);
        };

        for (const F32 winding : { 1.f, -1.f })
        {
            CAPTURE(winding);
            for (F32 slope = 0.f; slope < 90.f; slope += 5.f)
            {
                CAPTURE(slope);
                const float2 outer = direction(slope);
                // A lit surface moves towards the light, also without a shading normal
                CHECK(Dot(moved(ONE_SIDED, outer * winding, outer), outer) > 0.f);
                CHECK(Dot(moved(TWO_SIDED, outer * winding, outer), outer) > 0.f);
                CHECK(Dot(moved(ONE_SIDED, outer * winding, float2(0.f)), outer) > 0.f);
            }

            // The face leans 20 degrees past the light while its smooth shading still faces it
            const float2 leaning = direction(110.f);
            const float2 smooth = direction(70.f);
            // A one-sided surface moves out of itself, a two-sided one towards the light
            CHECK(Dot(moved(ONE_SIDED, leaning * winding, smooth), leaning) > 0.f);
            CHECK(Dot(moved(TWO_SIDED, leaning * winding, smooth), light) < 0.f);

            // Shading that also turned away from the light, or that has little to do with the face, changes nothing
            CHECK(Dot(moved(ONE_SIDED, leaning * winding, direction(100.f)), light) < 0.f);
            CHECK(Dot(moved(ONE_SIDED, leaning * winding, direction(30.f)), light) < 0.f);
        }
    }

    TEST_CASE("Caster depths bound visibility only behind a nearer surface", "[lighting][shadows][csm]")
    {
        using std::clamp;
        constexpr F32 tolerance = CSM_CASTER_DEPTH_TOLERANCE;
        // A caster stored in 16-bit unorm still matches the receiver plane it was rasterised from.
        for (const F32 depth : { 0.f, 0.123456f, 0.5f, 0.987654f, 1.f })
        {
            const F32 stored = std::round(depth * 65535.f) / 65535.f;
            CHECK(CSM_CASTER_OCCLUSION(depth, stored, tolerance) == 0.f);
        }
        CHECK(CSM_CASTER_OCCLUSION(0.5f, 0.5f - 0.5f * tolerance, tolerance) == 0.f);
        CHECK(CSM_CASTER_OCCLUSION(0.5f, 0.5f - 2.f * tolerance, tolerance) == Catch::Approx(1.f).margin(1e-3f));
        CHECK(CSM_CASTER_OCCLUSION(0.5f, 0.5f + 0.25f, tolerance) == 0.f);
        // Cascade 0 spans about 143 m of depth: a wall top 2.8 m in front fully occludes.
        CHECK(CSM_CASTER_OCCLUSION(0.5f, 0.5f - 2.8f / 143.f, tolerance) == 1.f);

        // The lit half of each edge keeps the moments' visibility.
        for (const F32 occluded : { 0.f, 0.25f, 0.5f })
        {
            CHECK(CSM_CASTER_BOUND(occluded) == 1.f);
        }
        CHECK(CSM_CASTER_BOUND(0.75f) == Catch::Approx(0.5f));
        CHECK(CSM_CASTER_BOUND(1.f) == 0.f);

        // The bound holds in full for the narrowest soft shadow and fades out over the next texel of filter width.
        for (const F32 fullTexels : { 1.f, CSM_MIN_FILTER_TEXELS })
        {
            CHECK(CSM_CASTER_BOUND_WEIGHT(0.f, fullTexels) == 1.f);
            CHECK(CSM_CASTER_BOUND_WEIGHT(fullTexels, fullTexels) == 1.f);
            CHECK(CSM_CASTER_BOUND_WEIGHT(fullTexels + 0.5f, fullTexels) == Catch::Approx(0.5f));
            CHECK(CSM_CASTER_BOUND_WEIGHT(fullTexels + 1.f, fullTexels) == 0.f);
            CHECK(CSM_CASTER_BOUND_WEIGHT(16.f, fullTexels) == 0.f);
        }

        // Under a roof, a wide filter goes dark once every place is occluded. A lit quarter keeps its moments.
        CHECK(CSM_CASTER_WIDE_BOUND(1.f) == 0.f);
        CHECK(CSM_CASTER_WIDE_BOUND(0.75f) == 1.f);
        CHECK(CSM_CASTER_WIDE_BOUND(0.875f) == Catch::Approx(0.5f));
    }

    TEST_CASE("A caster occludes a shadow map texel only when it covers more than half of its samples", "[lighting][shadows][csm]")
    {
        using std::clamp;
        using std::max;
        using std::min;
        using std::sqrt;
        constexpr F32 receiver = 0.5f;

        struct Texel
        {
            F32 mean;
            F32 variance;
        };
        // COVERED of SAMPLES show the NEAR surface, the others the FAR one
        const auto resolve = [](const F32 nearDepth, const F32 farDepth, const U32 covered, const U32 samples)
        {
            const F32 share = to_F32(covered) / to_F32(samples);
            const F32 mean = share * nearDepth + (1.f - share) * farDepth;
            return Texel{ mean, share * nearDepth * nearDepth + (1.f - share) * farDepth * farDepth - mean * mean };
        };
        // The texel between a DARKER and a LIGHTER one, across a row of texels that are the same along the edge
        const auto occlusion = [](const Texel darker, const Texel texel, const Texel lighter)
        {
            const F32 slope = max(std::abs(darker.mean - texel.mean), std::abs(lighter.mean - texel.mean));
            const F32 reach = CSM_SURFACE_REACH(lighter.mean, lighter.variance, texel.mean);
            const F32 stored = CSM_STORED_CASTER_DEPTH(texel.mean, texel.variance, slope * slope, reach);
            return CSM_CASTER_OCCLUSION(receiver, std::round(min(stored, 1.f) * 65535.f) / 65535.f, CSM_CASTER_DEPTH_TOLERANCE);
        };

        for (const F32 gap : { 0.01f, 0.1f, 0.4f })
        {
            const Texel dark = resolve(receiver - gap, receiver, 1u, 1u);
            const Texel lit = resolve(receiver - gap, receiver, 0u, 1u);
            CHECK(occlusion(dark, lit, lit) == 0.f);
            CHECK(occlusion(dark, dark, lit) == 1.f);
            CHECK(occlusion(dark, resolve(receiver - gap, receiver, 1u, 2u), lit) == 0.f);
            CHECK(occlusion(dark, resolve(receiver - gap, receiver, 1u, 4u), lit) == 0.f);
            CHECK(occlusion(dark, resolve(receiver - gap, receiver, 2u, 4u), lit) == 0.f);
            CHECK(occlusion(dark, resolve(receiver - gap, receiver, 3u, 4u), lit) == 1.f);
        }

        // A roof stays opaque below leaves that cover the same share of every texel, up to the edge of their cover
        for (const F32 height : { 0.02f, 0.2f })
        {
            for (const U32 covered : { 1u, 2u, 3u, 4u })
            {
                const Texel roof = resolve(receiver - 0.002f - height, receiver - 0.002f, covered, 4u);
                const Texel bare = resolve(receiver - 0.002f - height, receiver - 0.002f, 0u, 4u);
                CHECK(occlusion(roof, roof, roof) == 1.f);
                CHECK(occlusion(roof, roof, bare) == 1.f);
            }
        }
        // So does a surface behind a slanted strip that is one texel wide
        const Texel behind{ receiver - 0.002f, 0.f };
        CHECK(occlusion(behind, Texel{ receiver - 0.003f, 0.25f * 0.008f * 0.008f }, behind) == 1.f);

        // computeMoments adds a quarter of the squared slope to a single surface's variance. Such a surface keeps its own
        // depth, next to a crease as well: its neighbour on the other side still shows the whole slope.
        for (const F32 slope : { 0.f, 1e-4f, 0.01f, 0.2f })
        {
            CHECK(CSM_STORED_CASTER_DEPTH(receiver, 0.25f * slope * slope, slope * slope, 1.f) == receiver);
        }
        // Neither does the rounding of the second moment push it back
        CHECK(CSM_STORED_CASTER_DEPTH(receiver, CSM_BLUR_VARIANCE_EPSILON, 0.f, 1.f) == receiver);

        // On a slope the open texel next to an edge can lie closer to the light than the surface below the edge
        const F32 slope = 0.005f;
        CHECK(CSM_SURFACE_REACH(receiver - slope, 0.25f * slope * slope, receiver - 0.05f) >= receiver - 1e-6f);
    }

    TEST_CASE("Under the open sky, a wide filter goes dark only when its mean depth shows no gap either", "[lighting][shadows][csm]")
    {
        using std::clamp;
        using std::max;
        constexpr F32 rod = 0.2f;
        constexpr F32 banner = 0.02f;

        // GAPS: how far in front of the receiver the filter's surfaces lie, and which share of it each one covers
        const auto meanGap = [](const vector<std::pair<F32, F32>>& gaps)
        {
            F32 mean = 0.f;
            for (const auto& [gap, share] : gaps)
            {
                mean += gap * share;
            }
            return mean;
        };
        // PLACES: the same for the few places that were looked at. A gap of 0 is a lit one.
        const auto litShare = [](const F32 filterGap, const vector<F32>& places)
        {
            F32 occluded = 0.f, gap = 0.f;
            for (const F32 place : places)
            {
                occluded += CSM_CASTER_OCCLUSION(0.5f, 0.5f - place, CSM_CASTER_DEPTH_TOLERANCE);
                gap += place;
            }
            return CSM_CASTER_LIT_SHARE(filterGap, occluded, gap);
        };

        // A rod in front of a banner: the moments alone would let more than a quarter of the light through.
        const vector<std::pair<F32, F32>> blocked{ { rod, 0.2f }, { banner, 0.8f } };
        const F32 blockedGap = meanGap(blocked);
        const F32 variance = 0.2f * rod * rod + 0.8f * banner * banner - blockedGap * blockedGap;
        CHECK(variance / (variance + blockedGap * blockedGap) > 0.25f);
        CHECK(CSM_CASTER_OPEN_BOUND(litShare(blockedGap, { rod, banner, banner, banner, banner })) == 0.f);

        // Leaves that hide every place, with gaps between them: the light of the gaps stays.
        for (const F32 open : { 0.3f, 0.5f, 0.9f })
        {
            const F32 share = litShare(meanGap({ { rod, 1.f - open } }), { rod, rod, rod, rod, rod });
            CHECK(share == Catch::Approx(open));
            CHECK(CSM_CASTER_OPEN_BOUND(share) == Catch::Approx(1.f));
        }

        CHECK(CSM_CASTER_OPEN_BOUND(litShare(meanGap({ { rod, 0.8f } }), { rod, rod, rod, rod, rod })) == Catch::Approx(0.5f));

        // Places that are lit themselves count as much as the ones between them.
        CHECK(litShare(meanGap({ { rod, 0.6f } }), { rod, rod, rod, 0.f, 0.f }) == Catch::Approx(0.4f));

        // Nothing in front of the receiver, or a filter that reaches behind it: fully lit.
        CHECK(CSM_CASTER_OPEN_BOUND(litShare(0.f, { 0.f, 0.f, 0.f, 0.f, 0.f })) == 1.f);
        CHECK(CSM_CASTER_OPEN_BOUND(litShare(-banner, { banner, 0.f, 0.f, 0.f, 0.f })) == 1.f);
    }

    TEST_CASE("The mean depth of a shadow filter is measured from the receiver's own plane", "[lighting][shadows][csm]")
    {
        using std::max;
        constexpr F32 texel = 1.f / 2048.f; // Depth that one texel spans in the world
        constexpr F32 blockerGap = 4.f * texel;
        const auto dot = [](const F32 a, const F32 b) { return a * b; };

        // A blocker parallel to a slope hides all of it. The caster places and the moments are read at different shares of
        // the receiver's offset, on whichever side of the surface it lies.
        for (const F32 degrees : { 0.f, 30.f, 60.f, 75.f })
        {
            for (const F32 side : { 1.f, -1.f })
            {
                CAPTURE(degrees, side);
                const F32 angle = Angle::to_RADIANS(Angle::DEGREES_F(degrees)).value;
                const F32 depthPerTexel = std::tan(angle) * texel;
                const F32 offsetTexels = side * std::sin(angle) * std::sin(angle);
                const F32 receiverDepth = 0.5f - side * std::sin(angle) * std::cos(angle) * texel;
                const auto stored = [&](const F32 x) { return 0.5f + depthPerTexel * x - blockerGap; };

                const F32 placeGap = receiverDepth - stored(offsetTexels);
                const F32 momentsTexels = offsetTexels * CSM_MOMENTS_OFFSET_SCALE;
                const F32 meanGap = CSM_CASTER_MEAN_GAP(receiverDepth, depthPerTexel, momentsTexels - offsetTexels, stored(momentsTexels));
                CHECK(CSM_CASTER_LIT_SHARE(meanGap, 5.f, 5.f * placeGap) == Catch::Approx(0.f).margin(1e-2f));
            }
        }
    }

    TEST_CASE("Cascade blur rejects a resolved background edge beside a flat caster", "[lighting][shadows][csm]")
    {
        using std::clamp;
        using std::max;
        using std::min;
        using std::sqrt;
        constexpr F32 width = CSM_BLUR_DEPTH_WIDTH(2048.f);
        constexpr F32 caster = 0.4f;
        constexpr F32 floorDepth = 0.43f;
        constexpr F32 mean = (caster + floorDepth) * 0.5f;
        constexpr F32 variance = (caster * caster + floorDepth * floorDepth) * 0.5f - mean * mean;
        const auto weight = [=](const F32 tapVariance)
        {
            const F32 delta = CSM_BLUR_DEPTH_DELTA(mean, caster, tapVariance, 0.f);
            const F32 stepSq = CSM_BLUR_STEP_SQ(0.f, tapVariance, 1.f);
            return CSM_BLUR_WEIGHT(delta * delta, stepSq, 1.f, width * width);
        };

        // The same mean can be a nearby surface or a 50/50 mix with a distant floor.
        CHECK(weight(0.f) > 0.f);
        CHECK(weight(variance) == 0.f);
        CHECK(CSM_BLUR_DEPTH_DELTA(mean, caster, variance, variance) == Catch::Approx(mean - caster));
        CHECK(CSM_BLUR_DEPTH_DELTA(mean, caster, 0.f, variance) == Catch::Approx(mean - caster));
        CHECK(CSM_BLUR_DEPTH_DELTA(mean, caster, -1e-8f, 0.f) == Catch::Approx(mean - caster));
        CHECK(CSM_BLUR_DEPTH_DELTA(mean, caster, 1e-7f, -1e-8f) == Catch::Approx(mean - caster));

        // One of four samples covers the caster. Keep the softer, lit side of the edge.
        constexpr F32 nearMean = 0.25f * caster + 0.75f * floorDepth;
        constexpr F32 nearVariance = 0.25f * caster * caster + 0.75f * floorDepth * floorDepth - nearMean * nearMean;
        CHECK(CSM_BLUR_DEPTH_DELTA(nearMean, floorDepth, nearVariance, 0.f) == 0.f);
    }

    TEST_CASE("Soft shadow blocker distance recovers the occluder from a two-depth filter region", "[lighting][shadows][vssm]")
    {
        constexpr F32 minVariance = 1e-7f;
        const auto blockerDistance = [minVariance](const F32 receiverDepth, const F32 blockerDepth, const F32 blockerFraction)
        {
            const F32 mean = blockerFraction * blockerDepth + (1.f - blockerFraction) * receiverDepth;
            const F32 secondMoment = blockerFraction * blockerDepth * blockerDepth + (1.f - blockerFraction) * receiverDepth * receiverDepth;
            const F32 variance = std::max(secondMoment - mean * mean, minVariance);
            return SOFT_SHADOW_BLOCKER_DISTANCE(mean, variance, receiverDepth, minVariance);
        };

        for (const F32 fraction : { 0.1f, 0.5f, 0.9f, 1.f })
        {
            CHECK(blockerDistance(0.6f, 0.2f, fraction) == Catch::Approx(0.4f).epsilon(1e-4f));
            CHECK(blockerDistance(0.6f, 0.55f, fraction) == Catch::Approx(0.05f).epsilon(1e-3f));
        }

        CHECK(SOFT_SHADOW_BLOCKER_DISTANCE(0.5f, minVariance, 0.5f, minVariance) == 0.f);
        CHECK(SOFT_SHADOW_BLOCKER_DISTANCE(0.5f, minVariance, 0.4f, minVariance) == 0.f);
    }

    TEST_CASE("Local blockers constrain a search contaminated by depths behind the receiver", "[lighting][shadows][vssm]")
    {
        using std::clamp;
        using std::max;
        using std::min;
        // A quarter of the footprint is blocked at 0.4, the remainder is the receiver at 0.6.
        const F32 clean = SOFT_SHADOW_BLOCKER_DISTANCE(0.55f, 0.0075f, 0.6f, 1e-7f);
        CHECK(SOFT_SHADOW_LOCAL_LIMIT(clean, 0.2f, 0.05f) == Catch::Approx(clean));
        // Replace an eighth of the footprint with background at 0.8.
        const F32 mixed = SOFT_SHADOW_BLOCKER_DISTANCE(0.575f, 0.014375f, 0.6f, 1e-7f);
        REQUIRE(mixed > clean);
        CHECK(SOFT_SHADOW_LOCAL_LIMIT(mixed, 0.2f, 0.025f) == Catch::Approx(0.2f));
        CHECK(SOFT_SHADOW_LOCAL_LIMIT(0.1f, 0.01f, 0.05f) == 0.1f);
        CHECK(SOFT_SHADOW_LOCAL_WEIGHT(0.f) == 1.f);
        CHECK(SOFT_SHADOW_LOCAL_WEIGHT(0.5f) == 0.f);
        CHECK(SOFT_SHADOW_LOCAL_WEIGHT(1.f) == 0.f);
    }

    TEST_CASE("Soft shadow blocker search ignores depth noise on lit surfaces", "[lighting][shadows][vssm]")
    {
        constexpr F32 minVariance = 1e-7f;
        constexpr F32 storedDepth = 0.5f;
        for (const F32 ulps : { 1.f, 4.f, 64.f })
        {
            const F32 receiverDepth = storedDepth + ulps * (std::nextafter(storedDepth, 1.f) - storedDepth);
            CHECK(SOFT_SHADOW_BLOCKER_DISTANCE(storedDepth, minVariance, receiverDepth, minVariance) == 0.f);
        }
        CHECK(SOFT_SHADOW_BLOCKER_DISTANCE(storedDepth, minVariance, storedDepth + 0.01f, minVariance) > 0.f);
    }

    TEST_CASE("Soft shadow penumbra grows with blocker distance up to one world-space cap", "[lighting][shadows][vssm]")
    {
        constexpr F32 widthPerMetre = 0.01f;
        constexpr F32 maxMetres = 0.5f;

        CHECK(SOFT_SHADOW_PENUMBRA_METRES(widthPerMetre, 0.f, maxMetres) == 0.f);
        CHECK(SOFT_SHADOW_PENUMBRA_METRES(widthPerMetre, 10.f, maxMetres) == Catch::Approx(0.1f));
        CHECK(SOFT_SHADOW_PENUMBRA_METRES(widthPerMetre, 20.f, maxMetres) == Catch::Approx(0.2f));
        CHECK(SOFT_SHADOW_PENUMBRA_METRES(widthPerMetre, 1000.f, maxMetres) == maxMetres);
        CHECK(SOFT_SHADOW_PENUMBRA_METRES(0.f, 1000.f, maxMetres) == 0.f);

        // Two cascades with different texel densities share the cap in metres, so a penumbra keeps its world size.
        constexpr F32 coarsestTexelsPerMetre = 29.f;
        const float4 softness = DirectionalLightComponent::ShadowSoftness(Angle::DEGREES_F{ 10.f }, coarsestTexelsPerMetre);
        // A distant blocker saturates at the cap, which spans the maximum filter width in this cascade's texels.
        CHECK(SOFT_SHADOW_PENUMBRA_METRES(softness.x, 1000.f, softness.z) * coarsestTexelsPerMetre == Catch::Approx(Config::Lighting::SOFT_SHADOW_MAX_FILTER_TEXELS));
        const F32 penumbra = SOFT_SHADOW_PENUMBRA_METRES(softness.x, 10.f, softness.z);
        CHECK(penumbra == Catch::Approx(1.75f).epsilon(1e-2f));
        // Cascade 0 at 51 texels per metre spans more than the maximum texels for the same world-space cap.
        CHECK(softness.z * 51.f > Config::Lighting::SOFT_SHADOW_MAX_FILTER_TEXELS);
    }

    TEST_CASE("Directional light source angle maps to penumbra width per metre", "[lighting][shadows][vssm]")
    {
        constexpr F32 texelsPerMetre = 40.f;
        const float4 hard = DirectionalLightComponent::ShadowSoftness(Angle::DEGREES_F{ 0.f }, texelsPerMetre);
        CHECK(hard.x == 0.f);
        CHECK(hard.y == Config::Lighting::SOFT_SHADOW_SEARCH_DISTANCE_M);
        CHECK(hard.z == 0.f);

        const float4 sun = DirectionalLightComponent::ShadowSoftness(Angle::to_DEGREES(Angle::RADIANS_F{ SUN_ANGULAR_DIAMETER_RAD }), texelsPerMetre);
        CHECK(DirectionalLightComponent::ShadowSoftness(Angle::DEGREES_F{ 2.f }, 0.f).x == 0.f);
        CHECK(sun.x == Catch::Approx(0.0087f).epsilon(1e-2f));

        const float4 widest = DirectionalLightComponent::ShadowSoftness(Angle::DEGREES_F{ Config::Lighting::MAX_SHADOW_SOURCE_ANGLE_DEGREES }, texelsPerMetre);
        CHECK(DirectionalLightComponent::ShadowSoftness(Angle::DEGREES_F{ 1000.f }, texelsPerMetre).x == widest.x);
        CHECK(DirectionalLightComponent::ShadowSoftness(Angle::DEGREES_F{ -5.f }, texelsPerMetre).x == 0.f);
        CHECK(widest.x > sun.x);
    }

    TEST_CASE("Cascade texel density reads the shader's x row of the light matrix", "[lighting][shadows][vssm]")
    {
        mat4<F32> lightVP;
        lightVP.identity();
        lightVP.mat[0] = 0.006f;
        lightVP.mat[4] = 0.008f;
        lightVP.mat[8] = 0.f;
        lightVP.mat[1] = 5.f;
        CHECK(DirectionalLightComponent::CascadeTexelsPerMetre(lightVP, 2048u) == Catch::Approx(0.01f * 2048.f));
    }

    TEST_CASE("Cascade blend ranges match their overlapping shadow frusta", "[lighting][shadows][csm]")
    {
        constexpr F32 cameraNear = 0.1f;
        constexpr F32 cameraFar = 1000.f;
        constexpr F32 clipRange = cameraFar - cameraNear;
        constexpr std::array<F32, 4u> splitEnds{ { 20.f, 70.f, 200.f, 600.f } };
        const auto blendWeight = [](const F32 depth, const F32 start, const F32 end)
        {
            using std::clamp;
            const F32 t = CSM_BLEND_LINEAR_WEIGHT(depth, start, end);
            return CSM_BLEND_SMOOTH_WEIGHT(t);
        };

        for (size_t layer = 1u; layer < splitEnds.size(); ++layer)
        {
            const F32 previousStart = layer > 1u ? splitEnds[layer - 2u] : 0.f;
            const F32 previousEnd = splitEnds[layer - 1u];
            const F32 blendStart = CSM_BLEND_START(previousStart, previousEnd);
            const F32 nearFraction = CSMOverlapNearFraction(cameraNear, clipRange, previousStart, previousEnd);
            const F32 actualNear = cameraNear + nearFraction * clipRange;
            CHECK(actualNear == Catch::Approx(blendStart).margin(0.0001f));

            CHECK(blendWeight(blendStart - 1.f, blendStart, previousEnd) == 0.f);
            CHECK(blendWeight(blendStart, blendStart, previousEnd) == 0.f);
            CHECK(blendWeight((blendStart + previousEnd) * 0.5f, blendStart, previousEnd) == Catch::Approx(0.5f));
            CHECK(blendWeight(previousEnd, blendStart, previousEnd) == 1.f);
            CHECK(blendWeight(previousEnd + 1.f, blendStart, previousEnd) == 1.f);
        }

        CHECK(CSMOverlapNearFraction(cameraNear, clipRange, 0.f, 0.05f) == 0.f);
        CHECK(blendWeight(1.f, 1.f, 1.f) == 0.f);
    }

    TEST_CASE("Directional cascade variance and bias retain their world-space scale", "[lighting][shadows][csm]")
    {
        constexpr F32 referenceGradient = 0.01f;
        constexpr F32 referenceVariance = 0.00001f;
        constexpr F32 referenceBias = 0.00001f;
        constexpr F32 worldSeparation = 0.5f;
        const F32 referenceDelta = worldSeparation * referenceGradient - referenceBias;
        const F32 expectedBound = referenceVariance / (referenceVariance + referenceDelta * referenceDelta);

        for (const F32 gradient : { 0.02f, 0.01f, 0.002f, 0.00025f })
        {
            const F32 scaleSq = CSM_DEPTH_SCALE_SQUARED(gradient * gradient, referenceGradient * referenceGradient);
            const F32 variance = CSM_MIN_VARIANCE_FOR_SCALE(referenceVariance, scaleSq);
            const F32 bias = CSM_DEPTH_BIAS_FOR_SCALE(referenceBias, std::sqrt(scaleSq));
            const F32 delta = worldSeparation * gradient - bias;
            const F32 bound = variance / (variance + delta * delta);
            CHECK(variance / (gradient * gradient) == Catch::Approx(referenceVariance / (referenceGradient * referenceGradient)));
            CHECK(bias / gradient == Catch::Approx(referenceBias / referenceGradient));
            CHECK(bound == Catch::Approx(expectedBound));
        }

        const F32 distantDelta = worldSeparation * 0.00025f;
        const F32 unscaledBound = referenceVariance / (referenceVariance + distantDelta * distantDelta);
        CHECK(unscaledBound > expectedBound + 0.5f);

        const mat4<F32> lightView = Camera::LookAt(float3{ 4.f, 8.f, 3.f }, float3{ 0.f }, float3{ 0.f, 1.f, 0.f });
        const auto depthGradientSquared = [&](const F32 farPlane)
        {
            const mat4<F32> projection = Camera::Ortho(-10.f, 10.f, -10.f, 10.f, 0.1f, farPlane);
            const mat4<F32> matrix = ShadowMap::BiasedViewProjection(mat4<F32>::Multiply(projection, lightView));
            const float3 gradient{ matrix.m[0][2], matrix.m[1][2], matrix.m[2][2] };
            return gradient.lengthSquared();
        };
        const F32 referenceMatrixGradientSq = depthGradientSquared(100.f);
        for (const F32 farPlane : { 50.f, 100.f, 500.f, 1000.f })
        {
            const F32 scaleSq = CSM_DEPTH_SCALE_SQUARED(depthGradientSquared(farPlane), referenceMatrixGradientSq);
            const F32 rangeRatio = 99.9f / (farPlane - 0.1f);
            CHECK(scaleSq == Catch::Approx(rangeRatio * rangeRatio).epsilon(0.0001f));
        }
    }

    TEST_CASE("World AO depth bias depends on how far the surface faces up", "[lighting][shadows][worldAO]")
    {
        const auto bias = [](const F32 upFacing)
        {
            using std::clamp;
            return WORLD_AO_DEPTH_BIAS_FOR_FACING(upFacing);
        };
        CHECK(bias(1.f) == Catch::Approx(WORLD_AO_DEPTH_BIAS));
        CHECK(bias(WORLD_AO_UP_FACING_FULL_BIAS) == Catch::Approx(WORLD_AO_DEPTH_BIAS));
        CHECK(bias(0.f) == Catch::Approx(WORLD_AO_UNDERSIDE_DEPTH_BIAS));
        CHECK(bias(-1.f) == Catch::Approx(WORLD_AO_UNDERSIDE_DEPTH_BIAS));
        CHECK(bias(0.f) < 0.f);

        F32 previous = bias(-1.f);
        for (F32 upFacing = -1.f; upFacing <= 1.f; upFacing += 0.05f)
        {
            CHECK(bias(upFacing) >= previous);
            previous = bias(upFacing);
        }
    }

    TEST_CASE("World AO probes walls clear of their own face at every level", "[lighting][shadows][worldAO]")
    {
        for (U8 level = 0u; level < Config::Lighting::WORLD_AO_LEVEL_COUNT; ++level)
        {
            CAPTURE(level);
            // The four texels around the probe lie within one texel of it. None may reach back to the wall.
            CHECK(WORLD_AO_PROBE_DISTANCE > WorldAOTexelSize(level));
        }
    }

    TEST_CASE("World AO levels hand over gradually near the border of the finer window", "[lighting][shadows][worldAO]")
    {
        const auto weight = [](const F32 edge)
        {
            using std::clamp;
            return WORLD_AO_LEVEL_WEIGHT(edge);
        };
        CHECK(weight(0.f) == 1.f);
        CHECK(weight(1.f - WORLD_AO_LEVEL_FADE) == Catch::Approx(1.f));
        CHECK(weight(1.f - WORLD_AO_LEVEL_FADE * 0.5f) == Catch::Approx(0.5f));
        CHECK(weight(1.f) == 0.f);
        CHECK(weight(1.5f) == 0.f);

        F32 previous = weight(0.f);
        for (F32 edge = 0.f; edge <= 1.f; edge += 0.01f)
        {
            CHECK(weight(edge) <= previous);
            previous = weight(edge);
        }

        // The camera can sit a recentre distance off the centre of the finest window. The hand-over must begin beyond that,
        // or a still camera would see the blend at its feet.
        const F32 cameraEdge = WorldAORecenterDistance(0u) / WorldAOLevelExtent(0u);
        CHECK(weight(cameraEdge) == 1.f);

        // Outside the coarsest window, finer levels must contribute zero even when their own window covers the point.
        const auto finerWeight = [](const F32 edge, const F32 coarseCoverage)
        {
            using std::clamp;
            return WORLD_AO_FINER_WEIGHT(edge, coarseCoverage);
        };
        CHECK(finerWeight(0.f, 1.f) == 1.f);
        CHECK(finerWeight(1.f - WORLD_AO_LEVEL_FADE * 0.5f, 1.f) == Catch::Approx(0.5f));
        CHECK(finerWeight(0.f, 0.f) == 0.f);
        CHECK(finerWeight(cameraEdge, 0.f) == 0.f);
    }

    TEST_CASE("World AO invalidates cleared levels when switching scenes and returning", "[lighting][shadows][worldAO]")
    {
        struct LevelStub
        {
            WorldAOCacheState _cache{};
            bool _pendingCasters = false;
        };

        std::array<LevelStub, Config::Lighting::WORLD_AO_LEVEL_COUNT> levels{};
        WorldAOLevelData levelData{};
        U8 lastRendered = Config::Lighting::WORLD_AO_LEVEL_COUNT - 2u;

        const auto render = [&](const WorldAOCacheKey& key)
        {
            const U8 level = WorldAOPrepareRefresh(levels, levelData, key, lastRendered);
            if (level < Config::Lighting::WORLD_AO_LEVEL_COUNT)
            {
                levels[level]._cache._key = key;
                levels[level]._cache._key._center = WorldAOSnapCenter(key._center, level);
                levels[level]._cache._valid = true;
                levelData._details[level].x = WorldAOTexelSize(level);
                lastRendered = level;
            }
            return level;
        };

        const WorldAOCacheKey sceneA{ ._sceneGUID = 1, ._revision = 1u, ._center = { 0.f, 0.f }, ._height = { 0.f, 10.f }, ._renderMask = 1u };
        const WorldAOCacheKey sceneB{ ._sceneGUID = 2, ._revision = 1u, ._center = { 0.f, 0.f }, ._height = { 0.f, 10.f }, ._renderMask = 1u };

        // Render both levels for scene A.
        CHECK(render(sceneA) == 1u);
        CHECK(render(sceneA) == 0u);
        CHECK(render(sceneA) == Config::Lighting::WORLD_AO_LEVEL_COUNT);
        CHECK(levelData._details[0].x > 0.f);
        CHECK(levelData._details[1].x > 0.f);

        // One frame in scene B clears both levels, renders only the coarse level, and invalidates the fine level's cache.
        CHECK(render(sceneB) == 1u);
        CHECK(levelData._details[0].x == 0.f);
        CHECK_FALSE(levels[0]._cache._valid);

        // Returning to scene A with the same key must still refresh the cleared fine level.
        CHECK(render(sceneA) == 0u);
        CHECK(levelData._details[0].x > 0.f);
        CHECK(render(sceneA) == 1u);
        CHECK(levelData._details[1].x > 0.f);
    }

    TEST_CASE("Half-float radial moments distinguish a thin contact from the receiver itself", "[lighting][shadows][local]")
    {
        using std::max;
        using std::min;
        constexpr F32 scale = LOCAL_SHADOW_MOMENT_SCALE(1.f);
        for (const F32 depth : { 0.263f, 0.31f, 0.401f, 0.51f, 0.651f, 0.875f })
        {
            CAPTURE(depth);
            const float2 moments = Util::UNPACK_HALF2x16(Util::PACK_HALF2x16(depth, depth * depth));
            const F32 floorVariance = LOCAL_SHADOW_MIN_VARIANCE(depth, 1e-7f);
            const F32 variance = LOCAL_SHADOW_VARIANCE(moments.x, moments.y, scale, floorVariance);
            CHECK(LOCAL_SHADOW_DELTA(moments.x, depth, LOCAL_SHADOW_DEPTH_STEP) == 0.f);
            CHECK(LOCAL_SHADOW_GAP(moments.x, variance, depth, floorVariance) == 0.f);

            // A blocker 4 cm ahead of a receiver with a 10 m far plane must be
            // below the 20% light-bleed threshold even after rounding both moments.
            const F32 receiver = depth + 0.004f;
            const F32 delta = LOCAL_SHADOW_DELTA(moments.x, receiver, LOCAL_SHADOW_DEPTH_STEP);
            const F32 contactFloor = LOCAL_SHADOW_MIN_VARIANCE(receiver, 1e-7f);
            const F32 contactVariance = LOCAL_SHADOW_VARIANCE(moments.x, moments.y, scale, contactFloor);
            CHECK(contactVariance / (contactVariance + delta * delta) < 0.2f);
            CHECK(LOCAL_SHADOW_GAP(moments.x, contactVariance, receiver, contactFloor) > 0.f);
        }

        // A filtered edge covering equal parts of two distinct surfaces must retain its spread.
        constexpr F32 floorVariance = LOCAL_SHADOW_MIN_VARIANCE(0.75f, 1e-7f);
        constexpr F32 second = (0.25f * 0.25f + 0.75f * 0.75f) * 0.5f;
        CHECK(LOCAL_SHADOW_VARIANCE(0.5f, second, scale, floorVariance) == Catch::Approx(0.0625f).epsilon(0.01f));
        CHECK(LOCAL_SHADOW_MIN_VARIANCE(0.75f, 1e-3f) == 1e-3f);
        CHECK(LOCAL_SHADOW_MIN_VARIANCE(0.f, 0.f) > 0.f);

        // A blurred spot can contain genuine variance within the rounding envelope.
        constexpr F32 filteredFloor = LOCAL_SHADOW_GRAZING_VARIANCE(1e-7f);
        constexpr F32 mixed = (0.5f * 0.5f + 0.53f * 0.53f) * 0.5f;
        CHECK(LOCAL_SHADOW_VARIANCE(0.515f, mixed, LOCAL_SHADOW_MOMENT_SCALE(0.f), filteredFloor) == Catch::Approx(0.000225f).margin(1e-7f));
        CHECK(LOCAL_SHADOW_GRAZING_VARIANCE(1e-3f) == 1e-3f);
        CHECK(filteredFloor > floorVariance);
    }

    TEST_CASE("Spot shadow projection rejects fragments outside the biased clip volume", "[lighting][shadows]")
    {
        const auto inside = [](const F32 x, const F32 y, const F32 z, const F32 w)
        {
            return SPOT_SHADOW_INSIDE_FRUSTUM(x, y, z, w);
        };
        constexpr F32 epsilon = 0.001f;
        constexpr F32 nan = std::numeric_limits<F32>::quiet_NaN();

        CHECK(inside(0.f, 0.f, 0.f, 1.f));
        CHECK(inside(1.f, 1.f, 1.f, 1.f));
        CHECK(inside(1.f, 0.5f, 1.5f, 2.f));
        CHECK_FALSE(inside(-epsilon, 0.5f, 0.5f, 1.f));
        CHECK_FALSE(inside(1.f + epsilon, 0.5f, 0.5f, 1.f));
        CHECK_FALSE(inside(0.5f, -epsilon, 0.5f, 1.f));
        CHECK_FALSE(inside(0.5f, 1.f + epsilon, 0.5f, 1.f));
        CHECK_FALSE(inside(0.5f, 0.5f, -epsilon, 1.f));
        CHECK_FALSE(inside(0.5f, 0.5f, 1.f + epsilon, 1.f));
        CHECK_FALSE(inside(0.f, 0.f, 0.f, 0.f));
        CHECK_FALSE(inside(0.f, 0.f, 0.f, -1.f));
        CHECK_FALSE(inside(nan, 0.5f, 0.5f, 1.f));
        CHECK_FALSE(inside(0.5f, 0.5f, 0.5f, nan));
    }

    TEST_CASE( "Moved shadow casters added by many threads all arrive once", "[lighting][shadows][threading]" )
    {
        constexpr U32 THREAD_COUNT       = 8u;
        constexpr U32 CASTERS_PER_THREAD = 500u;
        constexpr U32 CASTER_COUNT       = THREAD_COUNT * CASTERS_PER_THREAD;

        MovedShadowCasters moved{};

        // The second fill reuses the storage of the first one
        for ( U32 fill = 0u; fill < 2u; ++fill )
        {
            moved.beginFill( CASTER_COUNT );
            CHECK( moved.casters().empty() );
            {
                std::array<std::thread, THREAD_COUNT> threads;
                for ( U32 thread = 0u; thread < THREAD_COUNT; ++thread )
                {
                    threads[thread] = std::thread( [&moved, thread]()
                    {
                        for ( U32 i = 0u; i < CASTERS_PER_THREAD; ++i )
                        {
                            const U32 id = thread * CASTERS_PER_THREAD + i;
                            moved.add(
                            {
                                ._volume           = BoundingSphere{ float3{ to_F32( id ), 0.f, 0.f }, 1.f },
                                ._isStatic         = id % 2u == 0u,
                                ._poseInterpolates = id % 3u == 0u
                            } );
                        }
                    } );
                }
                for ( std::thread& thread : threads )
                {
                    thread.join();
                }
            }

            REQUIRE( moved.casters().size() == CASTER_COUNT );

            vector<U32> arrivals( CASTER_COUNT, 0u );
            for ( const MovedShadowCaster& caster : moved.casters() )
            {
                const U32 id = to_U32( caster._volume._sphere.center.x );
                REQUIRE( id < CASTER_COUNT );
                ++arrivals[id];
                CHECK( caster._isStatic == ( id % 2u == 0u ) );
                CHECK( caster._poseInterpolates == ( id % 3u == 0u ) );
            }
            CHECK( std::ranges::all_of( arrivals, []( const U32 count ) { return count == 1u; } ) );
        }

        // Fewer casters than before must not bring back old ones
        moved.beginFill( 1u );
        CHECK( moved.casters().empty() );
    }

    TEST_CASE( "Moved shadow casters refresh both the old and the new place", "[lighting][shadows]" )
    {
        struct Volume
        {
            BoundingSphere _volume;
            bool _isStatic = false;
            CasterSizeCull _sizeCull = CasterSizeCull::ALL_BANDS;
        };

        const BoundingSphere before{ float3{ 1.f, 0.f, 0.f }, 1.f };
        const BoundingSphere after{ float3{ 2.f, 0.f, 0.f }, 1.f };
        const BoundingSphere posed{ float3{ 3.f, 0.f, 0.f }, 1.f };

        const std::array<MovedShadowCaster, 2u> casters
        {
            MovedShadowCaster{ ._volume = after, ._previousVolume = before, ._isStatic = true },
            MovedShadowCaster{ ._volume = posed, ._sizeCull = CasterSizeCull::UNMARKED_BANDS, ._poseInterpolates = true }
        };

        vector<Volume> pending{};
        InterpolatingShadowCasters<vector<Volume>> interpolating{};
        AppendMovedShadowCasters( pending, interpolating, casters );

        REQUIRE( pending.size() == 3u );
        CHECK( pending[0]._volume._sphere.center.x == 1.f );
        CHECK( pending[0]._isStatic );
        CHECK( pending[1]._volume._sphere.center.x == 2.f );
        CHECK( pending[1]._isStatic );
        CHECK( pending[2]._volume._sphere.center.x == 3.f );
        CHECK_FALSE( pending[2]._isStatic );
        CHECK( pending[1]._sizeCull == CasterSizeCull::ALL_BANDS );
        CHECK( pending[2]._sizeCull == CasterSizeCull::UNMARKED_BANDS );

        // Only the caster whose pose interpolates is queued again for the next frame
        interpolating.requeue( pending );
        REQUIRE( pending.size() == 4u );
        CHECK( pending[3]._volume._sphere.center.x == 3.f );
        CHECK( pending[3]._sizeCull == CasterSizeCull::UNMARKED_BANDS );
    }

    TEST_CASE("Cluster light budgets always resolve to a valid limit", "[lighting][clusters]")
    {
        using namespace ClusteredLighting;
        using namespace Config::Lighting::ClusteredForward;
        constexpr I32 maxLimit = to_I32( MAX_LIGHTS_PER_CLUSTER );

        STATIC_CHECK( ResolveLightsPerCluster( -1 ) == maxLimit );
        STATIC_CHECK( ResolveLightsPerCluster( 0 ) == 1 );
        STATIC_CHECK( ResolveLightsPerCluster( 1 ) == 1 );
        STATIC_CHECK( ResolveLightsPerCluster( maxLimit ) == maxLimit );
        CHECK( ResolveLightsPerCluster( std::numeric_limits<I32>::min() ) == maxLimit );
        CHECK( ResolveLightsPerCluster( -2 ) == maxLimit );
        if constexpr ( maxLimit > 1 )
        {
            CHECK( ResolveLightsPerCluster( maxLimit / 2 ) == maxLimit / 2 );
        }
        for ( I32 limit = 1; limit <= maxLimit; ++limit )
        {
            CHECK( ResolveLightsPerCluster( limit ) == limit );
        }
        CHECK( ResolveLightsPerCluster( maxLimit + 1 ) == maxLimit );
        CHECK( ResolveLightsPerCluster( std::numeric_limits<I32>::max() ) == maxLimit );
    }

    TEST_CASE("Clustered lighting only accepts positive, ordered, finite depth planes", "[lighting][clusters]")
    {
        using namespace ClusteredLighting;
        using namespace Config::Lighting::ClusteredForward;
        constexpr F32 inf = std::numeric_limits<F32>::infinity();
        constexpr F32 nan = std::numeric_limits<F32>::quiet_NaN();

        STATIC_CHECK( IsValidClusterDepthRange( 0.1f, 1000.f ) );
        STATIC_CHECK( IsValidClusterDepthRange( std::numeric_limits<F32>::min(), F32_MAX ) );

        STATIC_CHECK_FALSE( IsValidClusterDepthRange( 0.f, 1000.f ) );
        STATIC_CHECK_FALSE( IsValidClusterDepthRange( -0.f, 1000.f ) );
        STATIC_CHECK_FALSE( IsValidClusterDepthRange( -100.f, 100.f ) );
        STATIC_CHECK_FALSE( IsValidClusterDepthRange( -10.f, -1.f ) );
        STATIC_CHECK_FALSE( IsValidClusterDepthRange( 10.f, 10.f ) );
        STATIC_CHECK_FALSE( IsValidClusterDepthRange( 10.f, 1.f ) );
        CHECK_FALSE( IsValidClusterDepthRange( 0.1f, inf ) );
        CHECK_FALSE( IsValidClusterDepthRange( nan, 1000.f ) );
        CHECK_FALSE( IsValidClusterDepthRange( 0.1f, nan ) );
        CHECK_FALSE( IsValidClusterDepthRange( -inf, 1000.f ) );

        // Every accepted range produces finite, monotonically increasing exponential slice boundaries.
        for ( const auto& [zNear, zFar] : std::array<std::pair<F32, F32>, 4>{ { { 0.01f, 10.f }, { 0.1f, 1000.f }, { 1.f, 1.0001f }, { 0.5f, 50000.f } } } )
        {
            REQUIRE( IsValidClusterDepthRange( zNear, zFar ) );
            F32 previous = zNear;
            for ( U8 slice = 1u; slice <= CLUSTERS_Z; ++slice )
            {
                const F32 boundary = zNear * std::pow( zFar / zNear, to_F32( slice ) / CLUSTERS_Z );
                CHECK( std::isfinite( boundary ) );
                CHECK( boundary >= previous );
                previous = boundary;
            }
            CHECK( previous == Catch::Approx( zFar ).epsilon( 1e-4 ) );
        }
    }

    TEST_CASE( "Only the first uploaded directional light contributes scene ambient", "[lighting][lights][render_smoke]" )
    {
        struct TestLight
        {
            LightType _type;
            FColour3 _colour;
            I64 _guid = 0;

            [[nodiscard]] I64 getGUID() const noexcept
            {
                return _guid;
            }

            [[nodiscard]] LightType getLightType() const noexcept
            {
                return _type;
            }

            [[nodiscard]] FColour3 getDiffuseColour() const noexcept
            {
                return _colour;
            }
        };

        const TestLight orange{ LightType::POINT, { 1.f, 0.5f, 0.f } };
        const TestLight cyan{ LightType::POINT, { 0.f, 1.f, 1.f } };
        const TestLight spot{ LightType::SPOT, { 0.5f, 0.f, 1.f } };
        const TestLight sun{ LightType::DIRECTIONAL, { 1.f, 0.5f, 0.25f }, 1 };
        const TestLight moon{ LightType::DIRECTIONAL, { 0.f, 0.f, 1.f }, 2 };

        LightingFrame frame{};
        CHECK( SceneAmbientColour( std::array<const TestLight*, 0>{}, frame ) == FColour3{ 0.f } );
        CHECK( SceneAmbientColour( std::array{ &orange, &cyan, &spot }, frame ) == FColour3{ 0.f } );
        CHECK( SceneAmbientColour( std::array{ &cyan, &orange, &spot }, frame ) == FColour3{ 0.f } );
        CHECK( SceneAmbientColour( std::array{ &spot }, frame ) == FColour3{ 0.f } );
        CHECK( SceneAmbientColour( std::array{ &sun, &moon, &orange }, frame ) == FColour3{ 0.05f, 0.025f, 0.0125f } );

        frame._modulatedLightGUID = sun.getGUID();
        frame._ambientScale = 0.5f;
        CHECK( SceneAmbientColour( std::array{ &sun, &moon }, frame ) == FColour3{ 0.025f, 0.0125f, 0.00625f } );
        CHECK( SceneAmbientColour( std::array{ &moon, &sun }, frame ) == FColour3{ 0.f, 0.f, 0.05f } );
    }

    TEST_CASE("Screen-space shadows belong to the first directional light that casts visible shadows", "[lighting][lights][screen_space_shadows]")
    {
        struct TestLight
        {
            bool _enabled = true;
            bool _castsShadows = true;
            bool _visible = true;
            F32 _intensity = 1.f;

            [[nodiscard]] bool enabled() const noexcept { return _enabled; }
            [[nodiscard]] bool castsShadows() const noexcept { return _castsShadows; }
            [[nodiscard]] F32 range() const noexcept { return 1.f; }
        };
        struct Contribution
        {
            F32 _intensity = 0.f;
            bool _visible = false;
        };
        const auto find = []( const vector<const TestLight*>& lights, const bool typeEnabled = true )
        {
            return FindScreenSpaceShadowLight( lights, typeEnabled, []( const TestLight& light )
            {
                return Contribution{ light._intensity, light._visible };
            } );
        };

        const TestLight sun{};
        const TestLight moon{};
        CHECK( find( { &sun, &moon } ) == &sun );
        CHECK( find( { &sun, &moon }, false ) == nullptr );
        CHECK( find( {} ) == nullptr );

        const TestLight disabled{ ._enabled = false };
        const TestLight unshadowed{ ._castsShadows = false };
        const TestLight hidden{ ._visible = false };
        const TestLight dark{ ._intensity = 0.f };
        for ( const TestLight* skipped : { &disabled, &unshadowed, &hidden, &dark } )
        {
            CAPTURE( skipped->_enabled, skipped->_castsShadows, skipped->_visible, skipped->_intensity );
            CHECK( find( { skipped, &sun } ) == &sun );
            CHECK( find( { skipped } ) == nullptr );
        }
    }

    TEST_CASE("Light uploads never reserve past the configured capacity", "[lighting][lights]")
    {
        std::uint32_t count = 4095u;
        CHECK(TryReserveLightUploadSlot(count, std::uint16_t{ 4096u }));
        CHECK(count == 4096u);
        CHECK_FALSE(TryReserveLightUploadSlot(count, std::uint16_t{ 4096u }));
        CHECK(count == 4096u);

        count = 0u;
        CHECK_FALSE(TryReserveLightUploadSlot(count, std::uint16_t{ 0u }));
        CHECK(count == 0u);
        CHECK_FALSE(ShouldUploadLightData(count));
        CHECK(ShouldUploadLightData(std::uint32_t{ 1u }));
    }

    TEST_CASE("Shadow movement batches retain late changes and cover skipped passes", "[lighting][shadows]")
    {
        ShadowMovementBatch batch;
        std::vector<int> pending{ 1, 2 };
        const auto finishFrame = [&]()
        {
            const size_t consumed = batch.finish(pending.size());
            pending.erase(pending.begin(), pending.begin() + consumed);
        };

        const auto first = batch.begin(pending.size());
        CHECK(first._count == 2u);
        CHECK_FALSE(first._invalidateAll);
        pending.push_back(3);

        const auto secondPass = batch.begin(pending.size());
        CHECK(secondPass._count == first._count);
        CHECK_FALSE(secondPass._invalidateAll);
        finishFrame();
        REQUIRE(pending == std::vector<int>{ 3 });

        const auto nextFrame = batch.begin(pending.size());
        CHECK(nextFrame._count == 1u);
        CHECK_FALSE(nextFrame._invalidateAll);
        finishFrame();
        CHECK(pending.empty());

        pending.push_back(4);
        finishFrame();
        CHECK(pending.empty());
        finishFrame();
        pending.push_back(5);
        const auto afterSkippedPass = batch.begin(pending.size());
        CHECK(afterSkippedPass._count == 1u);
        CHECK(afterSkippedPass._invalidateAll);
        pending.push_back(6);
        finishFrame();
        REQUIRE(pending == std::vector<int>{ 6 });

        const auto retained = batch.begin(pending.size());
        CHECK(retained._count == 1u);
        CHECK_FALSE(retained._invalidateAll);
        finishFrame();
        CHECK(pending.empty());
    }

    TEST_CASE("Casters moved on the latest tick are redrawn every frame until one frame after the next tick", "[lighting][shadows]")
    {
        ShadowMovementBatch batch;
        InterpolatingShadowCasters<std::vector<int>> interpolating;
        std::vector<int> pending;
        const auto report = [&](const int volume, const bool poseInterpolates)
        {
            pending.push_back(volume);
            if (poseInterpolates)
            {
                interpolating.casterMoved(volume);
            }
        };
        const auto renderFrame = [&]()
        {
            const auto snapshot = batch.begin(pending.size());
            const std::vector<int> drawn(pending.begin(), pending.begin() + snapshot._count);
            FinishShadowMovementFrame(batch, pending, interpolating);
            return drawn;
        };

        interpolating.simulationTick();
        report(7, true);
        CHECK(renderFrame() == std::vector<int>{ 7 });
        CHECK(renderFrame() == std::vector<int>{ 7 });
        CHECK(renderFrame() == std::vector<int>{ 7 });

        interpolating.simulationTick();
        CHECK(interpolating.size() == 0u);
        CHECK(renderFrame() == std::vector<int>{ 7 });
        CHECK(renderFrame().empty());

        interpolating.simulationTick();
        report(8, true);
        interpolating.simulationTick();
        report(9, true);
        CHECK(renderFrame() == std::vector<int>{ 8, 9 });
        CHECK(renderFrame() == std::vector<int>{ 9 });

        interpolating.simulationTick();
        CHECK(renderFrame() == std::vector<int>{ 9 });
        report(10, false);
        CHECK(renderFrame() == std::vector<int>{ 10 });
        CHECK(renderFrame().empty());

        interpolating.simulationTick();
        report(11, true);
        FinishShadowMovementFrame(batch, pending, interpolating);
        CHECK(pending == std::vector<int>{ 11 });
        const auto afterSkippedPass = batch.begin(pending.size());
        CHECK(afterSkippedPass._invalidateAll);
        FinishShadowMovementFrame(batch, pending, interpolating);
        CHECK(pending == std::vector<int>{ 11 });
    }

    TEST_CASE("Directional shadow invalidation is not limited by a local-light sphere", "[lighting][shadows]")
    {
        const BoundingSphere light{ float3{ 0.f, 0.f, 0.f }, 10.f };
        const BoundingSphere nearby{ float3{ 5.f, 0.f, 0.f }, 1.f };
        const BoundingSphere distant{ float3{ 100.f, 0.f, 0.f }, 1.f };

        CHECK(ShadowVolumeAffectsLight(true, nearby, light));
        CHECK(ShadowVolumeAffectsLight(true, distant, light));
        CHECK(ShadowVolumeAffectsLight(false, nearby, light));
        CHECK_FALSE(ShadowVolumeAffectsLight(false, distant, light));
    }

    TEST_CASE("Shadow movement records old and new volumes together", "[lighting][shadows]")
    {
        struct MovingVolume
        {
            BoundingSphere _volume;
            bool _staticSource;
            CasterSizeCull _sizeCull;
        };
        const BoundingSphere oldVolume{ float3{ 0.f, 0.f, 0.f }, 1.f };
        const BoundingSphere newVolume{ float3{ 100.f, 0.f, 0.f }, 1.f };
        const BoundingSphere oldLight{ float3{ 0.f, 0.f, 0.f }, 5.f };
        const BoundingSphere newLight{ float3{ 100.f, 0.f, 0.f }, 5.f };
        std::vector<MovingVolume> pending;
        ShadowMovementBatch batch;

        const auto active = batch.begin(pending.size());
        AppendShadowVolumeChange(pending, oldVolume, true, newVolume, false, CasterSizeCull::NONE);
        CHECK(active._count == 0u);
        CHECK(batch.finish(pending.size()) == 0u);
        REQUIRE(pending.size() == 2u);
        CHECK(pending[0]._staticSource);
        CHECK_FALSE(pending[1]._staticSource);
        CHECK(pending[0]._sizeCull == CasterSizeCull::NONE);
        CHECK(pending[1]._sizeCull == CasterSizeCull::NONE);
        CHECK(ShadowVolumeAffectsLight(false, pending[0]._volume, oldLight));
        CHECK_FALSE(ShadowVolumeAffectsLight(false, pending[1]._volume, oldLight));
        CHECK_FALSE(ShadowVolumeAffectsLight(false, pending[0]._volume, newLight));
        CHECK(ShadowVolumeAffectsLight(false, pending[1]._volume, newLight));
        CHECK(batch.begin(pending.size())._count == 2u);
    }

    TEST_CASE("Cascade feedback stores independent caster bounds", "[lighting][shadows]")
    {
        ShadowCasterBounds feedback[3]{};
        BoundingBox first{ 10.f, 20.f, 30.f, 12.f, 22.f, 32.f };
        const BoundingBox second{ 14.f, 24.f, 34.f, 16.f, 26.f, 36.f };
        ShadowCasterBounds* selected = SelectCascadeBoundsFeedback(feedback[2], 2u, true);
        REQUIRE(selected == &feedback[2]);
        CHECK_FALSE(selected->_valid);
        selected->add(first);
        selected->add(second);
        first.set(100.f, 100.f, 100.f, 200.f, 200.f, 200.f);
        CHECK(selected->_valid);
        CHECK(selected->_bounds._min.x == Catch::Approx(10.f));
        CHECK(selected->_bounds._min.y == Catch::Approx(20.f));
        CHECK(selected->_bounds._max.z == Catch::Approx(36.f));

        feedback[1].add(second);
        selected = SelectCascadeBoundsFeedback(feedback[1], 1u, false);
        CHECK(selected == nullptr);
        CHECK_FALSE(feedback[1]._valid);
        selected = SelectCascadeBoundsFeedback(feedback[0], 0u, true);
        CHECK(selected == nullptr);
        CHECK(feedback[2]._valid);
        selected = SelectCascadeBoundsFeedback(feedback[2], 2u, true);
        REQUIRE(selected == &feedback[2]);
        CHECK_FALSE(selected->_valid);
    }

    TEST_CASE("World AO has a stage pass variant of its own and keeps its pass slot", "[lighting][shadows][worldAO]")
    {
        const RenderStagePass worldAO = ShadowMap::WorldAOStagePass();
        CHECK(ShadowMap::IsWorldAOPass(worldAO));
        for (U8 type = 0u; type < to_base(ShadowType::COUNT); ++type)
        {
            RenderStagePass lightPass = worldAO;
            lightPass._variant = static_cast<RenderStagePass::VariantType>(type);
            CHECK_FALSE(ShadowMap::IsWorldAOPass(lightPass));
        }

        RenderStagePass lastCascade{ RenderStage::SHADOW, RenderPassType::COUNT,
                                     to_U16(Config::Lighting::MAX_SHADOW_CASTING_DIRECTIONAL_LIGHTS - 1u),
                                     static_cast<RenderStagePass::VariantType>(ShadowType::CSM) };
        lastCascade._pass = static_cast<RenderStagePass::PassIndex>(Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT - 1u);
        RenderStagePass firstPointFace{ RenderStage::SHADOW, RenderPassType::COUNT, 0u,
                                        static_cast<RenderStagePass::VariantType>(ShadowType::CUBEMAP) };
        CHECK(IndexForStage(worldAO) == IndexForStage(lastCascade) + 1u);
        CHECK(IndexForStage(firstPointFace) == IndexForStage(worldAO) + 1u);
    }

    TEST_CASE("World AO takes only node types that have a depth-only shadow shader", "[lighting][shadows][worldAO]")
    {
        for (U8 i = 0u; i < to_base(SceneNodeType::COUNT); ++i)
        {
            const SceneNodeType type = static_cast<SceneNodeType>(i);
            CAPTURE(i);
            // Particles, grass, water and sky build their own shadow programs, which write colour.
            const bool expected = type == SceneNodeType::TYPE_SPHERE_3D || type == SceneNodeType::TYPE_BOX_3D ||
                                  type == SceneNodeType::TYPE_QUAD_3D || type == SceneNodeType::TYPE_SUBMESH ||
                                  type == SceneNodeType::TYPE_TERRAIN;
            CHECK(DrawsInWorldAO(type) == expected);
            if (DrawsInWorldAO(type))
            {
                CHECK(IsShadowCaster(type, true));
            }
        }
    }

    TEST_CASE("CSM cascade range checks exclude World AO, farther splits and other shadow types", "[lighting][shadows]")
    {
        RenderStagePass nearest{ RenderStage::SHADOW, RenderPassType::COUNT, 0u,
                                 static_cast<RenderStagePass::VariantType>(ShadowType::CSM) };
        nearest._pass = RenderStagePass::PassIndex::PASS_0;
        CHECK(ShadowMap::IsCSMCascadeWithin(nearest, 0u));

        RenderStagePass worldAO = ShadowMap::WorldAOStagePass();
        CHECK_FALSE(ShadowMap::IsCSMCascadeWithin(worldAO, 0u));
        CHECK_FALSE(ShadowMap::IsCSMCascadeWithin(worldAO, Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT));

        RenderStagePass cascade1 = nearest;
        cascade1._pass = RenderStagePass::PassIndex::PASS_1;
        CHECK_FALSE(ShadowMap::IsCSMCascadeWithin(cascade1, 0u));
        CHECK(ShadowMap::IsCSMCascadeWithin(cascade1, 1u));

        RenderStagePass spot = nearest;
        spot._variant = static_cast<RenderStagePass::VariantType>(ShadowType::SINGLE);
        CHECK_FALSE(ShadowMap::IsCSMCascadeWithin(spot, 0u));
    }

    TEST_CASE("Shadow scratch blits preserve cascade destinations", "[lighting][shadows]")
    {
        constexpr U16 splits = Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT;
        constexpr U16 lightCount = Config::Lighting::MAX_SHADOW_CASTING_DIRECTIONAL_LIGHTS;
        for (U16 light = 0u; light < lightCount; ++light)
        {
            for (U16 cascade = 0u; cascade < splits; ++cascade)
            {
                const U16 destination = to_U16(light * splits + cascade);
                const RTBlitEntry blit = ShadowMap::ScratchBlit(destination);
                CHECK(blit._input._layerOffset == 0u);
                CHECK(blit._input._mipOffset == 0u);
                CHECK(blit._input._index == 0u);
                CHECK(blit._output._layerOffset == destination);
                CHECK(blit._output._mipOffset == 0u);
                CHECK(blit._output._index == 0u);
                CHECK(blit._layerCount == 1u);
                CHECK(blit._mipCount == 1u);
                CHECK(destination < ShadowMap::CSM_LAYER_COUNT);
            }
        }
    }

    TEST_CASE("Shadow layers retain their owner and can reclaim unused ranges", "[lighting][shadows]")
    {
        struct Layer
        {
            std::int64_t _lightGUID = -1;
            unsigned _lifetime = 32u;
            unsigned _contentLayers = 0u;
        };
        std::array<Layer, 6> layers{};
        layers[0] = { 10, 4u, 1u };
        layers[1] = { 20, 3u, 1u };
        layers[2] = { 10, 2u, 1u };
        layers[3] = { 30, 0u, 1u };

        CHECK_FALSE(TryReuseShadowLayers(layers, 10, 0u, 2u, 1u));
        CHECK(layers[0]._lifetime == 4u);
        CHECK_FALSE(TryReuseShadowLayers(layers, 10, 0u, 1u, 2u));
        CHECK(layers[0]._lifetime == 4u);
        CHECK(TryReuseShadowLayers(layers, 10, 0u, 1u, 1u));
        CHECK(layers[0]._lifetime == 0u);
        CHECK_FALSE(TryReuseShadowLayers(layers, 10, 5u, 2u, 1u));
        CHECK_FALSE(TryReuseShadowLayers(layers, 10, 0u, 0u, 1u));

        ReleaseShadowLayers(layers, 10, 32u);
        CHECK(layers[0]._lightGUID == -1);
        CHECK(layers[2]._lightGUID == -1);
        CHECK(layers[1]._lightGUID == 20);
        CHECK(layers[3]._lightGUID == 30);
        CHECK(FindAvailableShadowLayers(layers, 2u, 32u) == 4u);
        CHECK(FindAvailableShadowLayers(layers, 3u, 32u) == layers.size());
        CHECK(FindAvailableShadowLayers(layers, 3u, 1u) == 0u);
        CHECK(FindAvailableShadowLayers(layers, 7u, 1u) == layers.size());
    }

    TEST_CASE("Directional shadows reserve full blocks without fragmentation", "[lighting][shadows]")
    {
        struct Layer
        {
            std::int64_t _lightGUID = -1;
            unsigned _lifetime = 32u;
            unsigned _contentLayers = 0u;
        };
        std::array<Layer, 8> layers{};
        const auto allocate = [&layers](const std::int64_t owner, const std::size_t contentCount)
        {
            const std::size_t count = ShadowReservationCount(contentCount, 4u, true);
            const std::size_t offset = FindAvailableShadowLayers(layers, count, 32u);
            if (offset != layers.size())
            {
                for (std::size_t i = offset; i < offset + count; ++i)
                {
                    layers[i] = { owner, 0u, to_U32(contentCount) };
                }
            }
            return offset;
        };
        CHECK(ShadowReservationCount(0u, 4u, true) == 0u);
        CHECK(ShadowReservationCount(5u, 4u, true) == 0u);
        CHECK(ShadowReservationCount(1u, 4u, false) == 1u);
        CHECK(allocate(10, 1u) == 0u);
        CHECK(allocate(20, 4u) == 4u);
        ReleaseShadowLayers(layers, 10, 32u);
        CHECK(allocate(30, 4u) == 0u);
        CHECK(TryReuseShadowLayers(layers, 20, 4u, 4u, 4u));
        CHECK_FALSE(TryReuseShadowLayers(layers, 20, 4u, 4u, 3u));
    }

    TEST_CASE( "Every directional light and local player fits the CSM slots", "[lighting][shadows][csm][split-screen]" )
    {
        constexpr U8 MAX_CASCADES = Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT;
        constexpr U8 LIGHT_COUNT  = Config::Lighting::MAX_SHADOW_CASTING_DIRECTIONAL_LIGHTS;
        constexpr U8 PLAYER_COUNT = Config::MAX_LOCAL_PLAYER_COUNT;
        STATIC_CHECK( CSMCascadeCount( 0u, MAX_CASCADES ) == 1u );
        STATIC_CHECK( CSMCascadeCount( U8_MAX, MAX_CASCADES ) == MAX_CASCADES );

        struct Layer
        {
            I64 _owner = -1;
            U8 _lifetime = ShadowMap::MAX_SHADOW_FRAME_LIFETIME;
        };

        for ( U8 splitCount = 1u; splitCount <= MAX_CASCADES; ++splitCount )
        {
            for ( U8 lights = 1u; lights <= LIGHT_COUNT; ++lights )
            {
                for ( U8 players = 1u; players <= PLAYER_COUNT; ++players )
                {
                    CAPTURE( splitCount, lights, players );
                    const U8 cascades = CSMCascadeCount( splitCount, MAX_CASCADES );
                    const CSMSlotLayout layout = ComputeCSMSlotLayout( lights, players, cascades, 2048u,
                                                                       Config::Lighting::MIN_CSM_SLOTS,
                                                                       Config::Lighting::MIN_CSM_SLOT_RESOLUTION );
                    REQUIRE( layout.layerCount() <= ShadowMap::CSM_LAYER_COUNT );

                    std::array<Layer, ShadowMap::CSM_LAYER_COUNT> storage{};
                    const std::span<Layer> layers{ storage.data(), layout.layerCount() };
                    const size_t count = ShadowReservationCount( cascades, layout._cascadesPerSlot, true );
                    REQUIRE( count == cascades );
                    for ( U8 light = 0u; light < lights; ++light )
                    {
                        for ( U8 view = 0u; view < players; ++view )
                        {
                            const size_t offset = FindAvailableShadowLayers( layers, count, ShadowMap::MAX_SHADOW_FRAME_LIFETIME );
                            REQUIRE( offset != layers.size() );
                            for ( Layer& layer : layers.subspan( offset, count ) )
                            {
                                layer = { ShadowLayerOwner( light, view, PLAYER_COUNT ), 0u };
                            }
                        }
                    }
                    // Every pair owns its own layers.
                    for ( U8 light = 0u; light < lights; ++light )
                    {
                        for ( U8 view = 0u; view < players; ++view )
                        {
                            const I64 owner = ShadowLayerOwner( light, view, PLAYER_COUNT );
                            CHECK( std::ranges::count_if( layers, [owner]( const Layer& layer ) { return layer._owner == owner; } ) == cascades );
                        }
                    }
                }
            }
        }
    }

    TEST_CASE( "CSM slots double and halve their resolution as local players join", "[lighting][shadows][csm][split-screen]" )
    {
        constexpr U8 MIN_SLOTS = 2u;
        constexpr U16 FLOOR = 512u;
        // One player uses one of the two slots; the second player takes the spare.
        STATIC_CHECK( ComputeCSMSlotLayout( 1u, 1u, 4u, 2048u, MIN_SLOTS, FLOOR ) == CSMSlotLayout{ 2048u, 2u, 4u } );
        STATIC_CHECK( ComputeCSMSlotLayout( 1u, 2u, 4u, 2048u, MIN_SLOTS, FLOOR ) == CSMSlotLayout{ 2048u, 2u, 4u } );
        // A third player doubles the slots at half resolution, and the fourth takes the new spare.
        STATIC_CHECK( ComputeCSMSlotLayout( 1u, 3u, 4u, 2048u, MIN_SLOTS, FLOOR ) == CSMSlotLayout{ 1024u, 4u, 4u } );
        STATIC_CHECK( ComputeCSMSlotLayout( 1u, 4u, 4u, 2048u, MIN_SLOTS, FLOOR ) == CSMSlotLayout{ 1024u, 4u, 4u } );
        // Lights count like players.
        STATIC_CHECK( ComputeCSMSlotLayout( 2u, 2u, 4u, 2048u, MIN_SLOTS, FLOOR ) == CSMSlotLayout{ 1024u, 4u, 4u } );
        STATIC_CHECK( ComputeCSMSlotLayout( 2u, 4u, 4u, 2048u, MIN_SLOTS, FLOOR ) == CSMSlotLayout{ 512u, 8u, 4u } );
        // The cascade count rides along and does not change the slots.
        STATIC_CHECK( ComputeCSMSlotLayout( 1u, 3u, 2u, 2048u, MIN_SLOTS, FLOOR ) == CSMSlotLayout{ 1024u, 4u, 2u } );
        STATIC_CHECK( ComputeCSMSlotLayout( 1u, 3u, 2u, 2048u, MIN_SLOTS, FLOOR ).layerCount() == 8u );
        // The floor stops the halving, and a configured resolution below it is kept.
        STATIC_CHECK( ComputeCSMSlotLayout( 2u, 4u, 4u, 1024u, MIN_SLOTS, FLOOR ) == CSMSlotLayout{ 512u, 8u, 4u } );
        STATIC_CHECK( ComputeCSMSlotLayout( 1u, 4u, 4u, 256u, MIN_SLOTS, FLOOR ) == CSMSlotLayout{ 256u, 4u, 4u } );
        // No light or player still keeps the minimum layout.
        STATIC_CHECK( ComputeCSMSlotLayout( 0u, 0u, 3u, 2048u, MIN_SLOTS, FLOOR ) == CSMSlotLayout{ 2048u, 2u, 3u } );

        // Above the floor, adding slots never takes more memory than the minimum layout.
        constexpr U64 minimumTexels = U64{ MIN_SLOTS } * 2048u * 2048u;
        for ( U8 lights = 1u; lights <= Config::Lighting::MAX_SHADOW_CASTING_DIRECTIONAL_LIGHTS; ++lights )
        {
            for ( U8 players = 1u; players <= Config::MAX_LOCAL_PLAYER_COUNT; ++players )
            {
                CAPTURE( lights, players );
                const CSMSlotLayout layout = ComputeCSMSlotLayout( lights, players, 4u, 2048u, MIN_SLOTS, FLOOR );
                CHECK( layout._slotCount >= lights * players );
                CHECK( isPowerOfTwo( layout._slotCount ) );
                CHECK( U64{ layout._slotCount } * layout._resolution * layout._resolution <= minimumTexels );
            }
        }
    }

    TEST_CASE( "Each local player owns its own layers of a directional light", "[lighting][shadows][csm][split-screen]" )
    {
        constexpr U8 VIEWS = Config::MAX_LOCAL_PLAYER_COUNT;
        std::set<I64> owners;
        for ( I64 guid = 0; guid < 16; ++guid )
        {
            for ( U8 view = 0u; view < VIEWS; ++view )
            {
                CHECK( owners.insert( ShadowLayerOwner( guid, view, VIEWS ) ).second );
            }
        }
        CHECK( ShadowLayerOwner( 7, 0u, VIEWS ) != ShadowLayerOwner( 7, 1u, VIEWS ) );
    }

    namespace
    {
        struct SlotTable
        {
            static constexpr U8 VIEWS = Config::MAX_LOCAL_PLAYER_COUNT;
            static constexpr U8 CASCADES = 4u;
            static constexpr U16 EXPIRED = ShadowMap::MAX_SHADOW_FRAME_LIFETIME;

            struct Layer
            {
                I64 _lightGUID = -1;
                U16 _lifetime = EXPIRED;
                U16 _contentLayers = 0u;
            };

            [[nodiscard]] size_t reserve( const I64 light, const U8 view )
            {
                const size_t offset = FindAvailableShadowLayers( _layers, CASCADES, EXPIRED );
                for ( size_t i = offset; i < std::min<size_t>( offset + CASCADES, _layers.size() ); ++i )
                {
                    _layers[i] = { ShadowLayerOwner( light, view, VIEWS ), 0u, CASCADES };
                }
                return offset;
            }

            [[nodiscard]] bool keeps( const I64 light, const U8 view, const size_t offset )
            {
                return TryReuseShadowLayers( _layers, ShadowLayerOwner( light, view, VIEWS ), offset, CASCADES, CASCADES );
            }

            void release( const I64 light, const U8 firstView )
            {
                ReleaseShadowViews( _layers, light, firstView, VIEWS, EXPIRED );
            }

            std::array<Layer, 2u * CASCADES> _layers{};
        };
    }

    TEST_CASE( "Players and lights that go give up their shadow slots at once", "[lighting][shadows][csm][split-screen]" )
    {
        constexpr I64 SUN = 7;
        constexpr I64 MOON = 8;
        SlotTable slots{};
        const size_t first = slots.reserve( SUN, 0u );
        const size_t second = slots.reserve( SUN, 1u );

        // The second player leaves. A caster that moves now only reaches the first player's view.
        slots.release( SUN, 1u );
        CHECK( slots.keeps( SUN, 0u, first ) );
        const bool cacheValid = slots.keeps( SUN, 1u, second );
        CHECK_FALSE( cacheValid );
        // Back at the same place with nothing marked dirty, the player gets every cascade redrawn, its static base too.
        const ShadowRefreshPlan plan = BuildShadowRefreshPlan( SlotTable::CASCADES, 0u, cacheValid, false, false );
        CHECK( plan._staticMask == ShadowLayerMask( SlotTable::CASCADES ) );
        CHECK( plan.updateMask() == ShadowLayerMask( SlotTable::CASCADES ) );
        CHECK( slots.reserve( SUN, 1u ) == second );

        // Both slots are taken. A light that replaces another one does not wait for the old layers to age.
        CHECK( slots.reserve( MOON, 0u ) == slots._layers.size() );
        slots.release( SUN, 0u );
        CHECK( slots.reserve( MOON, 0u ) == first );
        CHECK( slots.reserve( MOON, 1u ) == second );
    }

    TEST_CASE( "Any shadow map resolution setting gives a size that can be created", "[lighting][shadows][csm]" )
    {
        STATIC_CHECK( ShadowMapResolution( 0u ) == Config::Lighting::MIN_SHADOW_MAP_RESOLUTION );
        STATIC_CHECK( ShadowMapResolution( 1u ) == Config::Lighting::MIN_SHADOW_MAP_RESOLUTION );
        STATIC_CHECK( ShadowMapResolution( 1000u ) == 1024u );
        STATIC_CHECK( ShadowMapResolution( 2048u ) == 2048u );
        STATIC_CHECK( ShadowMapResolution( 1u << 31u ) == Config::Lighting::MAX_SHADOW_MAP_RESOLUTION );
        STATIC_CHECK( ShadowMapResolution( U32_MAX ) == Config::Lighting::MAX_SHADOW_MAP_RESOLUTION );
    }

    TEST_CASE("Shadow slots cover the budget and repack cached lights safely", "[lighting][shadows]")
    {
        ShadowPassSlots<3> full(12u);
        constexpr std::array<std::uint32_t, 3> limits{{ 2u, 4u, 6u }};
        for (std::size_t type = 0u; type < 3u; ++type)
        {
            for (std::int32_t index = 0; index < to_I32(limits[type]); ++index)
            {
                REQUIRE(full.hasCapacity(type, limits[type]));
                CHECK(full.reserve(type, limits[type]) == index);
            }
            CHECK_FALSE(full.hasCapacity(type, limits[type]));
        }
        CHECK_FALSE(full.hasCapacity(0u, limits[0]));
        CHECK(full.reserve(0u, limits[0]) == -1);

        struct Candidate
        {
            bool _eligible;
            bool _cached;
            bool _generated;
            int _properties;
            std::int32_t _slot = -1;
        };
        std::array<Candidate, 4> lights{{
            { true, true, false, 101 },
            { true, false, true, 202 },
            { false, false, true, 303 },
            { true, false, false, 404 }
        }};
        auto runPass = [&lights](const std::array<std::size_t, 4>& order)
        {
            ShadowPassSlots<1> slots(2u);
            std::array<int, 2> properties{};
            for (Candidate& light : lights)
            {
                light._slot = -1;
            }
            for (const std::size_t index : order)
            {
                Candidate& light = lights[index];
                if (!light._eligible || !slots.hasCapacity(0u, 2u) || (!light._cached && !light._generated))
                {
                    continue;
                }
                light._slot = slots.reserve(0u, 2u);
                properties[light._slot] = light._properties;
            }
            return properties;
        };

        const auto first = runPass({{ 2u, 3u, 0u, 1u }});
        CHECK(lights[0]._slot == 0);
        CHECK(lights[1]._slot == 1);
        CHECK(lights[2]._slot == -1);
        CHECK(lights[3]._slot == -1);
        CHECK(first[0] == 101);
        CHECK(first[1] == 202);

        lights[1]._cached = true;
        const auto reordered = runPass({{ 1u, 0u, 2u, 3u }});
        CHECK(lights[1]._slot == 0);
        CHECK(lights[0]._slot == 1);
        CHECK(reordered[0] == 202);
        CHECK(reordered[1] == 101);
    }

    TEST_CASE("Directional shadow camera changes include view projection and clip planes", "[lighting][shadows]")
    {
        using Matrix = std::array<float, 16>;
        ShadowCameraState<Matrix> state;
        Matrix view{};
        Matrix projection{};
        CHECK(state.update(view, projection, 0.1f, 100.f));
        CHECK_FALSE(state.update(view, projection, 0.1f, 100.f));

        view[12] = 1.f;
        CHECK(state.update(view, projection, 0.1f, 100.f));
        view[0] = 0.5f;
        CHECK(state.update(view, projection, 0.1f, 100.f));
        projection[5] = 2.f;
        CHECK(state.update(view, projection, 0.1f, 100.f));
        CHECK(state.update(view, projection, 0.2f, 100.f));
        CHECK(state.update(view, projection, 0.2f, 200.f));
        CHECK_FALSE(state.update(view, projection, 0.2f, 200.f));
    }

    TEST_CASE("Directional shadow camera comparisons short circuit by cost", "[lighting][shadows]")
    {
        struct CountingMatrix
        {
            int _value = 0;
            unsigned* _comparisons = nullptr;

            bool compare(const CountingMatrix& other, [[maybe_unused]] const F32 epsilon) const noexcept
            {
                ++*_comparisons;
                return _value == other._value;
            }
        };
        unsigned viewComparisons = 0u;
        unsigned projectionComparisons = 0u;
        CountingMatrix view{ 0, &viewComparisons };
        CountingMatrix projection{ 0, &projectionComparisons };
        ShadowCameraState<CountingMatrix> state;

        CHECK(state.update(view, projection, 0.1f, 100.f));
        CHECK(state.update(view, projection, 0.2f, 100.f));
        CHECK(state.update(view, projection, 0.2f, 200.f));
        CHECK(viewComparisons == 0u);
        CHECK(projectionComparisons == 0u);
        view._value = 1;
        CHECK(state.update(view, projection, 0.2f, 200.f));
        CHECK(viewComparisons == 1u);
        CHECK(projectionComparisons == 0u);
        projection._value = 1;
        CHECK(state.update(view, projection, 0.2f, 200.f));
        CHECK(viewComparisons == 2u);
        CHECK(projectionComparisons == 1u);
    }

    TEST_CASE("Shadow static cache keys compare floats within per-field tolerances", "[lighting][shadows]")
    {
        ShadowStaticCacheKey base{};
        base._owner = 7;
        base._viewProjection.fill(0.25f);
        base._visibilityDistances = {300.f, 150.f};
        base._rangeCameraEye = {10.f, 2.f, -4.f};

        const auto withinAndBeyond = [&](auto mutate, const F32 tolerance)
        {
            ShadowStaticCacheKey within = base;
            mutate(within, tolerance * 0.5f);
            CHECK(within == base);

            ShadowStaticCacheKey beyond = base;
            mutate(beyond, tolerance * 2.f);
            CHECK_FALSE(beyond == base);
        };

        withinAndBeyond([](ShadowStaticCacheKey& key, const F32 delta) { key._viewProjection[13] += delta; }, SHADOW_MATRIX_TOLERANCE);
        withinAndBeyond([](ShadowStaticCacheKey& key, const F32 delta) { key._rangeCameraEye[1] += delta; }, SHADOW_POSITION_TOLERANCE);
        withinAndBeyond([](ShadowStaticCacheKey& key, const F32 delta) { key._visibilityDistances[0] -= delta; }, SHADOW_DISTANCE_TOLERANCE);
        withinAndBeyond([](ShadowStaticCacheKey& key, const F32 delta) { key._visibilityDistances[2] += delta; }, SHADOW_DISTANCE_TOLERANCE);

        ShadowStaticCacheKey otherOwner = base;
        otherOwner._owner = 8;
        CHECK_FALSE(otherOwner == base);
        ShadowStaticCacheKey otherRevision = base;
        otherRevision._coverageRevision = 1u;
        CHECK_FALSE(otherRevision == base);
        ShadowStaticCacheKey otherTreeCascade = base;
        otherTreeCascade._treeShadowMaxCascade = 2u;
        CHECK_FALSE(otherTreeCascade == base);
        ShadowStaticCacheKey otherCasterExtent = base;
        otherCasterExtent._minCasterExtent = 1.75f;
        CHECK_FALSE(otherCasterExtent == base);
        ShadowStaticCacheKey otherWindCascade = base;
        otherWindCascade._treeWindMaxCascade = 2u;
        CHECK_FALSE(otherWindCascade == base);
    }

    namespace
    {
        ShadowStaticCacheKey CascadeKey(const mat4<F32>& vp, const U8 splits = 3u)
        {
            return {._viewProjection = std::to_array(vp.mat), ._resolution = {2048u, 2048u}, ._splitCount = splits};
        }
    }

    TEST_CASE("Distant cascades reject stale texels and depths even for a single split", "[lighting][shadows][cascade-cache]")
    {
        const auto projection = [](const F32 halfWidth, const F32 depth)
        {
            return Camera::Ortho(-halfWidth, halfWidth, -halfWidth, halfWidth, 0.1f, depth);
        };

        ShadowStaticCacheState cache{};
        const mat4<F32> original = projection(3400.f, 6800.f);
        cache.complete(CascadeKey(original, 1u), false);
        const mat4<F32> zoomed = projection(3392.f, 6800.f);
        const float4 receiver{3000.f, 0.f, -1000.f, 1.f};
        const auto texel = [&](const mat4<F32>& vp)
        {
            return (ShadowMap::BiasedViewProjection(vp) * receiver).x * cache._key._resolution[0];
        };
        REQUIRE(std::abs(texel(zoomed) - texel(original)) > 2.f);
        CHECK(cache.needsRefresh(CascadeKey(zoomed, 1u), false));
        CHECK(cache.needsRefresh(CascadeKey(projection(3400.f, 6784.f), 1u), false));

        // Even a tiny cross-axis term can displace receivers far from the origin.
        const float3 eye{0.f, 100000.f, 0.f};
        const mat4<F32> view = Camera::LookAt(eye, eye + float3{0.f, 0.f, -1.f}, WORLD_Y_AXIS);
        const mat4<F32> shifted = mat4<F32>::Multiply(original, view);
        cache.complete(CascadeKey(shifted), false);
        mat4<F32> rolled = shifted;
        rolled.m[1][0] += 1e-7f;
        const float4 distant{0.f, eye.y, -1000.f, 1.f};
        REQUIRE(std::abs((rolled * distant).x - (shifted * distant).x) * 1024.f > 10.f);
        CHECK(cache.needsRefresh(CascadeKey(rolled), false));
    }

    TEST_CASE("Small zooms retain the caster and receiver grid until a cascade outgrows it", "[lighting][shadows][cascade-cache]")
    {
        Camera camera{ "cascade-cache-test", Camera::Mode::STATIC };
        const float3 direction = Normalized(float3{0.3f, -0.8f, 0.5f});
        const float3 center{75000.f, -14000.f, 52000.f};
        F32 coverage = 0.f;
        const auto fit = [&](const F32 radius, const F32 nearOffset = 0.f)
        {
            const float3 position = ShadowMap::FitCascadeCamera(camera, float4{center, radius}, direction, nearOffset, 2048u, nullptr, coverage);
            REQUIRE(position.distance(center) >= radius);
            return CascadeKey(camera.viewProjectionMatrix());
        };

        ShadowStaticCacheState farLayer{};
        farLayer.complete(fit(3400.f), false);
        const mat4<F32> staticVP = camera.viewProjectionMatrix();
        const float4 point{center + float3{2300.f, 10.f, -500.f}, 1.f};
        const float4 receiver = ShadowMap::BiasedViewProjection(staticVP) * point;
        for (const F32 radius : {3393.f, 3300.f, 3399.9375f, 3400.f})
        {
            CAPTURE(radius);
            const ShadowStaticCacheKey key = fit(radius);
            CHECK_FALSE(farLayer.needsRefresh(key, false));
            const CameraSnapshot& snapshot = camera.snapshot();
            const mat4<F32> dynamicVP = mat4<F32>::Multiply(snapshot._projectionMatrix, snapshot._viewMatrix);
            CHECK(std::ranges::equal(dynamicVP.mat, staticVP.mat));
            const float4 clip = dynamicVP * point;
            CHECK(receiver.x == Catch::Approx(clip.x * 0.5f + 0.5f).margin(1e-5f));
            CHECK(receiver.y == Catch::Approx(clip.y * 0.5f + 0.5f).margin(1e-5f));
            CHECK(receiver.z == Catch::Approx(ToDeviceDepth(clip.z)).margin(1e-5f));
        }
        CHECK(farLayer.needsRefresh(fit(3400.f, 16.f), false));
        CHECK(farLayer.needsRefresh(fit(3400.f), true));
        CHECK(farLayer.needsRefresh(fit(3400.0625f), false));
        farLayer.complete(fit(3400.0625f), false);
        CHECK_FALSE(farLayer.needsRefresh(fit(3400.f), false));
        CHECK_FALSE(farLayer.needsRefresh(fit(3401.f), false));

        ShadowStaticCacheState nearLayer{};
        const F32 farCoverage = coverage;
        coverage = 0.f;
        nearLayer.complete(fit(64.f), false);
        CHECK(nearLayer.needsRefresh(fit(64.0625f), false));
        coverage = farCoverage;
        CHECK_FALSE(farLayer.needsRefresh(fit(3400.0625f), false));
    }

    TEST_CASE("Cascade coverage includes the edge of a snapped cell after texel rounding", "[lighting][shadows][cascade-cache]")
    {
        Camera camera{ "cascade-boundary-test", Camera::Mode::STATIC };
        for (const F32 sign : {-1.f, 1.f})
        {
            // Just across the half-cell boundary for a 64 metre slice.
            const float3 center{sign * 4.269f, -sign * 4.269f, sign * 4.269f};
            F32 coverage = 0.f;
            const float3 position = ShadowMap::FitCascadeCamera(camera, float4{center, 64.f}, float3{0.f, 0.f, -1.f}, 0.f, 2048u, nullptr, coverage);
            CHECK(position.z > center.z + 64.f);
            const mat4<F32> vp = ShadowMap::BiasedViewProjection(camera.viewProjectionMatrix());
            for (const float3& axis : {WORLD_X_AXIS, WORLD_Y_AXIS, WORLD_Z_AXIS})
            {
                for (const F32 distance : {-64.f, 64.f})
                {
                    const float4 edge = vp * float4{center + axis * distance, 1.f};
                    CHECK(edge.x >= 0.f);
                    CHECK(edge.x <= 1.f);
                    CHECK(edge.y >= 0.f);
                    CHECK(edge.y <= 1.f);
                    CHECK(edge.z >= 0.f);
                    CHECK(edge.z <= 1.f);
                }
            }
        }
    }

    TEST_CASE("Moving across cells preserves the shadow texel phase", "[lighting][shadows][cascade-cache]")
    {
        Camera camera{ "cascade-motion-test", Camera::Mode::STATIC };
        F32 coverage = 0.f;
        const float3 direction = Normalized(float3{0.56f, -0.66f, 0.5f});
        const float4 point{160.f, 15.f, 280.f, 1.f};
        const auto texel = [&](const F32 x)
        {
            static_cast<void>(ShadowMap::FitCascadeCamera(camera, float4{x, 15.f, 280.f, 64.f}, direction, 0.f, 2048u, nullptr, coverage));
            return (ShadowMap::BiasedViewProjection(camera.viewProjectionMatrix()) * point).xy * 2048.f;
        };
        const float2 start = texel(160.f);
        for (U32 i = 1u; i <= 40u; ++i)
        {
            const float2 shift = texel(160.f - to_F32(i)) - start;
            for (const F32 mipScale : {1.f, 2.f, 4.f, 8.f, 16.f, 32.f, 64.f, 128.f})
            {
                CAPTURE(i, mipScale);
                CHECK(std::abs(shift.x - std::round(shift.x / mipScale) * mipScale) < 0.01f);
                CHECK(std::abs(shift.y - std::round(shift.y / mipScale) * mipScale) < 0.01f);
            }
        }
        CHECK((texel(120.f) - start).length() > 1.f);
    }

    TEST_CASE("A turning light keeps the shadow texels around a distant camera in place", "[lighting][shadows][cascade-cache]")
    {
        constexpr F32 resolution = 2048.f;
        constexpr F32 cell = resolution / 16.f;
        constexpr F32 radius = 15.f;
        constexpr U32 steps = 200u;
        constexpr F32 lightStepDegrees = 0.02f;

        const auto direction = [](const U32 step)
        {
            const F32 hourAngle = Angle::to_RADIANS(Angle::DEGREES_F{20.f + lightStepDegrees * to_F32(step)}).value;
            return Normalized(float3{std::sin(hourAngle), -0.8f * std::cos(hourAngle), 0.6f * std::cos(hourAngle)});
        };
        // Largest shift of the texel grid at the camera between two light steps. Whole cells do not count: they resample nothing.
        const auto largestShift = [&](const float3& start, const float3& walkPerStep, CascadeGridAnchor* grid)
        {
            Camera camera{ "cascade-turning-light-test", Camera::Mode::STATIC };
            F32 coverage = 0.f;
            const auto texel = [&](const float3& eye, const float3& point, const U32 step)
            {
                const float3 position = ShadowMap::FitCascadeCamera(camera, float4{eye, radius}, direction(step), 0.f, to_U32(resolution), nullptr, coverage, 0.f, grid);
                CHECK(position.distance(eye) >= radius);
                return (ShadowMap::BiasedViewProjection(camera.viewProjectionMatrix()) * float4{point, 1.f}).xy * resolution;
            };

            F32 largest = 0.f;
            for (U32 step = 1u; step <= steps; ++step)
            {
                const float3 eye = start + walkPerStep * to_F32(step);
                const float2 before = texel(eye, eye, step - 1u);
                float2 shift = texel(eye, eye, step) - before;
                shift.x -= std::round(shift.x / cell) * cell;
                shift.y -= std::round(shift.y / cell) * cell;
                largest = std::max(largest, shift.length());
            }
            return largest;
        };

        const float3 distant{400.f, 20.f, -300.f};
        for (const float3& walk : {VECTOR3_ZERO, float3{0.3f, 0.f, 0.2f}, float3{-7.f, 0.5f, 11.f}})
        {
            CAPTURE(walk.x, walk.y, walk.z);
            CascadeGridAnchor grid{};
            CHECK(largestShift(distant, walk, nullptr) > 2.f);
            CHECK(largestShift(distant, walk, &grid) < 0.25f);
        }

        // Two players far apart draw in turns
        const auto largestShiftOfTwo = [&](const PlayerIndex firstPlayer, const PlayerIndex secondPlayer)
        {
            F32 largest = 0.f;
            Camera camera{ "cascade-two-views-test", Camera::Mode::STATIC };
            const std::array<float3, 2u> eyes{ distant, float3{-350.f, 10.f, 420.f} };
            const std::array<PlayerIndex, 2u> players{ firstPlayer, secondPlayer };
            CascadeGridAnchors grids{};
            std::array<float2, 2u> previous{};
            for (U32 step = 0u; step <= steps; ++step)
            {
                for (size_t view = 0u; view < eyes.size(); ++view)
                {
                    F32 coverage = 0.f;
                    const float3 position = ShadowMap::FitCascadeCamera(camera, float4{eyes[view], radius}, direction(step), 0.f, to_U32(resolution), nullptr, coverage, 0.f, &grids.at(players[view], 0u));
                    CHECK(position.distance(eyes[view]) >= radius);
                    const float2 texel = (ShadowMap::BiasedViewProjection(camera.viewProjectionMatrix()) * float4{eyes[view], 1.f}).xy * resolution;
                    float2 shift = texel - previous[view];
                    shift.x -= std::round(shift.x / cell) * cell;
                    shift.y -= std::round(shift.y / cell) * cell;
                    // The first turn of the light moves the grid off the world origin
                    largest = step > 1u ? std::max(largest, shift.length()) : 0.f;
                    previous[view] = texel;
                }
            }
            return largest;
        };
        CHECK(largestShiftOfTwo(0u, 1u) < 0.25f);
        CHECK(largestShiftOfTwo(0u, 0u) > 0.25f);
        const ShadowRefreshPlan secondPlayer = BuildShadowRefreshPlan(4u,    //layerCount
                                                                      0u,    //dirtyLayers
                                                                      true,  //cacheValid
                                                                      false, //staticDirty
                                                                      false, //dynamicDirty
                                                                      0u,    //pendingCascades
                                                                      0u,    //dynamicLayers
                                                                      true,  //viewDirty
                                                                      1u);   //player
        CHECK(secondPlayer._player == 1u);
    }

    TEST_CASE("The shadow grid only changes its anchor together with the light direction", "[lighting][shadows][cascade-cache]")
    {
        Camera camera{ "cascade-anchor-test", Camera::Mode::STATIC };
        const float3 first = Normalized(float3{0.56f, -0.66f, 0.5f});
        const float3 second = Normalized(float3{0.56f, -0.65f, 0.5f});
        const float4 point{560.f, 15.f, 280.f, 1.f};
        CascadeGridAnchor grid{};
        F32 coverage = 0.f;
        const auto fit = [&](const F32 x, const float3& direction, CascadeGridAnchor* anchor)
        {
            static_cast<void>(ShadowMap::FitCascadeCamera(camera, float4{x, 15.f, 280.f, 64.f}, direction, 0.f, 2048u, nullptr, coverage, 0.f, anchor));
            return camera.viewProjectionMatrix();
        };
        const auto texel = [&](const mat4<F32>& viewProjection)
        {
            return (ShadowMap::BiasedViewProjection(viewProjection) * point).xy * 2048.f;
        };

        // A light that never turned keeps the grid of the world origin.
        for (const F32 x : {560.f, 540.f, 600.f})
        {
            const mat4<F32> plain = fit(x, first, nullptr);
            const mat4<F32> anchored = fit(x, first, &grid);
            CHECK(std::ranges::equal(plain.mat, anchored.mat));
        }
        CHECK(grid._point == VECTOR3_ZERO);

        const mat4<F32> turned = fit(560.f, second, &grid);
        const float3 anchor = grid._point;
        CHECK(anchor.distance(float3{600.f, 15.f, 280.f}) < 64.f);

        const float2 start = texel(turned);
        for (U32 i = 1u; i <= 40u; ++i)
        {
            CAPTURE(i);
            const float2 shift = texel(fit(560.f - to_F32(i), second, &grid)) - start;
            CHECK(std::abs(shift.x - std::round(shift.x / 128.f) * 128.f) < 0.02f);
            CHECK(std::abs(shift.y - std::round(shift.y / 128.f) * 128.f) < 0.02f);
            CHECK(grid._point == anchor);
        }
        // Coming back reproduces the transform exactly, so the cached static shadows stay usable.
        const mat4<F32> returned = fit(560.f, second, &grid);
        CHECK(std::ranges::equal(returned.mat, turned.mat));
    }

    TEST_CASE("A near-vertical light keeps its basis across world coordinate precision changes", "[lighting][shadows][cascade-cache]")
    {
        Camera camera{ "cascade-basis-test", Camera::Mode::STATIC };
        const float3 direction = Normalized(float3{0.000399f, -1.f, 0.000399f});
        F32 coverage = 0.f;
        const auto texel = [&](const F32 x)
        {
            static_cast<void>(ShadowMap::FitCascadeCamera(camera, float4{x, 0.f, 800.f, 64.f}, direction, 0.f, 2048u, nullptr, coverage));
            return (ShadowMap::BiasedViewProjection(camera.viewProjectionMatrix()) * float4{1024.f, 0.f, 800.f, 1.f}).xy * 2048.f;
        };
        const float2 start = texel(1010.f);
        const float2 shift = texel(1035.f) - start;
        CHECK(std::abs(shift.x - std::round(shift.x)) < 0.01f);
        CHECK(std::abs(shift.y - std::round(shift.y)) < 0.01f);
    }

    TEST_CASE("Fitted casters clear the near clip at a depth step", "[lighting][shadows][cascade-cache]")
    {
        Camera camera{ "cascade-caster-test", Camera::Mode::STATIC };
        F32 coverage = 0.f;
        // Place the next caster just inside the fitted eye position but closer than the near clip.
        const BoundingBox initial{float3{-1.f}, float3{1.f, 1.f, 72.f}};
        const float3 eye = ShadowMap::FitCascadeCamera(camera, float4{VECTOR3_ZERO, 64.f}, float3{0.f, 0.f, -1.f}, 0.f, 2048u, &initial, coverage);
        const BoundingBox casters{float3{-1.f}, float3{1.f, 1.f, eye.z - 0.5f * camera.snapshot()._zPlanes.min}};
        const float3 position = ShadowMap::FitCascadeCamera(camera, float4{VECTOR3_ZERO, 64.f}, float3{0.f, 0.f, -1.f}, 0.f, 2048u, &casters, coverage);
        CHECK(position.z - casters._max.z >= camera.snapshot()._zPlanes.min);
        CHECK((camera.viewProjectionMatrix() * float4{casters._max, 1.f}).z >= 0.f);
    }

    TEST_CASE("Retaining a larger grid with a negative offset cannot clip fitted casters", "[lighting][shadows][cascade-cache]")
    {
        Camera camera{ "cascade-offset-test", Camera::Mode::STATIC };
        const BoundingBox casters{float3{-1.f}, float3{1.f, 1.f, 64.f}};
        for (F32 coverage : {0.f, 63.f})
        {
            const float3 position = ShadowMap::FitCascadeCamera(camera, float4{0.f, 0.f, 3.8f, 60.f}, float3{0.f, 0.f, -1.f},
                                                               -5.f, 2048u, &casters, coverage);
            CHECK(position.z - casters._max.z >= camera.snapshot()._zPlanes.min);
            CHECK((camera.viewProjectionMatrix() * float4{casters._max, 1.f}).z >= 0.f);
        }
    }

    TEST_CASE("Small cascades reach the minimum distance towards the light on the same grid", "[lighting][shadows][cascade-cache]")
    {
        const float3 direction{0.f, 0.f, -1.f};
        constexpr F32 minReach = 50.f;

        Camera reached{ "cascade-reach-test", Camera::Mode::STATIC };
        Camera plain{ "cascade-plain-test", Camera::Mode::STATIC };
        F32 reachedCoverage = 0.f;
        F32 plainCoverage = 0.f;
        const float4 slice{0.25f, -0.5f, 10.f, 4.f};
        const float3 reachedEye = ShadowMap::FitCascadeCamera(reached, slice, direction, 0.f, 2048u, nullptr, reachedCoverage, minReach);
        const float3 plainEye = ShadowMap::FitCascadeCamera(plain, slice, direction, 0.f, 2048u, nullptr, plainCoverage);

        // A roof 45 m towards the light falls behind the near plane of a small cascade unless the cascade reaches it.
        const float4 roof{0.f, 0.f, slice.z + 45.f, 1.f};
        CHECK(plainEye.z < roof.z);
        CHECK((reached.viewProjectionMatrix() * roof).z >= 0.f);
        // Reach is measured from the slice centre, before it snaps to the light-space grid.
        for (const F32 sliceDepth : {10.f, 10.2f, 10.4f})
        {
            Camera snapped{ "cascade-snapped-reach-test", Camera::Mode::STATIC };
            F32 snappedCoverage = 0.f;
            const float3 snappedEye = ShadowMap::FitCascadeCamera(snapped, float4{slice.x, slice.y, sliceDepth, slice.w}, direction, 0.f, 2048u, nullptr, snappedCoverage, minReach);
            CAPTURE(sliceDepth);
            CHECK(snappedEye.z - snapped.snapshot()._zPlanes.min - sliceDepth >= minReach);
        }

        // A positive near offset already moves the eye towards the light and counts towards the reach.
        Camera offset{ "cascade-offset-reach-test", Camera::Mode::STATIC };
        F32 offsetCoverage = 0.f;
        const float3 offsetEye = ShadowMap::FitCascadeCamera(offset, slice, direction, 20.f, 2048u, nullptr, offsetCoverage, minReach);
        CHECK(offsetEye.z == Catch::Approx(reachedEye.z).margin(slice.w / 8.f));

        // Only the near side moves: texel size, lateral placement and the far plane stay put.
        CHECK(reachedCoverage == plainCoverage);
        for (const float4& point : {float4{1.3f, -2.1f, 0.5f, 1.f}, float4{-3.f, 2.5f, -1.f, 1.f}})
        {
            const float4 reachedClip = reached.viewProjectionMatrix() * point;
            const float4 plainClip = plain.viewProjectionMatrix() * point;
            CHECK(reachedClip.x == Catch::Approx(plainClip.x).margin(1e-5f));
            CHECK(reachedClip.y == Catch::Approx(plainClip.y).margin(1e-5f));
        }
        CHECK(reachedEye.z - reached.snapshot()._zPlanes.max == Catch::Approx(plainEye.z - plain.snapshot()._zPlanes.max).margin(1e-3f));

        // A cascade that already reaches far enough is unchanged.
        const float4 wideSlice{0.f, 0.f, 0.f, 64.f};
        reachedCoverage = 0.f;
        plainCoverage = 0.f;
        const float3 wideReachedEye = ShadowMap::FitCascadeCamera(reached, wideSlice, direction, 0.f, 2048u, nullptr, reachedCoverage, minReach);
        const float3 widePlainEye = ShadowMap::FitCascadeCamera(plain, wideSlice, direction, 0.f, 2048u, nullptr, plainCoverage);
        CHECK(wideReachedEye.z == widePlainEye.z);
        CHECK(reached.snapshot()._zPlanes.max == plain.snapshot()._zPlanes.max);
    }

    TEST_CASE("Cascade caster size cull follows where the cascade starts", "[lighting][shadows]")
    {
        const auto& bands = Config::Lighting::CSM_CASTER_SIZE_BANDS;
        REQUIRE(std::size(bands) >= 3u);
        F32 previousDistance = -1.f;
        F32 previousExtent = 0.f;
        for (const Config::Lighting::CSMCasterSizeBand& band : bands)
        {
            CHECK(band._fromDistance > previousDistance);
            CHECK(band._minExtent >= previousExtent);
            previousDistance = band._fromDistance;
            previousExtent = band._minExtent;
        }

        // Four cascades where the second ends just short of the second band: it starts close to the camera and keeps the
        // nearest threshold. Each later cascade takes the band its start distance falls in, not the one its index names.
        const F32 splitEnds[]{ bands[1]._fromDistance - 5.f, bands[1]._fromDistance + 1.f, bands[2]._fromDistance + 1.f, 1000.f };
        CHECK(ShadowMap::CascadeMinCasterExtent(splitEnds, 0u, CasterSizeCull::ALL_BANDS) == bands[0]._minExtent);
        CHECK(ShadowMap::CascadeMinCasterExtent(splitEnds, 1u, CasterSizeCull::ALL_BANDS) == bands[0]._minExtent);
        CHECK(ShadowMap::CascadeMinCasterExtent(splitEnds, 2u, CasterSizeCull::ALL_BANDS) == bands[1]._minExtent);
        CHECK(ShadowMap::CascadeMinCasterExtent(splitEnds, 3u, CasterSizeCull::ALL_BANDS) == bands[2]._minExtent);

        // A cascade starting exactly at a band edge takes that band; one starting past the last band keeps the last.
        const F32 edges[]{ bands[1]._fromDistance, bands[std::size(bands) - 1u]._fromDistance * 4.f };
        CHECK(ShadowMap::CascadeMinCasterExtent(edges, 1u, CasterSizeCull::ALL_BANDS) == bands[1]._minExtent);
        CHECK(ShadowMap::CascadeMinCasterExtent(edges, 2u, CasterSizeCull::ALL_BANDS) == previousExtent);
    }

    TEST_CASE("Marked casters are drawn at any size, except into the farthest cascades", "[lighting][shadows]")
    {
        const auto& bands = Config::Lighting::CSM_CASTER_SIZE_BANDS;
        // Once a band stops drawing marked casters, no farther one draws them again.
        bool drawsMarked = true;
        for (const Config::Lighting::CSMCasterSizeBand& band : bands)
        {
            CHECK((drawsMarked || !band._drawsMarkedCasters));
            drawsMarked = band._drawsMarkedCasters;
        }
        CHECK(bands[0]._drawsMarkedCasters);
        CHECK_FALSE(drawsMarked);

        F32 splitEnds[std::size(bands)]{};
        for (size_t i = 1u; i < std::size(bands); ++i)
        {
            splitEnds[i - 1u] = bands[i]._fromDistance;
        }
        for (U8 cascade = 0u; cascade < std::size(bands); ++cascade)
        {
            const Config::Lighting::CSMCasterSizeBand& band = bands[cascade];
            CHECK(&ShadowMap::CascadeCasterSizeBand(splitEnds, cascade) == &band);
            CHECK(ShadowMap::CascadeMinCasterExtent(splitEnds, cascade, CasterSizeCull::ALL_BANDS) == band._minExtent);
            CHECK(ShadowMap::CascadeMinCasterExtent(splitEnds, cascade, CasterSizeCull::UNMARKED_BANDS) == (band._drawsMarkedCasters ? 0.f : band._minExtent));
            CHECK(ShadowMap::CascadeMinCasterExtent(splitEnds, cascade, CasterSizeCull::NONE) == 0.f);
        }

        // World AO holds the shape of the surroundings, so a small moving object must not make it redraw.
        CHECK((ShadowMap::WorldAOCullFlags() & to_base(CullOptions::KEEP_ANY_SIZE_CASTERS)) == 0u);
    }

    TEST_CASE("A small empty parent does not hide a marked caster below it", "[lighting][shadows]")
    {
        const U16 defaults = to_base(CullOptions::DEFAULT_CULL_OPTIONS);
        const U16 keepsMarked = defaults | to_base(CullOptions::KEEP_ANY_SIZE_CASTERS);

        CHECK(RenderPassCuller::KeepAnySize(keepsMarked, true, false));
        CHECK(RenderPassCuller::KeepAnySize(keepsMarked, false, true));
        CHECK_FALSE(RenderPassCuller::KeepAnySize(keepsMarked, false, false));
        CHECK_FALSE(RenderPassCuller::KeepAnySize(defaults, true, true));
    }

    TEST_CASE("A signed near offset cannot reverse the light when the eye crosses the centre", "[lighting][shadows][cascade-cache]")
    {
        Camera camera{ "cascade-direction-test", Camera::Mode::STATIC };
        const BoundingBox casters{float3{-1.f, -1.f, -12.f}, float3{1.f, 1.f, -10.f}};
        F32 coverage = 0.f;
        for (const F32 radius : {70.f, 64.f})
        {
            static_cast<void>(ShadowMap::FitCascadeCamera(camera, float4{VECTOR3_ZERO, radius}, float3{0.f, 0.f, -1.f},
                                                         -70.f, 2048u, &casters, coverage));
            const mat4<F32>& vp = camera.viewProjectionMatrix();
            const F32 front = ToDeviceDepth((vp * float4{casters._max, 1.f}).z);
            const F32 back = ToDeviceDepth((vp * float4{casters._min, 1.f}).z);
            CHECK(front >= 0.f);
            CHECK(front < back);
            CHECK(back <= 1.f);
        }
    }

    TEST_CASE("Vertical shadow cameras snap and render in the same basis", "[lighting][shadows][cascade-cache]")
    {
        Camera camera{ "cascade-vertical-test", Camera::Mode::STATIC };
        const float3 center{3.99f, 0.f, 3.99f};
        for (const float3& direction : {float3{0.f, -1.f, 0.f}, Normalized(float3{0.0002f, -1.f, 0.0002f})})
        {
            F32 coverage = 0.f;
            static_cast<void>(ShadowMap::FitCascadeCamera(camera, float4{center, 64.f}, direction, 0.f, 2048u, nullptr, coverage));
            const mat4<F32>& vp = camera.viewProjectionMatrix();
            for (const F32 sign : {-1.f, 1.f})
            {
                const float3 edge = center + Normalized(float3{vp.m[0][0], vp.m[1][0], vp.m[2][0]}) * (sign * 64.f);
                CHECK(std::abs((vp * float4{edge, 1.f}).x) <= 1.f);
            }
        }
    }

    TEST_CASE("A slow zoom holds the grid until the cascade can recover meaningful resolution", "[lighting][shadows][cascade-cache]")
    {
        CameraSnapshot player{};
        player._zPlanes.set(0.1f, 2350.f);
        player._invViewMatrix = GetInverse(Camera::LookAt(float3{160.f, 15.f, 280.f}, float3{130.f, 15.f, 279.f}, WORLD_Y_AXIS));
        Camera light{ "cascade-zoom-test", Camera::Mode::STATIC };
        const float3 direction = Normalized(float3{0.56f, -0.66f, 0.5f});
        ShadowStaticCacheState cache{};
        F32 coverage = 0.f;
        U32 rebuilds = 0u;
        for (U32 i = 0u; i <= 400u; ++i)
        {
            const F32 fov = 70.f - 0.005f * to_F32(i);
            player._invProjectionMatrix = GetInverse(Camera::Perspective(fov, 16.f / 9.f, 0.1f, 2350.f));
            const float4 slice = ShadowMap::CascadeSliceSphere(player, 0.1f, 1.f);
            static_cast<void>(ShadowMap::FitCascadeCamera(light, slice, direction, 0.f, 2048u, nullptr, coverage));
            CHECK(coverage >= slice.w);
            const ShadowStaticCacheKey key = CascadeKey(light.viewProjectionMatrix());
            if (cache.needsRefresh(key, false))
            {
                cache.complete(key, false);
                ++rebuilds;
            }
            else
            {
                CHECK(cache._key._viewProjection == key._viewProjection);
            }
        }
        CHECK(rebuilds == 1u);
        player._invProjectionMatrix = GetInverse(Camera::Perspective(55.f, 16.f / 9.f, 0.1f, 2350.f));
        const float4 smaller = ShadowMap::CascadeSliceSphere(player, 0.1f, 1.f);
        static_cast<void>(ShadowMap::FitCascadeCamera(light, smaller, direction, 0.f, 2048u, nullptr, coverage));
        CHECK(cache.needsRefresh(CascadeKey(light.viewProjectionMatrix()), false));
        CHECK(coverage == smaller.w);
    }

    TEST_CASE("Shadow state changes below the tolerance accumulate instead of being lost", "[lighting][shadows]")
    {
        ShadowRangeState range;
        CHECK(range.update(10.f));
        F32 value = 10.f;
        bool detected = false;
        for (U32 step = 0u; step < 10u && !detected; ++step)
        {
            value += SHADOW_DISTANCE_TOLERANCE * 0.4f;
            detected = range.update(value);
        }
        CHECK(detected);

        using Matrix = std::array<float, 16>;
        ShadowCameraState<Matrix> camera;
        Matrix view{};
        const Matrix projection{};
        CHECK(camera.update(view, projection, 0.1f, 100.f));
        view[12] = SHADOW_MATRIX_TOLERANCE * 0.5f;
        CHECK_FALSE(camera.update(view, projection, 0.1f, 100.f));
        view[12] = SHADOW_MATRIX_TOLERANCE * 1.5f;
        CHECK(camera.update(view, projection, 0.1f, 100.f));
        CHECK_FALSE(camera.update(view, projection, 0.1f + SHADOW_DISTANCE_TOLERANCE * 0.5f, 100.f));
    }

    TEST_CASE("Shadow range anchors stay put within a cell and move across one", "[lighting][shadows]")
    {
        const std::array<F32, 3> step = ShadowRangeAnchorStep({4.f, 4.f}, 300.f);
        CHECK(step[0] == 16.f);
        CHECK(step[1] == Catch::Approx(15.f));
        CHECK(step[2] == 16.f);
        CHECK(ShadowRangeAnchorStep({40.f, 8.f}, 300.f)[0] == 40.f);
        CHECK(ShadowRangeAnchorStep({0.f, 0.f}, 300.f)[0] == Catch::Approx(15.f));

        const std::array<F32, 3> anchor = SnapShadowRangeAnchor({17.f, 2.f, -1.f}, step);
        CHECK(SnapShadowRangeAnchor({31.9f, 14.9f, -15.9f}, step) == anchor);
        CHECK(SnapShadowRangeAnchor({32.1f, 2.f, -1.f}, step) != anchor);
        CHECK(SnapShadowRangeAnchor({17.f, 2.f, 0.1f}, step) != anchor);

        ShadowStaticCacheKey key{};
        key._rangeCameraEye = anchor;
        ShadowStaticCacheState cache{};
        cache.complete(key, false);
        for (const std::array<F32, 3> eye : { std::array<F32, 3>{16.5f, 0.5f, -15.5f}, std::array<F32, 3>{31.f, 10.f, -0.5f} })
        {
            ShadowStaticCacheKey moved = key;
            moved._rangeCameraEye = SnapShadowRangeAnchor(eye, step);
            CHECK_FALSE(cache.needsRefresh(moved, false));
        }
        ShadowStaticCacheKey crossed = key;
        crossed._rangeCameraEye = SnapShadowRangeAnchor({48.5f, 2.f, -1.f}, step);
        CHECK(cache.needsRefresh(crossed, false));
    }

    TEST_CASE("Snapped cascade centres keep the cascade slice inside the padded extents", "[lighting][shadows]")
    {
        const float3 lightDirection = Normalized(float3{0.3f, -0.8f, 0.5f});
        const float3 forward = lightDirection;
        float3 right = Cross(forward, WORLD_Y_AXIS);
        right.normalize();
        const float3 up = Cross(right, forward);

        constexpr F32 radius = 20.f;
        constexpr F32 step = (2.f * radius) / 16.f;
        const float3 base{103.f, 7.f, -41.f};
        const float3 snappedBase = ShadowMap::SnapCascadeCenter(base, lightDirection, step);

        U32 sameCell = 0u;
        for (U32 sample = 0u; sample < 256u; ++sample)
        {
            const float3 center = base + float3{Random(-3.f * step, 3.f * step), Random(-3.f * step, 3.f * step), Random(-3.f * step, 3.f * step)};
            const float3 snapped = ShadowMap::SnapCascadeCenter(center, lightDirection, step);
            const float3 offset = center - snapped;
            for (const float3& axis : {right, up, forward})
            {
                CHECK(std::abs(Dot(offset, axis)) + radius <= radius + step * 0.5f + 1e-3f);
            }
            sameCell += snapped.compare(snappedBase, 1e-4f) ? 1u : 0u;
        }
        CHECK(sameCell < 256u);

        const float3 nudged = snappedBase + right * (step * 0.25f) + up * (step * 0.25f);
        CHECK(ShadowMap::SnapCascadeCenter(nudged, lightDirection, step).compare(snappedBase, 1e-4f));
        CHECK(QuantiseUpToStep(0.1f, step) == Catch::Approx(step));
        CHECK(QuantiseUpToStep(step * 1.01f, step) == Catch::Approx(step * 2.f));
        CHECK(QuantiseUpToStep(0.f, step) == 0.f);
    }

    TEST_CASE("Cascade slice spheres keep one radius for every view", "[lighting][shadows]")
    {
        // A 90 degree vertical field of view puts the frustum's top edge one unit up per unit of depth.
        constexpr F32 halfHeight = 1.f;
        constexpr F32 aspect = 16.f / 9.f;
        constexpr F32 nearPlane = 0.1f;
        constexpr F32 farPlane = 1000.f;
        constexpr F32 nearFraction = 0.03f;
        constexpr F32 farFraction = 0.11f;

        CameraSnapshot camera{};
        camera._projectionMatrix = Camera::Perspective( 90.f, aspect, nearPlane, farPlane );
        camera._invProjectionMatrix = GetInverse( camera._projectionMatrix );
        camera._zPlanes.set( nearPlane, farPlane );

        constexpr F32 halfWidth = halfHeight * aspect;
        const F32 sliceNear = nearPlane + (farPlane - nearPlane) * nearFraction;
        const F32 sliceFar = nearPlane + (farPlane - nearPlane) * farFraction;
        const F32 halfDepth = (sliceFar - sliceNear) * 0.5f;

        F32 referenceRadius = 0.f;
        for ( U32 sample = 0u; sample < 512u; ++sample )
        {
            // Tiny steps between views are what exposes a radius that depends on the view matrix.
            const F32 yaw = 0.5f + to_F32( sample ) * 0.002f;
            const F32 pitch = -0.9f + to_F32( sample ) * 0.0005f;
            const float3 eye{ 1200.f + to_F32( sample ) * 0.05f, 60.f, -3400.f + to_F32( sample ) * 0.03f };
            const float3 forward{ std::sin( yaw ) * std::cos( pitch ), std::sin( pitch ), -std::cos( yaw ) * std::cos( pitch ) };
            const float3 right = Normalized( Cross( forward, WORLD_Y_AXIS ) );
            const float3 up = Cross( right, forward );

            camera._viewMatrix = Camera::LookAt( eye, eye + forward, WORLD_Y_AXIS );
            camera._invViewMatrix = GetInverse( camera._viewMatrix );

            const float4 sphere = ShadowMap::CascadeSliceSphere( camera, nearFraction, farFraction );
            if ( sample == 0u )
            {
                referenceRadius = sphere.w;
            }
            REQUIRE( sphere.w == referenceRadius );

            for ( const F32 distance : { sliceNear, sliceFar } )
            {
                for ( const F32 x : { -1.f, 1.f } )
                {
                    for ( const F32 y : { -1.f, 1.f } )
                    {
                        const float3 corner = eye + forward * distance + right * (x * halfWidth * distance) + up * (y * halfHeight * distance);
                        CHECK( (corner - sphere.xyz).length() <= sphere.w + 0.05f );
                    }
                }
            }
        }

        // The far corners are the furthest from the centroid, and the result is rounded up to 1/16 m.
        const F32 expectedRadius = Sqrt<F32>( (SQUARED( halfWidth ) + SQUARED( halfHeight )) * SQUARED( sliceFar ) + SQUARED( halfDepth ) );
        CHECK( referenceRadius >= expectedRadius - 0.01f );
        CHECK( referenceRadius <= expectedRadius + 0.0625f + 0.01f );

        camera._projectionMatrix = Camera::Ortho( -50.f, 50.f, -30.f, 30.f, nearPlane, farPlane );
        camera._invProjectionMatrix = GetInverse( camera._projectionMatrix );
        camera._isOrthoCamera = true;
        const F32 orthoRadius = ShadowMap::CascadeSliceSphere( camera, nearFraction, farFraction ).w;
        const F32 expectedOrthoRadius = Sqrt<F32>( SQUARED( 50.f ) + SQUARED( 30.f ) + SQUARED( halfDepth ) );
        CHECK( orthoRadius >= expectedOrthoRadius - 0.01f );
        CHECK( orthoRadius <= expectedOrthoRadius + 0.0625f + 0.01f );
    }

    TEST_CASE("Cascade caster fitting only extends depth towards the light", "[lighting][shadows]")
    {
        const float3 lightDirection{0.f, -1.f, 0.f};
        const float3 center{10.f, 5.f, -20.f};
        constexpr F32 halfDepth = 50.f;
        constexpr F32 step = 10.f;

        const BoundingBox inside{float3{0.f, -40.f, -30.f}, float3{20.f, 40.f, -10.f}};
        CHECK(ShadowMap::CascadeCasterDepthExtension(inside, center, lightDirection, halfDepth, step) == 0.f);

        const BoundingBox wideButShallow{float3{-5000.f, -10.f, -5000.f}, float3{5000.f, 10.f, 5000.f}};
        CHECK(ShadowMap::CascadeCasterDepthExtension(wideButShallow, center, lightDirection, halfDepth, step) == 0.f);

        const BoundingBox belowSlice{float3{0.f, -500.f, -30.f}, float3{20.f, 0.f, -10.f}};
        CHECK(ShadowMap::CascadeCasterDepthExtension(belowSlice, center, lightDirection, halfDepth, step) == 0.f);

        const BoundingBox tall{float3{0.f, 0.f, -30.f}, float3{20.f, 72.f, -10.f}};
        CHECK(ShadowMap::CascadeCasterDepthExtension(tall, center, lightDirection, halfDepth, step) == Catch::Approx(20.f));

        const float3 slanted = Normalized(float3{1.f, -1.f, 0.f});
        const BoundingBox corner{float3{0.f, 150.f, -20.f}, float3{0.f, 150.f, -20.f}};
        const F32 reach = -Dot(corner.getCenter() - center, slanted);
        CHECK(ShadowMap::CascadeCasterDepthExtension(corner, center, slanted, halfDepth, step) == Catch::Approx(QuantiseUpToStep(reach - halfDepth, step)));
        CHECK(ShadowMap::CascadeCasterDepthExtension(tall, center, VECTOR3_ZERO, halfDepth, step) == 0.f);
    }

    TEST_CASE("Shadow range changes invalidate cached maps", "[lighting][shadows]")
    {
        ShadowRangeState state;
        CHECK(state.update(10.f));
        CHECK_FALSE(state.update(10.f));
        CHECK(state.update(20.f));
        CHECK_FALSE(state.update(20.f));
        CHECK(state.update(10.f));
    }

    TEST_CASE("Directional shadow settings invalidate cached maps", "[lighting][shadows]")
    {
        ShadowDirectionalSettingsState<4u> state;
        std::array<bool, 4> sceneFit{ true, true, true, true };
        CHECK(state.update(0.f, sceneFit, true));
        CHECK_FALSE(state.update(0.f, sceneFit, true));
        CHECK(state.update(5.f, sceneFit, true));
        CHECK_FALSE(state.update(5.f, sceneFit, true));
        sceneFit[2] = false;
        CHECK(state.update(5.f, sceneFit, true));
        CHECK_FALSE(state.update(5.f, sceneFit, true));
        sceneFit[2] = true;
        CHECK(state.update(5.f, sceneFit, true));
        CHECK(state.update(5.f, sceneFit, false));
        CHECK_FALSE(state.update(5.f, sceneFit, false));
        CHECK(state.update(5.f, sceneFit, true));
    }

    TEST_CASE("Spotlight angles remain ordered through edits and loading", "[lighting][spotlights]")
    {
        SpotConeAngles angles;
        angles._inner = 15.f;
        angles._outer = 35.f;

        angles.setInnerClamped(60.f);
        CHECK(angles._inner == 35.f);
        CHECK(angles._outer == 35.f);
        angles.setInnerClamped(15.f);
        angles.setOuterClamped(10.f);
        CHECK(angles._inner == 15.f);
        CHECK(angles._outer == 15.f);
        angles.setOuterClamped(35.f);

        angles.setInner(60.f);
        CHECK(angles._inner == 60.f);
        CHECK(angles._outer == 60.f);
        angles.setOuter(20.f);
        CHECK(angles._inner == 20.f);
        CHECK(angles._outer == 20.f);
        angles._inner = 35.f;
        angles._outer = 15.f;
        angles.normalize();
        CHECK(angles._inner == 15.f);
        CHECK(angles._outer == 35.f);
        angles.setOuter(180.f);
        angles.setInner(180.f);
        CHECK(angles._inner == 180.f);
        CHECK(angles._outer == 180.f);
        angles.setOuter(-5.f);
        CHECK(angles._inner == 0.f);
        CHECK(angles._outer == 0.f);
    }

    TEST_CASE("Spotlight bounds enclose the GPU attenuation sector", "[lighting][spotlights]")
    {
        constexpr float pi = 3.14159265358979323846f;
        constexpr float slant = 2.f;
        for (const float angle : { 0.f, 30.f, 45.f, 60.f, 89.f, 90.f, 120.f, 180.f })
        {
            const float radians = angle * pi / 180.f;
            const SpotBoundingSphere sphere = SpotConeBoundingSphere(slant, std::cos(radians));
            CHECK(std::isfinite(sphere._offset));
            CHECK(std::isfinite(sphere._radius));
            CHECK(sphere._radius >= 0.f);
            for (unsigned sample = 0u; sample <= 20u; ++sample)
            {
                const float theta = radians * to_F32(sample) / 20.f;
                for (const float distance : { 0.f, 1.f, slant })
                {
                    const float x = distance * std::sin(theta);
                    const float z = distance * std::cos(theta) - sphere._offset;
                    CHECK(std::sqrt(x * x + z * z) <= sphere._radius + 1e-5f * slant);
                }
            }
        }

        const SpotBoundingSphere wide = SpotConeBoundingSphere(2.f, std::cos(60.f * pi / 180.f));
        const float theta = 59.55f * pi / 180.f;
        const float x = 1.85f * std::sin(theta);
        const float z = 1.85f * std::cos(theta) - wide._offset;
        CHECK(std::sqrt(x * x + z * z) <= wide._radius);
    }
}
