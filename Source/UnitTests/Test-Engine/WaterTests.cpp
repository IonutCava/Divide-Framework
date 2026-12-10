// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "XMLTestHelpers.h"

#include "Core/Headers/Application.h"
#include "Core/Headers/PlatformContext.h"
#include "Environment/Water/Headers/Water.h"
#include "Scenes/Headers/SceneState.h"
#include "../../../assets/shaders/glsl/common/waterComposite.cmn"

#define UNDERWATER_SMOOTHSTEP(EDGE0, EDGE1, X) WaterTestSmoothStep((EDGE0), (EDGE1), (X))
#define UNDERWATER_SATURATE(X) WaterTestSaturate((X))
#define UNDERWATER_MIN(A, B) std::min((A), (B))
#define UNDERWATER_MAX(A, B) std::max((A), (B))
#include "../../../assets/shaders/glsl/common/underwaterBlend.cmn"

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

        [[nodiscard]] bool IsWithinWaterFootprintCPU( const WaterBodyData& water, const float3& vertexW ) noexcept
        {
            const float4& extents = water._extents;
            const float4& position = water._positionW;
            return extents.x > 0.f && extents.y > 0.f && extents.z > 0.f &&
                   std::abs( vertexW.x - position.x ) <= extents.x * 0.5f &&
                   std::abs( vertexW.z - position.z ) <= extents.z * 0.5f;
        }

        // GetWaterDetails (waterData.cmn) with the same per-body macro; only the footprint test is mirrored here.
        [[nodiscard]] float2 GetWaterDetailsCPU( const std::initializer_list<WaterBodyData> waterBodies,
                                                 const float3& vertexW,
                                                 const F32 defaultShoreWidth = UNDERWATER_SHORELINE_WIDTH,
                                                 const F32 shallowFade = UNDERWATER_SHALLOW_FADE ) noexcept
        {
            F32 blendWeight = 0.f;
            F32 shallowFactor = 1.f;
            for ( const WaterBodyData& water : waterBodies )
            {
                if ( IsWithinWaterFootprintCPU( water, vertexW ) )
                {
                    const F32 shoreWidth = water._extents.w > 0.f ? water._extents.w : defaultShoreWidth;
                    UNDERWATER_ACCUMULATE_BODY( blendWeight, shallowFactor, water._positionW.y, water._extents.y, vertexW.y, shoreWidth, shallowFade );
                }
            }

            return float2{ WaterTestSaturate( blendWeight ), WaterTestSaturate( shallowFactor ) };
        }

        [[nodiscard]] float2 GetWaterDetailsCPU( const WaterBodyData& water,
                                                 const float3& vertexW,
                                                 const F32 defaultShoreWidth = UNDERWATER_SHORELINE_WIDTH,
                                                 const F32 shallowFade = UNDERWATER_SHALLOW_FADE ) noexcept
        {
            return GetWaterDetailsCPU( { water }, vertexW, defaultShoreWidth, shallowFade );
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

    TEST_CASE( "GetWaterDetailsCPU clamps to the water volume and fades shallow to deep", "[water][render_smoke]" )
    {
        const WaterBodyData water = MakeTestWaterBody( float3{ 0.f, 0.f, 0.f }, 100.f, 50.f, 80.f );

        const float2 dry = GetWaterDetailsCPU( water, float3{ 0.f, 2.f, 0.f } );
        CHECK( dry.x == Catch::Approx( 0.f ).margin( 0.001f ) );
        CHECK( dry.y == Catch::Approx( 1.f ).margin( 0.001f ) );

        const float2 atBottom = GetWaterDetailsCPU( water, float3{ 0.f, -50.f, 0.f } );
        CHECK( atBottom.x == Catch::Approx( 1.f ).margin( 0.001f ) );

        const float2 belowBottomBand = GetWaterDetailsCPU( water, float3{ 0.f, -50.f - UNDERWATER_SHORELINE_WIDTH * 0.5f, 0.f } );
        CHECK( belowBottomBand.x == Catch::Approx( 0.5f ).margin( 0.001f ) );

        const float2 belowBottom = GetWaterDetailsCPU( water, float3{ 0.f, -52.f, 0.f } );
        CHECK( belowBottom.x == Catch::Approx( 0.f ).margin( 0.001f ) );

        const float2 deep = GetWaterDetailsCPU( water, float3{ 0.f, -UNDERWATER_SHALLOW_FADE, 0.f } );
        CHECK( deep.x == Catch::Approx( 1.f ).margin( 0.001f ) );
        CHECK( deep.y == Catch::Approx( 0.f ).margin( 0.001f ) );

        const float2 mid = GetWaterDetailsCPU( water, float3{ 0.f, -10.f, 0.f } );
        CHECK( mid.x == Catch::Approx( 1.f ).margin( 0.001f ) );
        CHECK( mid.y == Catch::Approx( 0.5f ).margin( 0.001f ) );

        const float2 nearSurface = GetWaterDetailsCPU( water, float3{ 0.f, -0.1f, 0.f } );
        CHECK( nearSurface.x == Catch::Approx( 1.f ).margin( 0.001f ) );
        CHECK( nearSurface.y == Catch::Approx( 0.995f ).margin( 0.01f ) );

        CHECK( GetWaterDetailsCPU( water, float3{ 0.f, 0.f, 0.f } ).x == Catch::Approx( 1.f ).margin( 0.001f ) );
        CHECK( GetWaterDetailsCPU( water, float3{ 0.f, UNDERWATER_SHORELINE_WIDTH, 0.f } ).x == Catch::Approx( 0.f ).margin( 0.001f ) );

        const float2 shoreline = GetWaterDetailsCPU( water, float3{ 0.f, UNDERWATER_SHORELINE_WIDTH * 0.5f, 0.f } );
        CHECK( shoreline.x == Catch::Approx( 0.5f ).margin( 0.001f ) );
        CHECK( shoreline.y == Catch::Approx( 1.f ).margin( 0.001f ) );

        // Shallow fade is capped by body depth when the pool is shallower than UNDERWATER_SHALLOW_FADE.
        const WaterBodyData shallowPool = MakeTestWaterBody( float3{ 0.f, 0.f, 0.f }, 40.f, 5.f, 40.f );
        const float2 shallowBottom = GetWaterDetailsCPU( shallowPool, float3{ 0.f, -4.9f, 0.f } );
        CHECK( shallowBottom.x == Catch::Approx( 1.f ).margin( 0.001f ) );
        CHECK( shallowBottom.y == Catch::Approx( 1.f - 4.9f / 5.f ).margin( 0.01f ) );

        // Per-body extents.w overrides the default shore width; a wider shore moves the mid-band.
        const WaterBodyData wideShore = MakeTestWaterBody( float3{ 0.f, 0.f, 0.f }, 100.f, 50.f, 80.f, 1.5f );
        const float2 wideMid = GetWaterDetailsCPU( wideShore, float3{ 0.f, 0.75f, 0.f } );
        CHECK( wideMid.x == Catch::Approx( 0.5f ).margin( 0.001f ) );
        CHECK( GetWaterDetailsCPU( water, float3{ 0.f, 0.75f, 0.f }, 1.5f ).x == Catch::Approx( 0.5f ).margin( 0.001f ) );
    }

    TEST_CASE( "GetWaterDetailsCPU fades out below the water bottom without a seam", "[water][render_smoke]" )
    {
        // Default WaterPlane dimensions give a 1 m deep body.
        const WaterBodyData water = MakeTestWaterBody( float3{ 0.f, 0.f, 0.f }, 100.f, 1.f, 100.f );

        CHECK( GetWaterDetailsCPU( water, float3{ 0.f, -0.9f, 0.f } ).x == Catch::Approx( 1.f ).margin( 0.001f ) );

        const float2 underBottom = GetWaterDetailsCPU( water, float3{ 0.f, -1.25f, 0.f } );
        CHECK( underBottom.x > 0.f );
        CHECK( underBottom.x < 1.f );

        CHECK( GetWaterDetailsCPU( water, float3{ 0.f, -1.f - UNDERWATER_SHORELINE_WIDTH, 0.f } ).x == Catch::Approx( 0.f ).margin( 0.001f ) );

        // Smoothstep's steepest slope is 1.5 / width, which bounds the change per sample.
        constexpr F32 step = 0.05f;
        constexpr F32 maxStepChange = 1.5f * step / UNDERWATER_SHORELINE_WIDTH + 0.001f;
        F32 previous = GetWaterDetailsCPU( water, float3{ 0.f, -0.8f, 0.f } ).x;
        for ( I32 i = 1; i <= 44; ++i )
        {
            const F32 blend = GetWaterDetailsCPU( water, float3{ 0.f, -0.8f - to_F32( i ) * step, 0.f } ).x;
            CHECK( blend <= previous + 0.0001f );
            CHECK( previous - blend <= maxStepChange );
            previous = blend;
        }
    }

    TEST_CASE( "GetWaterDetailsCPU stays continuous where water bodies of different depth overlap", "[water][render_smoke]" )
    {
        const WaterBodyData lake = MakeTestWaterBody( float3{ 0.f, 0.f, 0.f }, 100.f, 50.f, 100.f );
        const WaterBodyData shelf = MakeTestWaterBody( float3{ 10.f, 0.f, 0.f }, 40.f, 1.f, 40.f );
        const std::initializer_list<WaterBodyData> bodies{ lake, shelf };

        // Inside the shelf's bottom fade band the shelf barely contributes, so the lake's shallow factor dominates.
        const float2 inShelfFade = GetWaterDetailsCPU( bodies, float3{ 0.f, -1.70f, 0.f } );
        CHECK( inShelfFade.x == Catch::Approx( 1.f ).margin( 0.001f ) );
        CHECK( inShelfFade.y == Catch::Approx( 1.f - 1.70f / UNDERWATER_SHALLOW_FADE ).margin( 0.02f ) );

        constexpr F32 step = 0.01f;
        F32 previous = GetWaterDetailsCPU( bodies, float3{ 0.f, -0.5f, 0.f } ).y;
        for ( I32 i = 1; i <= 200; ++i )
        {
            const F32 shallow = GetWaterDetailsCPU( bodies, float3{ 0.f, -0.5f - to_F32( i ) * step, 0.f } ).y;
            CHECK( std::abs( shallow - previous ) <= 0.05f );
            previous = shallow;
        }
    }
}
