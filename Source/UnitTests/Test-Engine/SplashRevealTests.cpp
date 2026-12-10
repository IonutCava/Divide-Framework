// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "EngineConfig.h"
#include "GUI/Headers/GUISplash.h"

namespace Divide
{
    TEST_CASE( "Splash viewport preserves aspect and centres the image", "[splash][viewport]" )
    {
        // Exact fit fills the whole drawable area.
        const Rect<I32> exact = ComputeSplashViewport( vec2<U16>( 400u, 300u ), vec2<U16>( 400u, 300u ) );
        CHECK( exact.x == 0 );
        CHECK( exact.y == 0 );
        CHECK( exact.z == 400 );
        CHECK( exact.w == 300 );

        // A wider drawable letterboxes: the image keeps its height and is centred horizontally.
        const Rect<I32> letterbox = ComputeSplashViewport( vec2<U16>( 400u, 300u ), vec2<U16>( 800u, 300u ) );
        CHECK( letterbox.x == 200 );
        CHECK( letterbox.y == 0 );
        CHECK( letterbox.z == 400 );
        CHECK( letterbox.w == 300 );

        // A taller drawable pillarboxes: the image keeps its width and is centred vertically.
        const Rect<I32> pillarbox = ComputeSplashViewport( vec2<U16>( 400u, 300u ), vec2<U16>( 400u, 600u ) );
        CHECK( pillarbox.x == 0 );
        CHECK( pillarbox.y == 150 );
        CHECK( pillarbox.z == 400 );
        CHECK( pillarbox.w == 300 );

        // A proportional upscale keeps the aspect ratio exactly.
        const Rect<I32> upscaled = ComputeSplashViewport( vec2<U16>( 400u, 300u ), vec2<U16>( 800u, 600u ) );
        CHECK( upscaled.x == 0 );
        CHECK( upscaled.y == 0 );
        CHECK( upscaled.z == 800 );
        CHECK( upscaled.w == 600 );

        // The fitted rect always stays inside the drawable area.
        const Rect<I32> wide = ComputeSplashViewport( vec2<U16>( 400u, 300u ), vec2<U16>( 1920u, 1080u ) );
        CHECK( wide.x >= 0 );
        CHECK( wide.y >= 0 );
        CHECK( wide.x + wide.z <= 1920 );
        CHECK( wide.y + wide.w <= 1080 );
    }

    TEST_CASE( "Splash viewport handles degenerate sizes", "[splash][viewport]" )
    {
        // A zero-sized image falls back to the full drawable area.
        const Rect<I32> zeroImage = ComputeSplashViewport( vec2<U16>( 0u, 0u ), vec2<U16>( 800u, 600u ) );
        CHECK( zeroImage.x == 0 );
        CHECK( zeroImage.y == 0 );
        CHECK( zeroImage.z == 800 );
        CHECK( zeroImage.w == 600 );

        // A zero-sized drawable yields a zero-sized viewport.
        const Rect<I32> zeroDrawable = ComputeSplashViewport( vec2<U16>( 400u, 300u ), vec2<U16>( 0u, 0u ) );
        CHECK( zeroDrawable.z == 0 );
        CHECK( zeroDrawable.w == 0 );
    }

    TEST_CASE( "Splash scene presentation requires a settled size and a real scene draw", "[splash][reveal]" )
    {
        constexpr U8 stable = Config::Startup::SPLASH_REVEAL_STABLE_FRAMES;
        REQUIRE( stable > 0u );

        // Below the stability threshold, the scene frame is not selected for presentation.
        CHECK_FALSE( Config::Startup::ShouldPresentSceneFrame( stable - 1u, true ) );

        // A settled size without a scene draw still presents the splash.
        CHECK_FALSE( Config::Startup::ShouldPresentSceneFrame( stable, false ) );

        // Both conditions select a scene frame, but the splash remains until it is presented.
        CHECK( Config::Startup::ShouldPresentSceneFrame( stable, true ) );
        CHECK( Config::Startup::ShouldPresentSceneFrame( stable + 1u, true ) );

        CHECK_FALSE( Config::Startup::ShouldCompleteSplashHandoff( false, true, true ) );
        CHECK_FALSE( Config::Startup::ShouldCompleteSplashHandoff( true, false, true ) );
        CHECK_FALSE( Config::Startup::ShouldCompleteSplashHandoff( true, true, false ) );
        CHECK( Config::Startup::ShouldCompleteSplashHandoff( true, true, true ) );
    }

    TEST_CASE( "Splash pulse follows a raised cosine bounded by the amplitude", "[splash][pulse]" )
    {
        constexpr U32 periodMS = 2000u;
        constexpr U64 periodUS = 2000000u;
        constexpr F32 amplitude = 0.25f;

        CHECK( SplashPulseMultiplier( 0u, periodMS, amplitude, true ) == Catch::Approx( 1.f ) );
        CHECK( SplashPulseMultiplier( periodUS / 2u, periodMS, amplitude, true ) == Catch::Approx( 1.f - amplitude ) );
        CHECK( SplashPulseMultiplier( periodUS, periodMS, amplitude, true ) == Catch::Approx( 1.f ) );
        CHECK( SplashPulseMultiplier( 7u * periodUS + periodUS / 2u, periodMS, amplitude, true ) == Catch::Approx( 1.f - amplitude ) );

        for ( U64 t = 0u; t < 3u * periodUS; t += 12345u )
        {
            const F32 value = SplashPulseMultiplier( t, periodMS, amplitude, true );
            CHECK( value <= 1.f );
            CHECK( value >= 1.f - amplitude - 1e-5f );
        }

        CHECK( SplashPulseMultiplier( periodUS / 2u, 0u, amplitude, true ) == 1.f );
        CHECK( SplashPulseMultiplier( periodUS / 2u, periodMS, 0.f, true ) == 1.f );
        CHECK( SplashPulseMultiplier( periodUS / 2u, periodMS, 5.f, true ) == Catch::Approx( 0.f ) );

        // An encoded (non-sRGB) screen scales sRGB values, so the multiplier is raised to 1/2.2 to match the linear depth
        CHECK( SplashPulseMultiplier( periodUS / 2u, periodMS, amplitude, false ) == Catch::Approx( std::pow( 1.f - amplitude, 1.f / 2.2f ) ) );
        CHECK( SplashPulseMultiplier( 0u, periodMS, amplitude, false ) == Catch::Approx( 1.f ) );
        CHECK( SplashPulseMultiplier( periodUS / 2u, 0u, amplitude, false ) == 1.f );
        CHECK( SplashPulseMultiplier( periodUS / 2u, periodMS, 0.f, false ) == 1.f );

        CHECK( Config::Startup::SPLASH_PULSE_AMPLITUDE >= 0.f );
        CHECK( Config::Startup::SPLASH_PULSE_AMPLITUDE <= 0.5f );
        CHECK( ( Config::Startup::SPLASH_PULSE_PERIOD_MS == 0u || Config::Startup::SPLASH_PULSE_PERIOD_MS >= 1000u ) );
    }
} // namespace Divide
