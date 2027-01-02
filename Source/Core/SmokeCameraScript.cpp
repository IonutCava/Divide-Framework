// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/SmokeCameraScript.h"
#include "Headers/RenderSmokeTest.h"

#include "Rendering/Camera/Headers/Camera.h"
#include "Rendering/Camera/Headers/CameraAnimator.h"

namespace Divide::RenderSmokeTest
{
    namespace
    {
        constexpr std::string_view ORBIT_SCRIPT = "orbit";

        struct ScriptState
        {
            CameraScript _script{};
            CameraTrack_ptr _track{};
            U64 _durationUS{ 0u };
            CameraPlaybackID _playback{ INVALID_CAMERA_PLAYBACK };
            U32 _startPresents{ 0u };
            bool _started{ false };
            bool _ended{ false };
        };

        ScriptState& ScriptRuntime() noexcept
        {
            static ScriptState state{};
            return state;
        }

        class LineTokens
        {
          public:
            explicit LineTokens( const std::string_view line ) noexcept
                : _line( line )
            {
            }

            [[nodiscard]] bool next( std::string_view& tokenOut ) noexcept
            {
                while ( _position < _line.size() && IsSpace( _line[_position] ) )
                {
                    ++_position;
                }
                if ( _position >= _line.size() )
                {
                    return false;
                }

                const size_t start = _position;
                while ( _position < _line.size() && !IsSpace( _line[_position] ) )
                {
                    ++_position;
                }
                tokenOut = _line.substr( start, _position - start );
                return true;
            }

          private:
            [[nodiscard]] static bool IsSpace( const char character ) noexcept
            {
                return character == ' ' || character == '\t';
            }

            std::string_view _line;
            size_t _position{ 0u };
        };

        [[nodiscard]] bool ParseNumbers( LineTokens& tokens, const std::span<F32> valuesOut ) noexcept
        {
            for ( F32& value : valuesOut )
            {
                std::string_view token;
                if ( !tokens.next( token ) || !ParseDecimal( token, value ) )
                {
                    return false;
                }
            }
            return true;
        }

        [[nodiscard]] bool ParseVector( LineTokens& tokens, float3& valueOut ) noexcept
        {
            std::array<F32, 3> values{};
            if ( !ParseNumbers( tokens, values ) )
            {
                return false;
            }
            valueOut.set( values[0], values[1], values[2] );
            return true;
        }

        [[nodiscard]] bool ParseYawPitchRoll( LineTokens& tokens, vec3<Angle::DEGREES_F>& eulerOut ) noexcept
        {
            std::array<F32, 3> values{};
            if ( !ParseNumbers( tokens, values ) )
            {
                return false;
            }
            eulerOut.yaw = values[0];
            eulerOut.pitch = values[1];
            eulerOut.roll = values[2];
            return true;
        }

