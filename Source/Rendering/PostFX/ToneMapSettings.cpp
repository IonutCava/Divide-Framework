// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/ToneMapSettings.h"
#include "Core/Headers/Configuration.h"
#include "Utility/Headers/XMLNode.h"
#include "Utility/Headers/Localization.h"

namespace Divide
{
    namespace
    {
        [[nodiscard]] std::optional<ToneMapFunction> ParseFunction( const std::string_view name ) noexcept
        {
            for ( U8 i = 0u; i < to_base( ToneMapFunction::COUNT ); ++i )
            {
                if ( name == Names::toneMapFunctions[i] )
                {
                    return static_cast<ToneMapFunction>( i );
                }
            }
            return std::nullopt;
        }

        [[nodiscard]] F32 Sanitise( const F32 value, const F32 min, const F32 max, const F32 fallback ) noexcept
        {
            return std::isfinite( value ) ? std::clamp( value, min, max ) : fallback;
        }

        [[nodiscard]] FColour3 Sanitise( const FColour3& value, const F32 min, const F32 max, const FColour3& fallback ) noexcept
        {
            return { Sanitise( value.r, min, max, fallback.r ),
                     Sanitise( value.g, min, max, fallback.g ),
                     Sanitise( value.b, min, max, fallback.b ) };
        }

        [[nodiscard]] std::optional<F32> ReadFinite( const XML::Node& node ) noexcept
        {
            const std::optional<F32> value = node.tryValue<F32>();
            return value && std::isfinite( *value ) ? value : std::nullopt;
        }

        [[nodiscard]] std::optional<FColour3> ReadFiniteColour( const XML::Node& node ) noexcept
        {
            const std::optional<F32> red   = node.tryAttribute<F32>( "r" );
            const std::optional<F32> green = node.tryAttribute<F32>( "g" );
            const std::optional<F32> blue  = node.tryAttribute<F32>( "b" );
            if ( !red || !green || !blue || !std::isfinite( *red ) || !std::isfinite( *green ) || !std::isfinite( *blue ) )
            {
                return std::nullopt;
            }
            return FColour3{ *red, *green, *blue };
        }

        void WriteColour( const XML::Node& node, const FColour3& colour )
        {
            node.setAttribute( "r", colour.r );
            node.setAttribute( "g", colour.g );
            node.setAttribute( "b", colour.b );
        }

        /// Reads the grading fields that are present and valid. Returns false when a present field is invalid.
        [[nodiscard]] bool LoadSceneColourGrading( const XML::Node& grading, SceneColourGrading& gradingOut )
        {
            bool isValid = true;
            const auto read = [&grading, &isValid]( const char* name, auto& fieldOut, const auto reader )
            {
                if ( const XML::Node node = grading.child( name ) )
                {
                    fieldOut = reader( node );
                    isValid  = isValid && fieldOut.has_value();
                }
            };
            read( "lift",           gradingOut._lift,           ReadFiniteColour );
            read( "gamma",          gradingOut._gamma,          ReadFiniteColour );
            read( "gain",           gradingOut._gain,           ReadFiniteColour );
            read( "temperature",    gradingOut._temperature,    ReadFinite );
            read( "tint",           gradingOut._tint,           ReadFinite );
            read( "exposureOffset", gradingOut._exposureOffset, ReadFinite );
            read( "contrast",       gradingOut._contrast,       ReadFinite );
            read( "saturation",     gradingOut._saturation,     ReadFinite );
            read( "vibrance",       gradingOut._vibrance,       ReadFinite );
            return isValid;
        }

        void SaveSceneColourGrading( const XML::Node& toneMap, const char* name, const SceneColourGrading& grading )
        {
            if ( grading == SceneColourGrading{} )
            {
                return;
            }

            const XML::Node node = toneMap.ensureChild( name );
            const auto writeColour = [&node]( const char* name, const std::optional<FColour3>& field )
            {
                if ( field )
                {
                    WriteColour( node.ensureChild( name ), *field );
                }
            };
            const auto writeValue = [&node]( const char* name, const std::optional<F32>& field )
            {
                if ( field )
                {
                    node.ensureChild( name ).setValue( *field );
                }
            };
            writeColour( "lift",          grading._lift );
            writeColour( "gamma",         grading._gamma );
            writeColour( "gain",          grading._gain );
            writeValue( "temperature",    grading._temperature );
            writeValue( "tint",           grading._tint );
            writeValue( "exposureOffset", grading._exposureOffset );
            writeValue( "contrast",       grading._contrast );
            writeValue( "saturation",     grading._saturation );
            writeValue( "vibrance",       grading._vibrance );
        }

