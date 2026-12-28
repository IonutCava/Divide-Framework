// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Platform/Video/Shaders/Headers/WarmupRevealGate.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "Rendering/PostFX/CustomOperators/Headers/BokehBlur.h"
#include "Rendering/PostFX/Headers/ViewEffects.h"
#include "Scenes/Headers/SceneState.h"
#include "../../../Assets/Shaders/glsl/common/bokehLens.cmn"

namespace Divide
{
    namespace
    {
        /// What a pixel shows after a fade
        [[nodiscard]] FColour3 Faded( const FColour3& pixel, const ScreenFade& fade )
        {
            return pixel * (1.f - fade._strength) + fade._colour * fade._strength;
        }

        [[nodiscard]] F32 LensRadius( const F32 focalLengthMM, const F32 aperture, const F32 depth, const F32 focus )
        {
            using std::abs, std::max;
            const BokehLens lens = LensFrom( focalLengthMM, aperture );
            return BOKEH_LENS_RADIUS( lens._blur, lens._focalLength, depth, focus );
        }
    }

    TEST_CASE( "A view without effects of its own keeps the shared settings", "[post-fx][view-effects]" )
    {
        const ResolvedViewEffects off = ResolveViewEffects( {}, {}, {} );
        CHECK( off._depthOfField == 0.f );
        CHECK( off._motionBlur == 0.f );
        CHECK( off._noise == 0.f );
        CHECK( off._vignette == 0.f );
        CHECK( off._underwater == 0.f );

        const SharedViewEffects shared{ true, true, true, true, true };
        const ResolvedViewEffects on = ResolveViewEffects( shared, {}, {} );
        CHECK( on._depthOfField == 1.f );
        CHECK( on._motionBlur == 1.f );
        CHECK( on._noise == 1.f );
        CHECK( on._vignette == 1.f );
        CHECK( on._underwater == 1.f );
        CHECK_FALSE( on._focus.has_value() );
        CHECK_FALSE( on._lens.has_value() );
    }

    TEST_CASE( "A view can fade in an effect the others do not use and turn off one they do", "[post-fx][view-effects]" )
    {
        const SharedViewEffects shared{ ._motionBlur = true };
        ViewEffects view{};
        view._vignette   = 0.25f;
        view._motionBlur = 0.f;

        const ResolvedViewEffects resolved = ResolveViewEffects( shared, {}, view );
        CHECK( resolved._vignette == 0.25f );
        CHECK( resolved._motionBlur == 0.f );
        CHECK( resolved._noise == 0.f );

        const ResolvedViewEffects other = ResolveViewEffects( shared, {}, {} );
        CHECK( other._vignette == 0.f );
        CHECK( other._motionBlur == 1.f );
    }

    TEST_CASE( "A view's vignette colour applies only while the view sets the vignette", "[post-fx][view-effects]" )
    {
        const SharedViewEffects shared{ ._vignette = true };
        ViewEffects view{};
        view._vignetteColour = { 1.f, 0.f, 0.f };
        CHECK( ResolveViewEffects( shared, {}, view )._vignetteColour == VECTOR3_ZERO );

        view._vignette = 0.5f;
        CHECK( ResolveViewEffects( shared, {}, view )._vignetteColour == view._vignetteColour );
    }

    TEST_CASE( "Effect strengths outside 0 to 1 are clamped and NaN turns the effect off", "[post-fx][view-effects]" )
    {
        ViewEffects view{};
        view._noise      = 7.f;
        view._vignette   = -1.f;
        view._underwater = std::numeric_limits<F32>::quiet_NaN();

        const ResolvedViewEffects resolved = ResolveViewEffects( { ._underwater = true }, {}, view );
        CHECK( resolved._noise == 1.f );
        CHECK( resolved._vignette == 0.f );
        CHECK( resolved._underwater == 0.f );
    }

    TEST_CASE( "Camera effects sit between the shared settings and the view's own", "[post-fx][view-effects]" )
    {
        const CameraViewEffects camera{ ._lens = float2{ 5.f, 2.8f }, ._isUnderwater = true };

        const ResolvedViewEffects fromCamera = ResolveViewEffects( {}, camera, {} );
        REQUIRE( fromCamera._lens.has_value() );
        CHECK( fromCamera._lens->x == 5.f );
        CHECK( fromCamera._lens->y == 2.8f );
        CHECK( fromCamera._depthOfField == 1.f );
        CHECK( fromCamera._underwater == 1.f );

        ViewEffects view{};
        view._underwater = 0.f;
        CHECK( ResolveViewEffects( {}, camera, view )._underwater == 0.f );
    }