        [[nodiscard]] bool ParseKeyItems( LineTokens& tokens, CameraScriptKey& keyOut, std::string& errorOut )
        {
            bool hasEase = false;
            bool hasRoll = false;
            std::string_view item;
            while ( tokens.next( item ) )
            {
                if ( item == "start" )
                {
                    if ( keyOut._rotation != CameraScriptRotation::NONE || keyOut._hasEye )
                    {
                        errorOut = "'start' cannot be combined with eye or another rotation";
                        return false;
                    }
                    keyOut._rotation = CameraScriptRotation::START;
                }
                else if ( item == "eye" )
                {
                    if ( keyOut._hasEye || keyOut._rotation == CameraScriptRotation::START )
                    {
                        errorOut = "'eye' appears twice or is combined with 'start'";
                        return false;
                    }
                    if ( !ParseVector( tokens, keyOut._eye ) )
                    {
                        errorOut = "'eye' expects three finite numbers";
                        return false;
                    }
                    keyOut._hasEye = true;
                }
                else if ( item == "ypr" || item == "spin" )
                {
                    if ( keyOut._rotation != CameraScriptRotation::NONE )
                    {
                        errorOut = "a key line can only set one rotation";
                        return false;
                    }
                    if ( !ParseYawPitchRoll( tokens, keyOut._euler ) )
                    {
                        errorOut = "'ypr' and 'spin' expect yaw, pitch and roll in degrees";
                        return false;
                    }
                    keyOut._rotation = item == "ypr" ? CameraScriptRotation::EULER : CameraScriptRotation::SPIN;
                }
                else if ( item == "look" )
                {
                    if ( keyOut._rotation != CameraScriptRotation::NONE )
                    {
                        errorOut = "a key line can only set one rotation";
                        return false;
                    }
                    if ( !ParseVector( tokens, keyOut._target ) )
                    {
                        errorOut = "'look' expects three finite numbers";
                        return false;
                    }
                    keyOut._rotation = CameraScriptRotation::LOOK_AT;
                }
                else if ( item == "roll" )
                {
                    F32 roll = 0.f;
                    if ( hasRoll || keyOut._rotation != CameraScriptRotation::LOOK_AT )
                    {
                        errorOut = "'roll' must follow 'look' and appear once";
                        return false;
                    }
                    std::string_view token;
                    if ( !tokens.next( token ) || !ParseDecimal( token, roll ) )
                    {
                        errorOut = "'roll' expects a finite number of degrees";
                        return false;
                    }
                    keyOut._euler.roll = roll;
                    hasRoll = true;
                }
                else if ( item == "fov" )
                {
                    F32 fov = 0.f;
                    std::string_view token;
                    if ( keyOut._hasFoV || !tokens.next( token ) || !ParseDecimal( token, fov ) || fov <= 0.f || fov >= 180.f )
                    {
                        errorOut = "'fov' appears twice or is not between 0 and 180 degrees";
                        return false;
                    }
                    keyOut._fov = fov;
                    keyOut._hasFoV = true;
                }
                else if ( item == "ease" )
                {
                    std::string_view name;
                    if ( hasEase || !tokens.next( name ) )
                    {
                        errorOut = "'ease' appears twice or has no curve name";
                        return false;
                    }
                    const EaseType type = TypeUtil::StringToEaseType( name );
                    if ( type == EaseType::COUNT || type == EaseType::CUBIC_BEZIER )
                    {
                        errorOut = "unknown ease curve '" + std::string{ name } + "'";
                        return false;
                    }
                    keyOut._ease._type = type;
                    hasEase = true;
                }
                else
                {
                    errorOut = "unknown key item '" + std::string{ item } + "'";
                    return false;
                }
            }

            if ( keyOut._rotation == CameraScriptRotation::NONE && !keyOut._hasEye && !keyOut._hasFoV )
            {
                errorOut = "a key line needs start, eye, ypr, spin, look or fov";
                return false;
            }
            return true;
        }

        [[nodiscard]] float3 ToWorld( const CameraScript& script, const CameraPose& startPose, const float3& forward,
                                      const float3& right, const float3& position ) noexcept
        {
            if ( script._frame == CameraScriptFrame::WORLD )
            {
                return position;
            }
            return startPose._eye + right * position.x + WORLD_Y_AXIS * position.y + forward * position.z;
        }
    }