        [[nodiscard]] ColourGrading ResolveGrading( const Configuration& config, const SceneColourGrading& scene ) noexcept
        {
            const auto& global = config.rendering.postFX.toneMap.grading;
            const ColourGrading identity{};
            ColourGrading grading{};
            using namespace Config::ColourGrading;
            grading._lift           = Sanitise( scene._lift.value_or( global.lift ), MIN_LIFT, MAX_LIFT, identity._lift );
            grading._gamma          = Sanitise( scene._gamma.value_or( global.gamma ), MIN_GAMMA, MAX_GAMMA, identity._gamma );
            grading._gain           = Sanitise( scene._gain.value_or( global.gain ), MIN_GAIN, MAX_GAIN, identity._gain );
            grading._temperature    = Sanitise( scene._temperature.value_or( global.temperature ), -MAX_WHITE_BALANCE, MAX_WHITE_BALANCE, identity._temperature );
            grading._tint           = Sanitise( scene._tint.value_or( global.tint ), -MAX_WHITE_BALANCE, MAX_WHITE_BALANCE, identity._tint );
            grading._exposureOffset = Sanitise( scene._exposureOffset.value_or( global.exposureOffset ), -MAX_EXPOSURE_OFFSET, MAX_EXPOSURE_OFFSET, identity._exposureOffset );
            grading._contrast       = Sanitise( scene._contrast.value_or( global.contrast ), MIN_CONTRAST, MAX_CONTRAST, identity._contrast );
            grading._saturation     = Sanitise( scene._saturation.value_or( global.saturation ), 0.f, MAX_SATURATION, identity._saturation );
            grading._vibrance       = Sanitise( scene._vibrance.value_or( global.vibrance ), -MAX_VIBRANCE, MAX_VIBRANCE, identity._vibrance );
            return grading;
        }

        [[nodiscard]] ColourGrading ResolveGrading( const Configuration& config, const SceneToneMapSettings& scene, const F32 darkness ) noexcept
        {
            const ColourGrading day = ResolveGrading( config, scene._grading );
            if ( darkness <= 0.f || scene._nightGrading == SceneColourGrading{} )
            {
                return day;
            }

            SceneColourGrading nightFields = scene._grading;
            const auto replace = [&nightFields, &scene]( const auto field )
            {
                if ( ( scene._nightGrading.*field ).has_value() )
                {
                    nightFields.*field = scene._nightGrading.*field;
                }
            };
            replace( &SceneColourGrading::_lift );
            replace( &SceneColourGrading::_gamma );
            replace( &SceneColourGrading::_gain );
            replace( &SceneColourGrading::_temperature );
            replace( &SceneColourGrading::_tint );
            replace( &SceneColourGrading::_exposureOffset );
            replace( &SceneColourGrading::_contrast );
            replace( &SceneColourGrading::_saturation );
            replace( &SceneColourGrading::_vibrance );
            const ColourGrading night = ResolveGrading( config, nightFields );

            const F32 weight = std::min( darkness, 1.f );
            ColourGrading blended{};
            const auto blend = [&blended, &day, &night, weight]( const auto field ) { blended.*field = Lerp( day.*field, night.*field, weight ); };
            blend( &ColourGrading::_lift );
            blend( &ColourGrading::_gamma );
            blend( &ColourGrading::_gain );
            blend( &ColourGrading::_temperature );
            blend( &ColourGrading::_tint );
            blend( &ColourGrading::_exposureOffset );
            blend( &ColourGrading::_contrast );
            blend( &ColourGrading::_saturation );
            blend( &ColourGrading::_vibrance );
            return blended;
        }

