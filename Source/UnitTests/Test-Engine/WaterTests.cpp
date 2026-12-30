// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "XMLTestHelpers.h"

#include "Core/Headers/Application.h"
#include "Core/Headers/PlatformContext.h"
#include "Environment/Water/Headers/Water.h"
#include "Scenes/Headers/SceneState.h"

#define SKY_SATURATE(X) WaterTestSaturate((X))
#include "../../../Assets/Shaders/glsl/common/skyTwilight.cmn"

#define WATER_SATURATE(X) WaterTestSaturate((X))
#define WATER_MIN(A, B) std::min((A), (B))
#define WATER_SMOOTHSTEP(LO, HI, X) WaterTestSmoothStep((LO), (HI), (X))
#include "../../../Assets/Shaders/glsl/common/waterComposite.cmn"

#define UNDERWATER_SMOOTHSTEP(EDGE0, EDGE1, X) WaterTestSmoothStep((EDGE0), (EDGE1), (X))
#define UNDERWATER_SATURATE(X) WaterTestSaturate((X))
#define UNDERWATER_MIN(A, B) std::min((A), (B))
#define UNDERWATER_MAX(A, B) std::max((A), (B))
#include "../../../Assets/Shaders/glsl/common/underwaterBlend.cmn"

#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace Divide
{
    namespace Attorney
    {
        class WaterPlaneTestAccess
        {
        public:
            // Mirrors the engine: WaterPlane::load registers the editor fields, then SceneNodeSceneGraph::postLoad runs finishPostLoad().
            static void PostLoad( WaterPlane& water, PlatformContext& context )
            {
                water.registerEditorFields( context );
                water.finishPostLoad();
            }

            static void NotifyEditorChange( WaterPlane& water )
            {
                water.onEditorChange( "Blur refractions" );
            }
        };
    }

    namespace
    {
        [[nodiscard]] F32 WaterTestSaturate( const F32 value ) noexcept
        {
            return std::clamp( value, 0.f, 1.f );
        }

        [[nodiscard]] F32 WaterTestSmoothStep( const F32 edge0, const F32 edge1, const F32 x ) noexcept
        {
            const F32 t = WaterTestSaturate( (x - edge0) / (edge1 - edge0) );
            return t * t * (3.f - 2.f * t);
        }

        struct UnderwaterBody
        {
            F32 _surfaceY{ 0.f };
            F32 _depth{ 0.f };
        };

        // Folds each body that covers the sample through UNDERWATER_ACCUMULATE_BODY; x is the blend, y the shallow factor.
        [[nodiscard]] float2 AccumulateUnderwater( const std::initializer_list<UnderwaterBody> bodies,
                                                   const F32 y,
                                                   const F32 shoreWidth = UNDERWATER_SHORELINE_WIDTH ) noexcept
        {
            F32 blendWeight = 0.f;
            F32 shallowFactor = 1.f;
            for ( const UnderwaterBody& body : bodies )
            {
                UNDERWATER_ACCUMULATE_BODY( blendWeight, shallowFactor, body._surfaceY, body._depth, y, shoreWidth, UNDERWATER_SHALLOW_FADE );
            }

            return float2{ WaterTestSaturate( blendWeight ), WaterTestSaturate( shallowFactor ) };
        }

        [[nodiscard]] WaterBodyData MakeTestWaterBody( const float3& positionW,
                                                       const F32 width,
                                                       const F32 depth,
                                                       const F32 length,
                                                       const F32 shorelineWidth = 0.f ) noexcept
        {
            WaterBodyData water{};
            water._positionW = float4{ positionW, 0.f };
            water._extents = float4{ width, depth, length, shorelineWidth };
            return water;
        }
    }

    TEST_CASE( "Water Fresnel conserves the planar reflection and refraction inputs", "[water][render_smoke]" )
    {
        const F32 normalIncidence = WATER_FRESNEL( 1.f );
        const F32 grazingIncidence = WATER_FRESNEL( 0.f );
        CHECK( normalIncidence == Catch::Approx( 0.02037f ).margin( 0.00001f ) );
        CHECK( grazingIncidence == Catch::Approx( 1.f ) );
        CHECK( WATER_COMPOSITE( 2.f, 4.f, 0.f ) == 2.f );
        CHECK( WATER_COMPOSITE( 2.f, 4.f, 1.f ) == 4.f );

        F32 previous = normalIncidence;
        for ( I32 i = 9; i >= 0; --i )
        {
            const F32 cosine = to_F32( i ) / 10.f;
            const F32 fresnel = WATER_FRESNEL( cosine );
            CHECK( fresnel >= previous );
            CHECK( fresnel <= 1.f );
            CHECK( WATER_COMPOSITE( 3.f, 3.f, fresnel ) == Catch::Approx( 3.f ) );
            previous = fresnel;
        }
    }

    TEST_CASE( "Water light and highlights dim continuously from daylight to moonlight", "[water][render_smoke]" )
    {
        const F32 noon = SKY_NIGHT_WEIGHT( 1.f );
        CHECK( WATER_DAYLIGHT( noon ) == 1.f );
        CHECK( WATER_MOONLIGHT( noon ) == 0.f );

        const F32 midnight = SKY_NIGHT_WEIGHT( -1.f );
        CHECK( WATER_DAYLIGHT( midnight ) == 0.f );
        CHECK( WATER_MOONLIGHT( midnight ) > 0.f );
        CHECK( WATER_MOONLIGHT( midnight ) < 0.1f );

        CHECK( WATER_HIGHLIGHT_WEIGHT( -0.08f, 1.f, 0.3f, 0.007f ) == 0.f );
        CHECK( WATER_HIGHLIGHT_WEIGHT( 0.08f, -1.f, 0.8f, 0.002f ) == 0.f );
        CHECK( WATER_HIGHLIGHT_WEIGHT( 1.f, 1.f, 1.f, 0.f ) == 1.f );
        CHECK( WATER_HIGHLIGHT_WEIGHT( -1.f, -1.f, 0.f, 0.01f ) == 0.01f );
    }

    TEST_CASE( "Water wave offsets vanish for flat normals or zero noise", "[water][render_smoke]" )
    {
        const float2 surfaceNormal{ 0.2f, 0.3f };
        const float2 waveNormal{ 0.6f, -0.1f };
        const float2 strength{ 0.2f, 0.1f };

        const float2 flatOffset = WATER_WAVE_OFFSET( surfaceNormal, surfaceNormal, strength );
        CHECK( flatOffset.x == 0.f );
        CHECK( flatOffset.y == 0.f );

        const float2 disabledOffset = WATER_WAVE_OFFSET( waveNormal, surfaceNormal, float2{ 0.f } );
        CHECK( disabledOffset.x == 0.f );
        CHECK( disabledOffset.y == 0.f );

        const float2 waveOffset = WATER_WAVE_OFFSET( waveNormal, surfaceNormal, strength );
        CHECK( waveOffset.x == Catch::Approx( 0.08f ) );
        CHECK( waveOffset.y == Catch::Approx( -0.04f ) );
    }

    TEST_CASE( "Water wave relief flattens towards the horizon and near the surface", "[water][render_smoke]" )
    {
        constexpr F32 scale = 0.5f;
        constexpr F32 highEye = 1.f;
        CHECK( WATER_WAVE_DEPTH( 0.f, 1.f, highEye ) == 0.f );
        CHECK( WATER_WAVE_DEPTH( scale, 1.f, highEye ) == Catch::Approx( WATER_WAVE_RELIEF * scale ) );
        CHECK( WATER_WAVE_DEPTH( scale, 1.f, 0.f ) == 0.f );
        CHECK( WATER_WAVE_DEPTH( scale, 0.f, highEye ) == 0.f );

        for ( const F32 facing : { 0.01f, 0.05f, 0.1f, 0.5f, 1.f } )
        {
            const F32 depth = WATER_WAVE_DEPTH( scale, facing, highEye );
            CHECK( depth / facing <= WATER_WAVE_MAX_SHIFT * 1.0001f );
        }

        CHECK( WATER_WAVE_FADE( 0.f ) == 1.f );
        CHECK( WATER_WAVE_FADE( 1.f ) == 0.f );

        // The march starts half its depth above the flat surface
        constexpr F32 lowEye = 0.001f;
        CHECK( 0.5f * WATER_WAVE_DEPTH( scale, 1.f, lowEye ) < lowEye );
    }

    TEST_CASE( "Water foam is solid at a contact and gone once the water is foam-width deep", "[water][render_smoke]" )
    {
        constexpr F32 foamWidth = 0.5f;
        CHECK( WATER_FOAM_EDGE( 0.f, foamWidth ) == 1.f );
        // Geometry the refraction keeps just above the surface is still a contact
        CHECK( WATER_FOAM_EDGE( -0.2f, foamWidth ) == 1.f );
        CHECK( WATER_FOAM_EDGE( foamWidth, foamWidth ) == 0.f );
        CHECK( WATER_FOAM_EDGE( 10.f, foamWidth ) == 0.f );
        CHECK( WATER_FOAM_EDGE( 0.f, 0.f ) == 0.f );

        F32 previous = 1.f;
        for ( I32 i = 1; i <= 10; ++i )
        {
            const F32 edge = WATER_FOAM_EDGE( foamWidth * to_F32( i ) / 10.f, foamWidth );
            CHECK( edge <= previous );
            previous = edge;
        }

        // A contact stays covered wherever the breakup noise is not at its lowest
        CHECK( WATER_FOAM( 1.f, WATER_FOAM_FEATHER, 0.7f ) == Catch::Approx( 0.7f ) );
        CHECK( WATER_FOAM( 1.f, 1.f, 0.7f ) == Catch::Approx( 0.7f ) );
        CHECK( WATER_FOAM( 0.f, 1.f, 1.f ) == 0.f );
        CHECK( WATER_FOAM( 1.f, 1.f, 0.f ) == 0.f );
        // Further out only the noise peaks keep foam
        CHECK( WATER_FOAM( 0.3f, 0.2f, 1.f ) == 0.f );
        CHECK( WATER_FOAM( 0.3f, 1.f, 1.f ) == Catch::Approx( 0.3f ) );
    }

    TEST_CASE( "Waves wash the shore foam in and out without a jump", "[water][render_smoke]" )
    {
        using std::abs;
        using std::max;

        constexpr I32 STEPS = 200;
        for ( I32 e = 0; e <= 20; ++e )
        {
            const F32 edge = to_F32( e ) / 20.f;
            CAPTURE( edge );

            // One wave ends exactly as the next begins, with the whole band covered
            CHECK( WATER_SWASH( edge, 0.f ) == Catch::Approx( edge ).margin( 1e-5f ) );
            CHECK( WATER_SWASH( edge, 1.f ) == Catch::Approx( edge ).margin( 1e-5f ) );

            F32 previous = WATER_SWASH( edge, 0.f );
            for ( I32 i = 1; i <= STEPS; ++i )
            {
                const F32 swash = WATER_SWASH( edge, to_F32( i ) / STEPS );
                CHECK( swash >= 0.f );
                CHECK( swash <= 1.f );
                CHECK( abs( swash - previous ) < 0.1f );
                previous = swash;
            }
        }

        // The contact always keeps its foam, and open water never gets any
        for ( I32 i = 0; i <= STEPS; ++i )
        {
            const F32 phase = to_F32( i ) / STEPS;
            CHECK( WATER_SWASH( 1.f, phase ) == 1.f );
            CHECK( WATER_SWASH( 0.f, phase ) == 0.f );
        }

        // Halfway through, the band has drawn back and the next line is on its way in
        CHECK( WATER_SWASH_BAND( 0.5f, 0.5f ) == 0.f );
        CHECK( WATER_SWASH_LINE( 0.5f, 0.5f ) == 1.f );
    }

    TEST_CASE( "Water refraction keeps the scene at the waterline on both sides of the surface", "[water][render_smoke]" )
    {
        const float3 surface{ 4.f, 10.f, -3.f };
        const quatf level{};
        const F32 margin = Config::Water::REFRACTION_CLIP_MARGIN;
        const auto atHeight = [&surface]( const F32 y ) noexcept
        {
            return float3{ surface.x, y, surface.z };
        };

        // Clip distances: points with a negative signed distance are clipped
        const Plane<F32> fromAbove = WaterPlane::RefractionClipPlane( surface, level, false, 0.f );
        CHECK( fromAbove.signedDistanceToPoint( atHeight( surface.y - 2.f ) ) > 0.f );
        CHECK( fromAbove.signedDistanceToPoint( atHeight( surface.y + margin * 0.9f ) ) > 0.f );
        CHECK( fromAbove.signedDistanceToPoint( atHeight( surface.y + margin * 1.1f ) ) < 0.f );

        const Plane<F32> fromBelow = WaterPlane::RefractionClipPlane( surface, level, true, 0.f );
        CHECK( fromBelow.signedDistanceToPoint( atHeight( surface.y + 2.f ) ) > 0.f );
        CHECK( fromBelow.signedDistanceToPoint( atHeight( surface.y - margin * 0.9f ) ) > 0.f );
        CHECK( fromBelow.signedDistanceToPoint( atHeight( surface.y - margin * 1.1f ) ) < 0.f );

        // The editor offset widens the kept side
        const Plane<F32> widened = WaterPlane::RefractionClipPlane( surface, level, false, 3.f );
        CHECK( widened.signedDistanceToPoint( atHeight( surface.y + margin + 2.9f ) ) > 0.f );
        CHECK( widened.signedDistanceToPoint( atHeight( surface.y + margin + 3.1f ) ) < 0.f );
    }

    TEST_CASE( "Water settings load from XML before graph insertion", "[water][scene_loading][render_smoke]" )
    {
        platformInitRunListener::PlatformInit();
        Application app;
        PlatformContext context{ app };
        ResourceDescriptor<WaterPlane> descriptor{ "water_serialization_test" };
        WaterPlane water{ descriptor };

        XML::Document input;
        UnitTests::PutXML( input.root(), "dimensions@width", 1024u );
        UnitTests::PutXML( input.root(), "WATER.Blur__refractions", false );
        UnitTests::PutXML( input.root(), "WATER.Blur__kernel__size", 7u );
        UnitTests::PutXML( input.root(), "WATER.Refraction__Plane__Offset", 2.f );
        UnitTests::PutXML( input.root(), "WATER.Fog__start__end__distances@x", 256.f );
        UnitTests::PutXML( input.root(), "WATER.Fog__start__end__distances@y", 1024.f );

        water.loadFromXML( input.root() );
        CHECK( water.getDimensions().width == 1024u );
        CHECK( water.blurRefractions() );

        Attorney::WaterPlaneTestAccess::PostLoad( water, context );
        CHECK_FALSE( water.blurRefractions() );
        CHECK( water.blurKernelSize() == 7u );
        CHECK( water.refrPlaneOffset() == 2.f );
        CHECK( water.fogStartEnd().x == 256.f );
        CHECK( water.fogStartEnd().y == 1024.f );

        Attorney::WaterPlaneTestAccess::NotifyEditorChange( water );
        CHECK( water.fogStartEnd().y == 1024.f );

        XML::Document saved;
        water.saveToXML( saved.root() );
        CHECK( UnitTests::GetXML<bool>( saved.root(), "WATER.Blur__refractions" ) == false );
        CHECK( UnitTests::GetXML<F32>( saved.root(), "WATER.Refraction__Plane__Offset" ) == 2.f );
        CHECK( UnitTests::GetXML<F32>( saved.root(), "WATER.Fog__start__end__distances@y" ) == 1024.f );
    }

    TEST_CASE( "Water shoreline width serializes and packs into WaterBodyData extents.w", "[water][scene_loading][render_smoke]" )
    {
        platformInitRunListener::PlatformInit();
        Application app;
        PlatformContext context{ app };
        ResourceDescriptor<WaterPlane> descriptor{ "water_shoreline_test" };
        WaterPlane water{ descriptor };
        Attorney::WaterPlaneTestAccess::PostLoad( water, context );

        CHECK( water.shorelineWidth() == Catch::Approx( 0.75f ) );

        XML::Document input;
        UnitTests::PutXML( input.root(), "WATER.Shoreline__width", 1.5f );
        water.loadFromXML( input.root() );
        CHECK( water.shorelineWidth() == Catch::Approx( 1.5f ) );

        XML::Document saved;
        water.saveToXML( saved.root() );
        CHECK( UnitTests::GetXML<F32>( saved.root(), "WATER.Shoreline__width" ) == Catch::Approx( 1.5f ) );
    }

    TEST_CASE( "The shore is wettest at the waterline", "[water][render_smoke]" )
    {
        CHECK( SHORE_WETNESS( 10.f, 9.f, 0.2f ) == 1.f );
        CHECK( SHORE_WETNESS( 10.f, 10.f, 0.2f ) == 1.f );
        CHECK( SHORE_WETNESS( 10.f, 10.2f, 0.2f ) == Catch::Approx( 0.f ).margin( 1e-5f ) );

        CHECK( SHORE_DARKENING( 10.f, 10.f, 0.2f ) == 1.f );
        CHECK( SHORE_DARKENING( 10.f, 10.f - SHORE_DARKENING_DEPTH, 0.2f ) == Catch::Approx( 0.f ).margin( 1e-5f ) );
        CHECK( SHORE_DARKENING( 10.f, 10.2f, 0.2f ) == Catch::Approx( 0.f ).margin( 1e-5f ) );
    }

    TEST_CASE( "A water plane keeps the height of its wet shore", "[water][scene_loading][render_smoke]" )
    {
        platformInitRunListener::PlatformInit();
        Application app;
        PlatformContext context{ app };
        ResourceDescriptor<WaterPlane> descriptor{ "water_wet_shore_test" };
        WaterPlane water{ descriptor };
        Attorney::WaterPlaneTestAccess::PostLoad( water, context );

        XML::Document input;
        UnitTests::PutXML( input.root(), "WATER.Wet__shore__height", 0.f );
        water.loadFromXML( input.root() );
        CHECK( water.wetShoreHeight() == 0.f );

        XML::Document saved;
        water.wetShoreHeight( 0.25f );
        water.saveToXML( saved.root() );
        CHECK( UnitTests::GetXML<F32>( saved.root(), "WATER.Wet__shore__height" ) == Catch::Approx( 0.25f ) );
    }

    TEST_CASE( "Water foam and wave settings serialize", "[water][scene_loading][render_smoke]" )
    {
        platformInitRunListener::PlatformInit();
        Application app;
        PlatformContext context{ app };
        ResourceDescriptor<WaterPlane> descriptor{ "water_foam_test" };
        WaterPlane water{ descriptor };
        Attorney::WaterPlaneTestAccess::PostLoad( water, context );

        XML::Document input;
        UnitTests::PutXML( input.root(), "WATER.Foam__width", 1.25f );
        UnitTests::PutXML( input.root(), "WATER.Foam__intensity", 0.f );
        UnitTests::PutXML( input.root(), "WATER.Wave__height", 1.5f );
        water.loadFromXML( input.root() );
        CHECK( water.foamWidth() == Catch::Approx( 1.25f ) );
        CHECK( water.foamIntensity() == 0.f );
        CHECK( water.waveHeightScale() == Catch::Approx( 1.5f ) );

        XML::Document saved;
        water.saveToXML( saved.root() );
        CHECK( UnitTests::GetXML<F32>( saved.root(), "WATER.Foam__width" ) == Catch::Approx( 1.25f ) );
        CHECK( UnitTests::GetXML<F32>( saved.root(), "WATER.Foam__intensity" ) == 0.f );
        CHECK( UnitTests::GetXML<F32>( saved.root(), "WATER.Wave__height" ) == Catch::Approx( 1.5f ) );
    }

    TEST_CASE( "Water fog distances remain ordered after loading and editing", "[water][scene_loading][render_smoke]" )
    {
        platformInitRunListener::PlatformInit();
        Application app;
        PlatformContext context{ app };
        ResourceDescriptor<WaterPlane> descriptor{ "water_fog_test" };
        WaterPlane water{ descriptor };
        Attorney::WaterPlaneTestAccess::PostLoad( water, context );

        XML::Document input;
        UnitTests::PutXML( input.root(), "WATER.Fog__start__end__distances@x", 20.f );
        UnitTests::PutXML( input.root(), "WATER.Fog__start__end__distances@y", 10.f );
        water.loadFromXML( input.root() );
        CHECK( water.fogStartEnd().x == 20.f );
        CHECK( water.fogStartEnd().y == Catch::Approx( 20.1f ) );

        water.fogStartEnd( float2{ 30.f, 30.f } );
        Attorney::WaterPlaneTestAccess::NotifyEditorChange( water );
        CHECK( water.fogStartEnd().y == Catch::Approx( 30.1f ) );
    }

    TEST_CASE( "PointInsideWater matches the water volume footprint and depth slab", "[water][render_smoke]" )
    {
        const WaterBodyData water = MakeTestWaterBody( float3{ 0.f, 0.f, 0.f }, 100.f, 50.f, 80.f );

        CHECK( PointInsideWater( water, float3{ 0.f, -1.f, 0.f } ) );
        CHECK( PointInsideWater( water, float3{ 40.f, -25.f, 30.f } ) );
        CHECK_FALSE( PointInsideWater( water, float3{ 0.f, 0.1f, 0.f } ) );   // above surface
        CHECK_FALSE( PointInsideWater( water, float3{ 0.f, -50.f, 0.f } ) );  // on / below bottom
        CHECK_FALSE( PointInsideWater( water, float3{ 60.f, -1.f, 0.f } ) );  // outside X footprint
        CHECK_FALSE( PointInsideWater( water, float3{ 0.f, -1.f, 50.f } ) );  // outside Z footprint

        WaterBodyData inactive{};
        CHECK_FALSE( PointInsideWater( inactive, float3{ 0.f, -1.f, 0.f } ) );
    }

    TEST_CASE( "Underwater blend covers the water volume and fades shallow to deep", "[water][render_smoke]" )
    {
        const UnderwaterBody water{ 0.f, 50.f };

        const float2 dry = AccumulateUnderwater( { water }, 2.f );
        CHECK( dry.x == Catch::Approx( 0.f ).margin( 0.001f ) );
        CHECK( dry.y == Catch::Approx( 1.f ).margin( 0.001f ) );

        CHECK( AccumulateUnderwater( { water }, -50.f ).x == Catch::Approx( 1.f ).margin( 0.001f ) );
        CHECK( AccumulateUnderwater( { water }, -50.f - UNDERWATER_SHORELINE_WIDTH * 0.5f ).x == Catch::Approx( 0.5f ).margin( 0.001f ) );
        CHECK( AccumulateUnderwater( { water }, -52.f ).x == Catch::Approx( 0.f ).margin( 0.001f ) );

        const float2 deep = AccumulateUnderwater( { water }, -UNDERWATER_SHALLOW_FADE );
        CHECK( deep.x == Catch::Approx( 1.f ).margin( 0.001f ) );
        CHECK( deep.y == Catch::Approx( 0.f ).margin( 0.001f ) );

        const float2 mid = AccumulateUnderwater( { water }, -10.f );
        CHECK( mid.x == Catch::Approx( 1.f ).margin( 0.001f ) );
        CHECK( mid.y == Catch::Approx( 0.5f ).margin( 0.001f ) );

        const float2 nearSurface = AccumulateUnderwater( { water }, -0.1f );
        CHECK( nearSurface.x == Catch::Approx( 1.f ).margin( 0.001f ) );
        CHECK( nearSurface.y == Catch::Approx( 0.995f ).margin( 0.01f ) );

        CHECK( AccumulateUnderwater( { water }, 0.f ).x == Catch::Approx( 1.f ).margin( 0.001f ) );
        CHECK( AccumulateUnderwater( { water }, UNDERWATER_SHORELINE_WIDTH ).x == Catch::Approx( 0.f ).margin( 0.001f ) );

        const float2 shoreline = AccumulateUnderwater( { water }, UNDERWATER_SHORELINE_WIDTH * 0.5f );
        CHECK( shoreline.x == Catch::Approx( 0.5f ).margin( 0.001f ) );
        CHECK( shoreline.y == Catch::Approx( 1.f ).margin( 0.001f ) );

        // Shallow fade is capped by body depth when the pool is shallower than UNDERWATER_SHALLOW_FADE.
        const float2 shallowBottom = AccumulateUnderwater( { UnderwaterBody{ 0.f, 5.f } }, -4.9f );
        CHECK( shallowBottom.x == Catch::Approx( 1.f ).margin( 0.001f ) );
        CHECK( shallowBottom.y == Catch::Approx( 1.f - 4.9f / 5.f ).margin( 0.01f ) );

        // A wider shore moves the mid-band.
        CHECK( AccumulateUnderwater( { water }, 0.75f, 1.5f ).x == Catch::Approx( 0.5f ).margin( 0.001f ) );
    }

    TEST_CASE( "Caustics stay under the waterline", "[water][render_smoke]" )
    {
        const auto reach = []( const F32 y ) noexcept { return UNDERWATER_CAUSTICS_REACH( 2.f, -3.f, y, UNDERWATER_SHORELINE_WIDTH ); };

        // The wet shoreline band above the surface gets none
        CHECK( reach( 2.f ) == 0.f );
        CHECK( reach( 2.f + UNDERWATER_SHORELINE_WIDTH * 0.25f ) == 0.f );

        CHECK( reach( 2.f - UNDERWATER_CAUSTICS_FADE_IN * 0.5f ) == Catch::Approx( 0.5f ).margin( 0.001f ) );
        CHECK( reach( 2.f - UNDERWATER_CAUSTICS_FADE_IN ) == Catch::Approx( 1.f ).margin( 0.001f ) );
        CHECK( reach( -3.f ) == Catch::Approx( 1.f ).margin( 0.001f ) );
        CHECK( reach( -3.f - UNDERWATER_SHORELINE_WIDTH ) == Catch::Approx( 0.f ).margin( 0.001f ) );
    }

    TEST_CASE( "Underwater blend fades out below the water bottom without a seam", "[water][render_smoke]" )
    {
        // Default WaterPlane dimensions give a 1 m deep body.
        const UnderwaterBody water{ 0.f, 1.f };

        CHECK( AccumulateUnderwater( { water }, -0.9f ).x == Catch::Approx( 1.f ).margin( 0.001f ) );

        const float2 underBottom = AccumulateUnderwater( { water }, -1.25f );
        CHECK( underBottom.x > 0.f );
        CHECK( underBottom.x < 1.f );

        CHECK( AccumulateUnderwater( { water }, -1.f - UNDERWATER_SHORELINE_WIDTH ).x == Catch::Approx( 0.f ).margin( 0.001f ) );

        // Smoothstep's steepest slope is 1.5 / width, which bounds the change per sample.
        constexpr F32 step = 0.05f;
        constexpr F32 maxStepChange = 1.5f * step / UNDERWATER_SHORELINE_WIDTH + 0.001f;
        F32 previous = AccumulateUnderwater( { water }, -0.8f ).x;
        for ( I32 i = 1; i <= 44; ++i )
        {
            const F32 blend = AccumulateUnderwater( { water }, -0.8f - to_F32( i ) * step ).x;
            CHECK( blend <= previous + 0.0001f );
            CHECK( previous - blend <= maxStepChange );
            previous = blend;
        }
    }

    TEST_CASE( "Underwater blend stays continuous where water bodies of different depth overlap", "[water][render_smoke]" )
    {
        const UnderwaterBody lake{ 0.f, 50.f };
        const UnderwaterBody shelf{ 0.f, 1.f };

        // Inside the shelf's bottom fade band the shelf barely contributes, so the lake's shallow factor dominates.
        const float2 inShelfFade = AccumulateUnderwater( { lake, shelf }, -1.70f );
        CHECK( inShelfFade.x == Catch::Approx( 1.f ).margin( 0.001f ) );
        CHECK( inShelfFade.y == Catch::Approx( 1.f - 1.70f / UNDERWATER_SHALLOW_FADE ).margin( 0.02f ) );

        constexpr F32 step = 0.01f;
        F32 previous = AccumulateUnderwater( { lake, shelf }, -0.5f ).y;
        for ( I32 i = 1; i <= 200; ++i )
        {
            const F32 shallow = AccumulateUnderwater( { lake, shelf }, -0.5f - to_F32( i ) * step ).y;
            CHECK( std::abs( shallow - previous ) <= 0.05f );
            previous = shallow;
        }
    }
}