    bool ParseDecimal( const std::string_view token, F32& valueOut ) noexcept
    {
        // Floating-point std::from_chars is missing from Apple libc++ and strtof depends on the C locale
        constexpr size_t MAX_SIGNIFICANT_DIGITS = 19u;
        // Far beyond any F32, and above the digit count a camera track file can hold, so clamping never changes a result
        constexpr I32 MAX_EXPONENT_MAGNITUDE = 1'000'000;
        // Decimals below FLT_MAX plus half an ulp still round to FLT_MAX
        constexpr D64 F32_ROUNDING_LIMIT = 0x1.ffffffp+127;

        size_t position = 0u;
        const bool negative = position < token.size() && token[position] == '-';
        if ( negative )
        {
            ++position;
        }

        U64 mantissa = 0u;
        size_t significantDigits = 0u;
        I32 decimalExponent = 0;
        size_t digitCount = 0u;
        bool fraction = false;
        for ( ; position < token.size(); ++position )
        {
            const char character = token[position];
            if ( character == '.' )
            {
                if ( fraction )
                {
                    return false;
                }
                fraction = true;
                continue;
            }
            if ( character < '0' || character > '9' )
            {
                break;
            }

            ++digitCount;
            if ( mantissa == 0u && character == '0' )
            {
                if ( fraction )
                {
                    --decimalExponent;
                }
                continue;
            }
            if ( significantDigits < MAX_SIGNIFICANT_DIGITS )
            {
                mantissa = mantissa * 10u + to_U64( character - '0' );
                ++significantDigits;
                if ( fraction )
                {
                    --decimalExponent;
                }
            }
            else if ( !fraction )
            {
                ++decimalExponent;
            }
        }
        if ( digitCount == 0u )
        {
            return false;
        }

        if ( position < token.size() && ( token[position] == 'e' || token[position] == 'E' ) )
        {
            ++position;
            const bool negativeExponent = position < token.size() && token[position] == '-';
            if ( position < token.size() && ( token[position] == '-' || token[position] == '+' ) )
            {
                ++position;
            }
            I32 exponent = 0;
            size_t exponentDigits = 0u;
            for ( ; position < token.size() && token[position] >= '0' && token[position] <= '9'; ++position )
            {
                exponent = std::min( exponent * 10 + ( token[position] - '0' ), MAX_EXPONENT_MAGNITUDE );
                ++exponentDigits;
            }
            if ( exponentDigits == 0u )
            {
                return false;
            }
            decimalExponent += negativeExponent ? -exponent : exponent;
        }
        if ( position != token.size() )
        {
            return false;
        }

        D64 value = to_D64( mantissa );
        if ( mantissa != 0u && decimalExponent != 0 )
        {
            value *= std::pow( 10.0, to_D64( std::clamp( decimalExponent, -MAX_EXPONENT_MAGNITUDE, MAX_EXPONENT_MAGNITUDE ) ) );
        }
        if ( !std::isfinite( value ) || value >= F32_ROUNDING_LIMIT )
        {
            return false;
        }

        const F32 magnitude = value >= to_D64( std::numeric_limits<F32>::max() ) ? std::numeric_limits<F32>::max() : to_F32( value );
        if ( mantissa != 0u && magnitude == 0.f )
        {
            return false;
        }

        valueOut = negative ? -magnitude : magnitude;
        return true;
    }

    bool ParseCameraScript( const std::string_view text, CameraScript& scriptOut, std::string& errorOut )
    {
        if ( text.size() > Config::SmokeCapture::MAX_CAMERA_SCRIPT_BYTES )
        {
            errorOut = "the file is larger than " + std::to_string( Config::SmokeCapture::MAX_CAMERA_SCRIPT_BYTES ) + " bytes";
            return false;
        }

        CameraScript script{};
        bool hasHeader = false;
        bool hasFrame = false;
        bool hasPath = false;
        F32 previousTime = 0.f;
        size_t lineNumber = 0u;
        const auto fail = [&errorOut, &lineNumber]( const std::string& message )
        {
            errorOut = "line " + std::to_string( lineNumber ) + ": " + message;
            return false;
        };

        for ( size_t offset = 0u; offset < text.size(); )
        {
            size_t lineEnd = text.find( '\n', offset );
            if ( lineEnd == std::string_view::npos )
            {
                lineEnd = text.size();
            }
            std::string_view line = text.substr( offset, lineEnd - offset );
            offset = lineEnd + 1u;
            ++lineNumber;

            if ( const size_t comment = line.find( '#' ); comment != std::string_view::npos )
            {
                line = line.substr( 0u, comment );
            }
            if ( !line.empty() && line.back() == '\r' )
            {
                line.remove_suffix( 1u );
            }

            LineTokens tokens{ line };
            std::string_view keyword;
            if ( !tokens.next( keyword ) )
            {
                continue;
            }

            std::string_view value;
            if ( !hasHeader )
            {
                if ( keyword != "camtrack" || !tokens.next( value ) || value != "1" || tokens.next( value ) )
                {
                    return fail( "expected the 'camtrack 1' header" );
                }
                hasHeader = true;
            }
            else if ( keyword == "frame" )
            {
                if ( hasFrame || !script._keys.empty() )
                {
                    return fail( "'frame' must appear once, before the first key" );
                }
                if ( !tokens.next( value ) || ( value != "world" && value != "start" ) || tokens.next( value ) )
                {
                    return fail( "'frame' expects world or start" );
                }
                script._frame = value == "start" ? CameraScriptFrame::START : CameraScriptFrame::WORLD;
                hasFrame = true;
            }
            else if ( keyword == "path" )
            {
                if ( hasPath || !script._keys.empty() )
                {
                    return fail( "'path' must appear once, before the first key" );
                }
                const CameraPath path = tokens.next( value ) ? TypeUtil::StringToCameraPath( value ) : CameraPath::COUNT;
                if ( path == CameraPath::COUNT || tokens.next( value ) )
                {
                    return fail( "'path' expects LINEAR or CATMULL_ROM" );
                }
                script._path = path;
                hasPath = true;
            }
            else if ( keyword == "key" )
            {
                if ( script._keys.size() >= Config::SmokeCapture::MAX_CAMERA_SCRIPT_KEYS )
                {
                    return fail( "more than " + std::to_string( Config::SmokeCapture::MAX_CAMERA_SCRIPT_KEYS ) + " keys" );
                }

                CameraScriptKey key{};
                if ( !tokens.next( value ) || !ParseDecimal( value, key._time ) || key._time < 0.f || key._time > CameraTrack::MAX_KEY_TIME )
                {
                    return fail( "'key' expects a time in seconds between 0 and CameraTrack::MAX_KEY_TIME" );
                }
                if ( key._time < previousTime )
                {
                    return fail( "key times must not decrease" );
                }

                std::string itemError;
                if ( !ParseKeyItems( tokens, key, itemError ) )
                {
                    return fail( itemError );
                }
                previousTime = key._time;
                script._keys.push_back( key );
            }
            else
            {
                return fail( "unknown keyword '" + std::string{ keyword } + "'" );
            }
        }

        if ( !hasHeader )
        {
            errorOut = "the file has no 'camtrack 1' header";
            return false;
        }
        if ( script._keys.empty() )
        {
            errorOut = "the file has no keys";
            return false;
        }

        scriptOut = MOV( script );
        errorOut.clear();
        return true;
    }