    TEST_CASE( "A camera track's lens wins over the view's focus only while it plays", "[post-fx][view-effects]" )
    {
        ViewEffects view{};
        view._depthOfField = ViewDepthOfField{ ._strength = 0.5f, ._focalDepth = 40.f };

        const ResolvedViewEffects playing = ResolveViewEffects( {}, { ._lens = float2{ 5.f, 2.8f } }, view );
        CHECK( playing._lens.has_value() );
        CHECK_FALSE( playing._focus.has_value() );
        CHECK( playing._depthOfField == 1.f );

        const ResolvedViewEffects ended = ResolveViewEffects( { ._depthOfField = true }, {}, view );
        CHECK_FALSE( ended._lens.has_value() );
        REQUIRE( ended._focus.has_value() );
        CHECK( ended._focus->_focalDepth == 40.f );
        CHECK( ended._depthOfField == 0.5f );
    }

    TEST_CASE( "The look of a blur comes from whoever sets the focus", "[post-fx][view-effects][bokeh]" )
    {
        constexpr DepthOfFieldBlur round{ ._type = DepthOfFieldBlurType::BOKEH };
        constexpr DepthOfFieldBlur bladed{ ._blades = 6u, ._type = DepthOfFieldBlurType::BOKEH };

        ViewEffects view{};
        view._depthOfField = ViewDepthOfField{ ._blur = bladed };
        CHECK( ResolveViewEffects( {}, {}, view )._blur == bladed );
        CHECK( ResolveViewEffects( {}, { ._blur = round, ._lens = float2{ 5.f, 2.8f } }, view )._blur == round );

        // Unset leaves the choice to the shared settings
        CHECK_FALSE( ResolveViewEffects( {}, { ._lens = float2{ 5.f, 2.8f } }, view )._blur.has_value() );
        CHECK_FALSE( ResolveViewEffects( { ._depthOfField = true }, {}, {} )._blur.has_value() );
    }

    TEST_CASE( "Blur types keep their names and unknown names are standard", "[post-fx][bokeh]" )
    {
        for ( U8 i = 0u; i < to_base( DepthOfFieldBlurType::COUNT ); ++i )
        {
            const auto type = static_cast<DepthOfFieldBlurType>( i );
            CHECK( TypeUtil::StringToDepthOfFieldBlurType( TypeUtil::DepthOfFieldBlurTypeToString( type ) ) == type );
        }
        CHECK( TypeUtil::StringToDepthOfFieldBlurType( "" ) == DepthOfFieldBlurType::STANDARD );
        CHECK( TypeUtil::StringToDepthOfFieldBlurType( "ROUND" ) == DepthOfFieldBlurType::STANDARD );
    }

    TEST_CASE( "A bokeh disc covers a bounded number of texels at every resolution", "[post-fx][bokeh]" )
    {
        CHECK( BokehTexelSize( 0.f ) == 2u );
        for ( const F32 viewHeight : { 360.f, 720.f, 1080.f, 1440.f, 2160.f, 4320.f } )
        {
            CAPTURE( viewHeight );
            const F32 radius = ViewDepthOfField::MAX_RADIUS * viewHeight;
            CHECK( radius / BokehTexelSize( radius ) <= 8.f );
        }
    }

    TEST_CASE( "Bokeh follows the lens equation", "[post-fx][bokeh]" )
    {
        // 50 mm at f/2, focused at 5.05 m: a far point covers 50 * 50 / (2 * 5000) = 0.25 mm of a 24 mm high image
        CHECK( LensRadius( 50.f, 2.f, 1e6f, 5.05f ) == Catch::Approx( 0.25f * 0.5f / 24.f ) );
        CHECK( LensRadius( 50.f, 4.f, 20.f, 5.f ) == Catch::Approx( LensRadius( 50.f, 2.f, 20.f, 5.f ) * 0.5f ) );
        // A close shot: 50 * 50 / 8 * 10 / (110 * 50) = 0.568 mm
        CHECK( LensRadius( 50.f, 8.f, 0.11f, 0.1f ) * 1080.f == Catch::Approx( 12.784f ).epsilon( 0.001f ) );
        CHECK( LensRadius( 50.f, 8.f, 0.1f, 0.1f ) == 0.f );
        CHECK( LensRadius( 0.f, 8.f, 10.f, 1.f ) == 0.f );
        for ( const F32 focus : { 0.f, 0.02f, 0.05f } )
        {
            CAPTURE( focus );
            CHECK( std::isfinite( LensRadius( 50.f, 1.4f, 10.f, focus ) ) );
            CHECK( LensRadius( 50.f, 1.4f, 10.f, focus ) >= LensRadius( 50.f, 1.4f, 10.f, 0.06f ) );
        }
        // The largest depth that the linear depth pass writes
        CHECK( LensRadius( 50.f, 2.f, 65504.f, 65504.f ) == 0.f );
        CHECK( LensRadius( 50.f, 2.f, 10.f, 65504.f ) == Catch::Approx( 0.125f * 0.5f / 24.f ).epsilon( 0.001f ) );
        CHECK( FocalLengthMM( Angle::DEGREES_F{ 90.f } ) == Catch::Approx( 12.f ) );
        CHECK( FocalLengthMM( Angle::DEGREES_F{ 20.f } ) > FocalLengthMM( Angle::DEGREES_F{ 60.f } ) );
    }