        /// Linear sRGB to the cone response space white balance scales in, and back (CAT02 on a D65 white).
        constexpr F32 RGB_TO_LMS[3][3] = { {  0.390472502f,  0.549904370f,  0.008901594f },
                                           {  0.070925862f,  0.963107387f,  0.001358093f },
                                           {  0.023142678f,  0.128012211f,  0.936051944f } };
        constexpr F32 LMS_TO_RGB[3][3] = { {  2.858311096f, -1.628707960f, -0.024818697f },
                                           { -0.210434776f,  1.158414934f,  0.000320463f },
                                           { -0.041889504f, -0.118154333f,  1.068886565f } };
        // Keep in step with GRADE_LUMINANCE_WEIGHTS in toneMap.glsl.
        constexpr F32 LUMINANCE_WEIGHTS[3] = { 0.2126729f, 0.7151522f, 0.0721750f };

        /// Cone response gains that make a white of the given temperature and tint neutral.
        [[nodiscard]] float3 WhiteBalanceGains( const F32 temperature, const F32 tint ) noexcept
        {
            // Chromaticity of the white to neutralise: along the daylight locus for temperature, across it for tint.
            const F32 x = 0.31271f - temperature * ( temperature < 0.f ? 0.1f : 0.05f );
            const F32 y = 2.87f * x - 3.f * x * x - 0.27509507f + tint * 0.05f;
            const float3 white{ x / y, 1.f, ( 1.f - x - y ) / y };

            // The CAT02 matrix, taking CIE XYZ to cone responses.
            const float3 whiteLMS{  0.7328f * white.x + 0.4296f * white.y - 0.1624f * white.z,
                                   -0.7036f * white.x + 1.6975f * white.y + 0.0061f * white.z,
                                    0.0030f * white.x + 0.0136f * white.y + 0.9834f * white.z };
            const float3 neutralLMS{ 0.949278467f, 1.035391341f, 1.087206833f };
            return neutralLMS / whiteLMS;
        }
    }

    ToneMapParams ResolveToneMap( const Configuration& config, const SceneToneMapSettings& scene, const F32 darkness ) noexcept
    {
        const auto& global = config.rendering.postFX.toneMap;
        const ToneMapFunction function = scene._function ? *scene._function
            : ParseFunction( global.mappingFunction.c_str() ).value_or( ToneMapFunction::NONE );
        using namespace Config::ColourGrading;
        const F32 dayLimit = Sanitise( scene._minLogLuminance.value_or( global.minLogLuminance ), LOWEST_MIN_LOG_LUMINANCE, HIGHEST_MIN_LOG_LUMINANCE, global.minLogLuminance );
        return {
            ResolveGrading( config, scene, darkness ),
            scene._manualExposureFactor.value_or( global.manualExposureFactor ),
            std::min( Lerp( dayLimit, global.minLogLuminance, CLAMPED_01( darkness ) ), global.maxLogLuminance - LEAST_LOG_LUMINANCE_RANGE ),
            function,
            function != ToneMapFunction::NONE && scene._adaptive.value_or( global.adaptive )
        };
    }

    SceneToneMapSettings LoadSceneToneMapSettings( const XML::Node& sceneTree )
    {
        SceneToneMapSettings settings;
        const XML::Node toneMap = sceneTree.child( "postFX" ).child( "toneMap" );
        if ( !toneMap )
        {
            return settings;
        }

        const XML::Node function = toneMap.child( "mappingFunction" );
        const XML::Node manual = toneMap.child( "manualExposureFactor" );
        const XML::Node minLogLuminance = toneMap.child( "minLogLuminance" );
        const XML::Node adaptive = toneMap.child( "adaptive" );
        const std::string_view name = function.text();
        const size_t first = name.find_first_not_of( " \t\r\n" );
        if ( first != std::string_view::npos )
        {
            const size_t last = name.find_last_not_of( " \t\r\n" );
            settings._function = ParseFunction( name.substr( first, last - first + 1u ) );
        }
        settings._manualExposureFactor = manual.tryValue<F32>();
        settings._minLogLuminance = minLogLuminance ? ReadFinite( minLogLuminance ) : std::nullopt;
        settings._adaptive = adaptive.tryValue<bool>();
        if ( settings._manualExposureFactor && ( !std::isfinite( *settings._manualExposureFactor ) || *settings._manualExposureFactor <= 0.f ) )
        {
            settings._manualExposureFactor.reset();
        }
        const bool isDayGradingValid = LoadSceneColourGrading( toneMap.child( "grading" ), settings._grading );
        const bool isNightGradingValid = LoadSceneColourGrading( toneMap.child( "nightGrading" ), settings._nightGrading );
        const bool isGradingValid = isDayGradingValid && isNightGradingValid;
        if ( ( function && !settings._function ) || ( manual && !settings._manualExposureFactor ) || ( adaptive && !settings._adaptive ) ||
             ( minLogLuminance && !settings._minLogLuminance ) || !isGradingValid )
        {
            Console::warnfn( LOCALE_STR( "WARN_POSTFX_INVALID_SCENE_POSTFX_TONEMAP_FIELDS_WILL" ) );
        }
        return settings;
    }