    bool IsBuiltInCameraScript( const std::string_view name ) noexcept
    {
        return name == ORBIT_SCRIPT;
    }

    bool BuiltInCameraScript( const std::string_view name, CameraScript& scriptOut )
    {
        if ( name != ORBIT_SCRIPT )
        {
            return false;
        }

        // Rise 20 m over 2 s while turning to a point 25 m ahead at eye height, then orbit it at 7.5 degrees per second
        constexpr F32 RISE_SECONDS = 2.f;
        constexpr F32 HEIGHT = 20.f;
        constexpr F32 RADIUS = 25.f;
        constexpr U32 ORBIT_KEYS = 48u;
        constexpr F32 DEGREES_PER_KEY = 360.f / ORBIT_KEYS;
        const float3 centre{ 0.f, 0.f, RADIUS };

        CameraScript script{};
        script._frame = CameraScriptFrame::START;
        script._path = CameraPath::CATMULL_ROM;
        script._keys.reserve( ORBIT_KEYS + 2u );

        CameraScriptKey start{};
        start._rotation = CameraScriptRotation::START;
        script._keys.push_back( start );

        for ( U32 i = 0u; i <= ORBIT_KEYS; ++i )
        {
            const F32 angle = Angle::to_RADIANS( Angle::DEGREES_F{ DEGREES_PER_KEY * to_F32( i ) } );
            CameraScriptKey key{};
            key._time = RISE_SECONDS + to_F32( i );
            key._eye.set( RADIUS * std::sin( angle ), HEIGHT, RADIUS - RADIUS * std::cos( angle ) );
            key._hasEye = true;
            key._target = centre;
            key._rotation = CameraScriptRotation::LOOK_AT;
            if ( i == 0u )
            {
                key._ease._type = EaseType::IN_OUT_SINE;
            }
            script._keys.push_back( key );
        }

        scriptOut = MOV( script );
        return true;
    }