    TEST_CASE( "An aperture that is not a known stop is the widest one", "[post-fx][camera]" )
    {
        CHECK( TypeUtil::StringToAperture( "f/8" ) == 8.f );
        CHECK( TypeUtil::StringToAperture( "f/32" ) == 32.f );
        for ( const char* name : { "f/3", "NONE", "" } )
        {
            CAPTURE( name );
            CHECK( TypeUtil::StringToAperture( name ) == 1.4f );
        }
    }

    TEST_CASE( "A window fade covers a view's own fade", "[post-fx][view-effects]" )
    {
        const ScreenFade red{ { 1.f, 0.f, 0.f }, 0.5f };
        const ScreenFade black{ { 0.f, 0.f, 0.f }, 0.75f };

        const ScreenFade none = CombineFades( {}, {} );
        CHECK( none._strength == 0.f );

        const ScreenFade windowOnly = CombineFades( {}, black );
        CHECK( windowOnly._strength == 0.75f );

        const ScreenFade viewOnly = CombineFades( red, {} );
        CHECK( viewOnly._strength == 0.5f );
        CHECK( viewOnly._colour == red._colour );

        const FColour3 pixel{ 0.2f, 0.6f, 0.9f };
        const FColour3 expected = Faded( Faded( pixel, red ), black );
        const FColour3 combined = Faded( pixel, CombineFades( red, black ) );
        for ( U8 i = 0u; i < 3u; ++i )
        {
            CHECK( combined[i] == Catch::Approx( expected[i] ) );
        }

        const ScreenFade hidden = CombineFades( red, { { 0.f, 0.f, 0.f }, 1.f } );
        CHECK( hidden._strength == 1.f );
        CHECK( hidden._colour == FColour3{ 0.f, 0.f, 0.f } );
    }

    TEST_CASE( "Resetting a player clears that player's view effects only", "[post-fx][view-effects]" )
    {
        std::array<SceneStatePerPlayer, 2u> players;
        ViewEffects view{};
        view._noise        = 1.f;
        view._fadeStrength = 0.5f;
        view._depthOfField = ViewDepthOfField{};
        players[0].viewEffects( view );
        CHECK( players[1].viewEffects() == ViewEffects{} );

        players[1].viewEffects( view );
        players[0].resetAll();
        CHECK( players[0].viewEffects() == ViewEffects{} );
        CHECK( players[1].viewEffects() == view );
    }

    TEST_CASE( "Every reveal warms up motion blur with and without depth of field", "[post-fx][view-effects][warmup]" )
    {
        const bool isOn      = GENERATE( false, true );
        const U64 firstFrame = GENERATE( 0u, 1u );
        CAPTURE( isOn, firstFrame );

        Warmup::RevealGate gate;
        gate.arm( 0u );
        bool drawnWith = false, drawnWithout = false, runs = false;
        for ( U64 frame = firstFrame; gate.armed(); ++frame )
        {
            runs = RunsDepthOfFieldBehindSplash( isOn, frame, gate.quietFrames() );
            ( runs ? drawnWith : drawnWithout ) = true;
            DIVIDE_UNUSED( gate.endFrame( true, false, 1u, Config::Startup::SPLASH_REVEAL_SETTLE_FRAMES, U64_MAX ) );
        }
        CHECK( drawnWith );
        CHECK( drawnWithout );
        CHECK( ( runs || !isOn ) );
    }

} //namespace Divide