    void SaveSceneToneMapSettings( const XML::Node& sceneTree, const SceneToneMapSettings& settings )
    {
        const XML::Node postFX = sceneTree.child( "postFX" );
        if ( const XML::Node previous = postFX.child( "toneMap" ) )
        {
            postFX.removeChild( previous );
            if ( !postFX.firstChild() && settings == SceneToneMapSettings{} )
            {
                sceneTree.removeChild( postFX );
            }
        }
        if ( settings == SceneToneMapSettings{} )
        {
            return;
        }

        const XML::Node toneMap = sceneTree.ensureChild( "postFX" ).ensureChild( "toneMap" );
        if ( settings._function )
        {
            toneMap.ensureChild( "mappingFunction" ).setText( Names::toneMapFunctions[to_base( *settings._function )] );
        }
        if ( settings._manualExposureFactor )
        {
            toneMap.ensureChild( "manualExposureFactor" ).setValue( *settings._manualExposureFactor );
        }
        if ( settings._minLogLuminance )
        {
            toneMap.ensureChild( "minLogLuminance" ).setValue( *settings._minLogLuminance );
        }
        if ( settings._adaptive.has_value() )
        {
            toneMap.ensureChild( "adaptive" ).setValue( *settings._adaptive );
        }
        SaveSceneColourGrading( toneMap, "grading", settings._grading );
        SaveSceneColourGrading( toneMap, "nightGrading", settings._nightGrading );
    }

    bool IsIdentity( const ColourGrading& grading ) noexcept
    {
        return grading == ColourGrading{};
    }

    ColourGradingShaderData ComputeColourGradingShaderData( const ColourGrading& grading ) noexcept
    {
        const ColourGrading identity{};
        ColourGradingShaderData data{};
        data._hasSceneGrade   = grading._temperature != identity._temperature || grading._tint != identity._tint ||
                                grading._exposureOffset != identity._exposureOffset || grading._contrast != identity._contrast ||
                                grading._saturation != identity._saturation || grading._vibrance != identity._vibrance;
        data._hasDisplayGrade = grading._lift != identity._lift || grading._gamma != identity._gamma || grading._gain != identity._gain;
        data._lift            = grading._lift;
        data._inverseGamma    = FColour3{ 1.f } / grading._gamma;
        data._gain            = grading._gain;
        data._contrast        = grading._contrast;
        data._vibrance        = grading._vibrance;
        if ( !data._hasSceneGrade )
        {
            return data;
        }

        // balanced = LMS_TO_RGB * diag( gains ) * RGB_TO_LMS * colour, scaled by the exposure offset.
        const float3 gains = WhiteBalanceGains( grading._temperature, grading._tint ) * std::exp2( grading._exposureOffset );
        float3 balance[3]{};
        for ( size_t row = 0u; row < 3u; ++row )
        {
            for ( size_t column = 0u; column < 3u; ++column )
            {
                balance[row][column] = LMS_TO_RGB[row][0] * gains.x * RGB_TO_LMS[0][column] +
                                       LMS_TO_RGB[row][1] * gains.y * RGB_TO_LMS[1][column] +
                                       LMS_TO_RGB[row][2] * gains.z * RGB_TO_LMS[2][column];
            }
        }

        // Saturation blends every channel with the luminance of the balanced colour, which is linear as well.
        const float3 luminanceRow = balance[0] * LUMINANCE_WEIGHTS[0] +
                                    balance[1] * LUMINANCE_WEIGHTS[1] +
                                    balance[2] * LUMINANCE_WEIGHTS[2];
        for ( size_t row = 0u; row < 3u; ++row )
        {
            data._sceneMatrix[row] = Lerp( luminanceRow, balance[row], grading._saturation );
        }
        return data;
    }
}