    void BuildCameraTrack( const CameraScript& script, const CameraPose& startPose, CameraTrack& trackOut )
    {
        trackOut.clear();
        trackOut.eyePath( script._path );

        const vec3<Angle::DEGREES_F> startEuler = CameraEuler( startPose._orientation );
        const F32 startYaw = Angle::to_RADIANS( startEuler.yaw );
        const float3 forward{ std::sin( startYaw ), 0.f, -std::cos( startYaw ) };
        const float3 right{ std::cos( startYaw ), 0.f, std::sin( startYaw ) };
        const bool relative = script._frame == CameraScriptFrame::START;

        for ( const CameraScriptKey& key : script._keys )
        {
            if ( key._hasEye )
            {
                trackOut.addEyeKey( key._time, ToWorld( script, startPose, forward, right, key._eye ), key._ease );
            }

            vec3<Angle::DEGREES_F> euler = key._euler;
            if ( relative )
            {
                euler.yaw = euler.yaw + startEuler.yaw;
            }

            switch ( key._rotation )
            {
                case CameraScriptRotation::START:
                {
                    trackOut.addEyeKey( key._time, startPose._eye, key._ease );
                    trackOut.addRotationKey( key._time, startEuler, key._ease );
                } break;
                case CameraScriptRotation::EULER:
                {
                    trackOut.addRotationKey( key._time, euler, key._ease );
                } break;
                case CameraScriptRotation::SPIN:
                {
                    trackOut.addSpinKey( key._time, euler, key._ease );
                } break;
                case CameraScriptRotation::LOOK_AT:
                {
                    trackOut.addLookAtKey( key._time, ToWorld( script, startPose, forward, right, key._target ), key._euler.roll, key._ease );
                } break;
                case CameraScriptRotation::NONE:
                default: break;
            }

            if ( key._hasFoV )
            {
                trackOut.addFoVKey( key._time, key._fov, key._ease );
            }
        }
    }

    bool LoadCameraScript( const std::string_view source, std::string& errorOut )
    {
        CameraScript script{};
        if ( !BuiltInCameraScript( source, script ) )
        {
            std::ifstream stream( std::filesystem::path{ source }, std::ios::in | std::ios::binary );
            if ( !stream.is_open() )
            {
                errorOut = "the file could not be opened";
                return false;
            }

            std::string text( Config::SmokeCapture::MAX_CAMERA_SCRIPT_BYTES + 1u, '\0' );
            stream.read( text.data(), to_I64( text.size() ) );
            if ( stream.bad() )
            {
                errorOut = "the file could not be read";
                return false;
            }
            text.resize( to_size( stream.gcount() ) );
            if ( !ParseCameraScript( text, script, errorOut ) )
            {
                return false;
            }
        }

        ScriptRuntime()._script = MOV( script );
        return true;
    }

    bool UpdateCameraScript( const Camera* playerCamera )
    {
        if ( !CameraScriptRequested() || playerCamera == nullptr || !SceneReady() )
        {
            return false;
        }

        ScriptState& state = ScriptRuntime();
        const U32 presentsBefore = PresentCount();
        if ( state._ended )
        {
            return presentsBefore == state._startPresents;
        }

        if ( !state._started )
        {
            state._started = true;
            state._startPresents = presentsBefore;
            state._track = std::make_shared<CameraTrack>();
            BuildCameraTrack( state._script, CaptureCameraPose( *playerCamera ), *state._track );
            state._durationUS = to_U64( std::llround( to_D64( state._track->duration() ) * 1'000'000.0 ) );

            CameraPlayOptions options{};
            options._ownerID = SMOKE_CAMERA_OWNER;
            state._playback = CameraAnimator::Play( *playerCamera, state._track, options );
            if ( state._playback == INVALID_CAMERA_PLAYBACK )
            {
                Fail( "camera_script", "CameraAnimator rejected the camera script track", CAPTURE_FAILURE_EXIT );
            }
            CameraAnimator::SetPaused( state._playback, true );
            ReportCameraScriptStart( state._script._keys.size(), state._durationUS );
        }

        const U64 timeUS = std::min( CameraScriptTimeUS( presentsBefore, CameraStepUS() ), state._durationUS );
        if ( timeUS < state._durationUS )
        {
            CameraAnimator::Seek( state._playback, to_F32( Time::MicrosecondsToSeconds<D64>( timeUS ) ) );
        }
        else
        {
            // The microsecond duration is rounded, so seek the exact track end for the last key's pose
            CameraAnimator::Seek( state._playback, state._track->duration() );
            state._ended = true;
            ReportCameraScriptEnd( presentsBefore + 1u );
        }

        return presentsBefore == state._startPresents;
    }
} // namespace Divide::RenderSmokeTest
