// Copyright (c) 2026 DIVIDE-Studio

// The ".inputscript" text form. One statement per line; '#' starts a comment; keywords and names are case-insensitive.
//
//   inputscript 1                header, first statement
//   tick-rate 60                 optional; must match TICKS_PER_SECOND
//   window 1920 1080             optional; window units that absolute mouse coordinates refer to
//   start mid-session            optional; recorded from a running session
//   look-scale 0.06              optional; degrees per mouse count for 'look yaw/pitch'
//
//   press KEY [autorepeat] [mods=M,...] [at=X,Y] [dev=N]
//   release KEY [mods=M,...] [at=X,Y] [dev=N]
//   tap KEY [mods=M,...] [at=X,Y] [dev=N] press and release on the same tick
//   move ABS_X ABS_Y REL_X REL_Y [dev=N]  window units, at most three decimals
//   wheel X Y [amount=AX,AY] [at=X,Y] [dev=N]  whole scroll ticks; amount= is the scrolled amount in ticks, at most three
//                                         decimals, written only where it differs from the whole ticks (precise scrolling)
//   look yaw DEG pitch DEG [over SECONDS] positive yaw turns right, positive pitch looks down
//   look counts X Y [over SECONDS]        raw mouse counts, spread evenly over the ticks with an exact total
//   wait SECONDS | wait N ticks           seconds round to the nearest tick when the script loads
//   repeat N ... end                      nestable up to Config::InputRecording::MAX_REPEAT_DEPTH
//
// KEY is an SDL key name with spaces written as '_' (W, Space, Left_Ctrl, F9) or a mouse button written
// mouse:Left, mouse:Right, mouse:Middle or mouse:Button3 to mouse:Button7. Header statements precede the first event.
// A UTF-8 byte order mark before the header is ignored.
//
// mods= lists the event's KeyModifier bits (LShift RShift LCtrl RCtrl LAlt RAlt LGui RGui Num Caps Mode, or none).
// Without it, a key or button event carries the modifier keys held after the event plus the lock bits of the previous
// key or button event. at= places a mouse button or wheel event, which otherwise happens where the last move, button or the
// window centre left the cursor. dev= sets the device index for that line and later lines of the same device, keyboard
// or mouse. The writer emits mods=, at= and dev= only where those defaults differ, and waits only as whole ticks.

#include "Headers/InputScript.h"
#include "Headers/LoopTimingData.h"
#include "Headers/SmokeCameraScript.h"

#include "Platform/File/Headers/FileManagement.h"

#include <SDL3/SDL_keyboard.h>

#include <algorithm>
#include <cctype>
#include <cstring>

namespace Divide::Input
{
    namespace
    {
        constexpr std::string_view MOUSE_PREFIX = "mouse:";

        constexpr std::array<std::string_view, to_base( MouseButton::COUNT )> MOUSE_BUTTON_NAMES{
            "Left", "Right", "Middle", "Button3", "Button4", "Button5", "Button6", "Button7"
        };

        struct ModifierName
        {
            std::string_view _name;
            KeyModifier _modifier;
        };

        constexpr std::array<ModifierName, 11> MODIFIER_NAMES{ {
            { "LShift", KeyModifier::LSHIFT },
            { "RShift", KeyModifier::RSHIFT },
            { "LCtrl",  KeyModifier::LCTRL  },
            { "RCtrl",  KeyModifier::RCTRL  },
            { "LAlt",   KeyModifier::LALT   },
            { "RAlt",   KeyModifier::RALT   },
            { "LGui",   KeyModifier::LGUI   },
            { "RGui",   KeyModifier::RGUI   },
            { "Num",    KeyModifier::NUM    },
            { "Caps",   KeyModifier::CAPS   },
            { "Mode",   KeyModifier::MODE   }
        } };

        enum class DeviceKind : U8
        {
            KEYBOARD = 0u,
            MOUSE    = 1u,
            COUNT
        };

        [[nodiscard]] DeviceKind KindOf( const RecordedInputType type ) noexcept
        {
            return type == RecordedInputType::KEY ? DeviceKind::KEYBOARD : DeviceKind::MOUSE;
        }

        [[nodiscard]] bool HasModifiers( const RecordedInputType type ) noexcept
        {
            return type == RecordedInputType::KEY || type == RecordedInputType::MOUSE_BUTTON;
        }

        /// Defaults shared by the reader and the writer, so a written line only carries what differs from them
        struct StreamDefaults
        {
            HeldInput _held;
            std::array<U32, to_base( DeviceKind::COUNT )> _devices{};
            I32 _cursorX{ 0 }; ///< Thousandths of a window unit
            I32 _cursorY{ 0 };
            U16 _lockBits{ 0u };

            void centreCursor( const U16 windowWidth, const U16 windowHeight ) noexcept
            {
                _cursorX = to_I32( windowWidth ) * INPUT_COORDINATE_SCALE / 2;
                _cursorY = to_I32( windowHeight ) * INPUT_COORDINATE_SCALE / 2;
            }

            [[nodiscard]] U16 impliedMask( const RecordedInputEvent& event ) const noexcept
            {
                HeldInput after = _held;
                after.apply( event );
                return after.modifierMask() | _lockBits;
            }

            void commit( const RecordedInputEvent& event ) noexcept
            {
                _held.apply( event );
                _devices[to_base( KindOf( event._type ) )] = event._deviceIndex;
                if ( HasModifiers( event._type ) )
                {
                    _lockBits = event._modMask & LOCK_MODIFIER_MASK;
                }
                if ( event._type != RecordedInputType::KEY )
                {
                    _cursorX = event._absX;
                    _cursorY = event._absY;
                }
            }
        };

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

        [[nodiscard]] bool Is( const std::string_view token, const std::string_view keyword ) noexcept
        {
            return Util::CompareIgnoreCase( token, keyword );
        }

        [[nodiscard]] bool StartsWith( const std::string_view token, const std::string_view prefix ) noexcept
        {
            return token.size() >= prefix.size() && Is( token.substr( 0u, prefix.size() ), prefix );
        }

        template<typename T> requires std::is_integral_v<T>
        [[nodiscard]] bool ParseInteger( const std::string_view token, T& valueOut ) noexcept
        {
            if ( token.empty() || token.front() == '+' )
            {
                return false;
            }
            T value{};
            const char* end = token.data() + token.size();
            const std::from_chars_result result = std::from_chars( token.data(), end, value );
            if ( result.ec != std::errc{} || result.ptr != end )
            {
                return false;
            }
            valueOut = value;
            return true;
        }

        /// Window units with at most three decimals, in thousandths
        [[nodiscard]] bool ParseCoordinate( const std::string_view token, I32& thousandthsOut ) noexcept
        {
            constexpr I64 LIMIT = I32_MAX;

            size_t position = 0u;
            const bool negative = !token.empty() && token.front() == '-';
            if ( negative )
            {
                ++position;
            }

            I64 whole = 0;
            size_t wholeDigits = 0u;
            for ( ; position < token.size() && token[position] >= '0' && token[position] <= '9'; ++position )
            {
                whole = whole * 10 + ( token[position] - '0' );
                if ( whole > LIMIT )
                {
                    return false;
                }
                ++wholeDigits;
            }

            I64 fraction = 0;
            size_t fractionDigits = 0u;
            if ( position < token.size() && token[position] == '.' )
            {
                ++position;
                for ( ; position < token.size() && token[position] >= '0' && token[position] <= '9'; ++position )
                {
                    // Reject a fourth digit before it is added, so a long fraction cannot overflow
                    if ( ++fractionDigits > 3u )
                    {
                        return false;
                    }
                    fraction = fraction * 10 + ( token[position] - '0' );
                }
                if ( fractionDigits == 0u )
                {
                    return false;
                }
            }
            if ( wholeDigits == 0u || position != token.size() )
            {
                return false;
            }

            for ( size_t i = fractionDigits; i < 3u; ++i )
            {
                fraction *= 10;
            }
            const I64 magnitude = whole * INPUT_COORDINATE_SCALE + fraction;
            if ( magnitude > LIMIT )
            {
                return false;
            }
            thousandthsOut = to_I32( negative ? -magnitude : magnitude );
            return true;
        }

        void AppendCoordinate( std::string& out, const I32 thousandths )
        {
            const I64 value = thousandths;
            const I64 magnitude = value < 0 ? -value : value;
            if ( value < 0 )
            {
                out += '-';
            }
            out += std::to_string( magnitude / INPUT_COORDINATE_SCALE );

            I64 fraction = magnitude % INPUT_COORDINATE_SCALE;
            if ( fraction == 0 )
            {
                return;
            }
            std::array<char, 3> digits{};
            for ( size_t i = digits.size(); i > 0u; --i )
            {
                digits[i - 1u] = static_cast<char>( '0' + fraction % 10 );
                fraction /= 10;
            }
            size_t length = digits.size();
            while ( digits[length - 1u] == '0' )
            {
                --length;
            }
            out += '.';
            out.append( digits.data(), length );
        }

        [[nodiscard]] bool ParseModifiers( const std::string_view list, U16& maskOut ) noexcept
        {
            if ( Is( list, "none" ) )
            {
                maskOut = 0u;
                return true;
            }

            U16 mask = 0u;
            size_t start = 0u;
            while ( start <= list.size() )
            {
                size_t end = list.find( ',', start );
                if ( end == std::string_view::npos )
                {
                    end = list.size();
                }
                const std::string_view name = list.substr( start, end - start );
                const auto it = std::ranges::find_if( MODIFIER_NAMES, [name]( const ModifierName& entry ) { return Is( name, entry._name ); } );
                if ( it == MODIFIER_NAMES.end() )
                {
                    return false;
                }
                mask |= to_base( it->_modifier );
                start = end + 1u;
            }
            maskOut = mask;
            return true;
        }

        void AppendModifiers( std::string& out, const U16 mask )
        {
            if ( mask == 0u )
            {
                out += "none";
                return;
            }
            bool first = true;
            for ( const ModifierName& entry : MODIFIER_NAMES )
            {
                if ( ( mask & to_base( entry._modifier ) ) != 0u )
                {
                    if ( !first )
                    {
                        out += ',';
                    }
                    out += entry._name;
                    first = false;
                }
            }
        }

        [[nodiscard]] bool ParseMouseButton( const std::string_view name, MouseButton& buttonOut ) noexcept
        {
            for ( size_t i = 0u; i < MOUSE_BUTTON_NAMES.size(); ++i )
            {
                if ( Is( name, MOUSE_BUTTON_NAMES[i] ) )
                {
                    buttonOut = static_cast<MouseButton>( i );
                    return true;
                }
            }
            return false;
        }

        [[nodiscard]] I64 RoundedDivide( const I64 numerator, const I64 denominator ) noexcept
        {
            return numerator >= 0 ? ( numerator + denominator / 2 ) / denominator
                                  : -( ( -numerator + denominator / 2 ) / denominator );
        }

        struct KeyNameEntry
        {
            std::array<char, 32> _name{};
            std::array<char, 32> _lowerName{};
            size_t _length{ 0u };
        };
        using KeyNameTable = std::array<KeyNameEntry, 256>;

        [[nodiscard]] KeyNameTable BuildKeyNameTable()
        {
            // SDL's own name lookup goes through the active keyboard layout (':' can come back as ';'), so scripts are
            // matched against the names of the engine's key table instead
            KeyNameTable table{};
            for ( size_t code = 1u; code < table.size(); ++code )
            {
                const SDL_Keycode sdlKey = SDLKeyCodeFromKey( static_cast<KeyCode>( code ) );
                const char* sdlName = sdlKey != SDLK_UNKNOWN ? SDL_GetKeyName( sdlKey ) : nullptr;
                const size_t length = sdlName != nullptr ? std::strlen( sdlName ) : 0u;
                if ( length == 0u || length >= table[code]._name.size() )
                {
                    DIVIDE_ASSERT( length < table[code]._name.size(), "Input script key names fit 31 characters" );
                    continue;
                }

                KeyNameEntry& entry = table[code];
                for ( size_t i = 0u; i < length; ++i )
                {
                    const char c = sdlName[i] == ' ' ? '_' : sdlName[i];
                    entry._name[i] = c;
                    entry._lowerName[i] = static_cast<char>( std::tolower( static_cast<unsigned char>( c ) ) );
                }
                entry._length = length;
            }
            return table;
        }

        [[nodiscard]] const KeyNameTable& KeyNames()
        {
            static const KeyNameTable s_table = BuildKeyNameTable();
            return s_table;
        }

        [[nodiscard]] bool SecondsToTicks( const F32 seconds, U32& ticksOut ) noexcept
        {
            if ( seconds < 0.f || seconds > to_F32( Config::InputRecording::MAX_WAIT_SECONDS ) )
            {
                return false;
            }
            ticksOut = to_U32( std::llround( to_D64( seconds ) * TICKS_PER_SECOND ) );
            return true;
        }

        struct ScriptPosition
        {
            size_t _offset{ 0u };
            size_t _lineNumber{ 1u };
        };

        struct RepeatBlock
        {
            ScriptPosition _body{}; ///< The first line of the body
            size_t _repeatLineNumber{ 0u };
            U32 _remaining{ 0u };
        };

        class ScriptParser
        {
          public:
            [[nodiscard]] bool parse( std::string_view text, InputScript& scriptOut, std::string& errorOut );

          private:
            /// nextInOut is the line after this one; 'end' moves it back to the start of the repeat body
            [[nodiscard]] bool statement( LineTokens& tokens, std::string_view keyword, ScriptPosition& nextInOut );
            [[nodiscard]] bool header( LineTokens& tokens, std::string_view keyword, bool& handledOut );
            [[nodiscard]] bool keyOrButton( LineTokens& tokens, std::string_view keyword );
            [[nodiscard]] bool move( LineTokens& tokens );
            [[nodiscard]] bool wheel( LineTokens& tokens );
            [[nodiscard]] bool look( LineTokens& tokens );
            [[nodiscard]] bool wait( LineTokens& tokens );
            [[nodiscard]] bool repeatOrEnd( LineTokens& tokens, std::string_view keyword, ScriptPosition& nextInOut );
            [[nodiscard]] bool deviceOption( std::string_view token, U32& deviceOut );
            [[nodiscard]] bool positionOption( std::string_view token, RecordedInputEvent& eventInOut );
            [[nodiscard]] bool addEvent( RecordedInputEvent event, bool hasExplicitMask );
            [[nodiscard]] bool addWait( U32 ticks );
            [[nodiscard]] bool spendSteps( size_t steps );
            [[nodiscard]] bool fail( std::string_view message );
            [[nodiscard]] bool noMoreTokens( LineTokens& tokens, std::string_view statement );

            InputScript _script{};
            StreamDefaults _defaults{};
            std::string _error{};
            vector<RepeatBlock> _repeats{};
            size_t _lineNumber{ 0u };
            size_t _stepsLeft{ 0u }; ///< Spent by every line visit, by its length, and by every tick of a 'look ... over'
            U32 _tick{ 0u };
            F32 _lookScale{ 0.f };
            bool _hasHeader{ false };
            bool _hasTickRate{ false };
            bool _hasWindow{ false };
            bool _hasMidSession{ false };
            bool _hasLookScale{ false };
            bool _hasAction{ false };
        };

        bool ScriptParser::fail( const std::string_view message )
        {
            _error = "line " + std::to_string( _lineNumber ) + ": " + std::string{ message };
            return false;
        }

        bool ScriptParser::spendSteps( const size_t steps )
        {
            if ( steps > _stepsLeft )
            {
                _stepsLeft = 0u;
                return fail( "the script expands to more than " + std::to_string( Config::InputRecording::MAX_EXPANSION_STEPS ) +
                             " steps of repeated lines and look ticks" );
            }
            _stepsLeft -= steps;
            return true;
        }

        bool ScriptParser::noMoreTokens( LineTokens& tokens, const std::string_view statement )
        {
            std::string_view extra;
            if ( tokens.next( extra ) )
            {
                return fail( "unexpected '" + std::string{ extra } + "' after '" + std::string{ statement } + "'" );
            }
            return true;
        }

        bool ScriptParser::addEvent( RecordedInputEvent event, const bool hasExplicitMask )
        {
            if ( _script._ops.size() >= Config::InputRecording::MAX_SCRIPT_OPS )
            {
                return fail( "the script expands to more than " + std::to_string( Config::InputRecording::MAX_SCRIPT_OPS ) + " ops" );
            }
            if ( HasModifiers( event._type ) && !hasExplicitMask )
            {
                event._modMask = _defaults.impliedMask( event );
            }
            event._tick = _tick;
            _defaults.commit( event );
            _script._ops.push_back( { to_U32( _script._events.size() ), InputScriptOpType::EVENT } );
            _script._events.push_back( event );
            return true;
        }

        bool ScriptParser::addWait( const U32 ticks )
        {
            if ( ticks == 0u )
            {
                return true;
            }
            if ( to_U64( _tick ) + ticks > U32_MAX )
            {
                return fail( "the script is longer than " + std::to_string( U32_MAX ) + " ticks" );
            }
            _tick += ticks;
            if ( !_script._ops.empty() && _script._ops.back()._type == InputScriptOpType::WAIT_TICKS )
            {
                _script._ops.back()._value += ticks;
                return true;
            }
            if ( _script._ops.size() >= Config::InputRecording::MAX_SCRIPT_OPS )
            {
                return fail( "the script expands to more than " + std::to_string( Config::InputRecording::MAX_SCRIPT_OPS ) + " ops" );
            }
            _script._ops.push_back( { ticks, InputScriptOpType::WAIT_TICKS } );
            return true;
        }

        bool ScriptParser::deviceOption( const std::string_view token, U32& deviceOut )
        {
            if ( !ParseInteger( token.substr( 4u ), deviceOut ) )
            {
                return fail( "'dev=' expects a device index" );
            }
            return true;
        }

        bool ScriptParser::positionOption( const std::string_view token, RecordedInputEvent& eventInOut )
        {
            const std::string_view value = token.substr( 3u );
            const size_t comma = value.find( ',' );
            if ( eventInOut._type == RecordedInputType::KEY || comma == std::string_view::npos ||
                 !ParseCoordinate( value.substr( 0u, comma ), eventInOut._absX ) || !ParseCoordinate( value.substr( comma + 1u ), eventInOut._absY ) )
            {
                return fail( "'at=' expects X,Y in window units on a mouse button or wheel line" );
            }
            return true;
        }

        bool ScriptParser::header( LineTokens& tokens, const std::string_view keyword, bool& handledOut )
        {
            handledOut = true;
            std::string_view value;
            const auto once = [this]( const bool seen, const std::string_view name )
            {
                if ( seen || _hasAction )
                {
                    return fail( "'" + std::string{ name } + "' must appear once, before the first event, wait or repeat" );
                }
                return true;
            };

            if ( Is( keyword, "tick-rate" ) )
            {
                U32 rate = 0u;
                if ( !once( _hasTickRate, "tick-rate" ) )
                {
                    return false;
                }
                if ( !tokens.next( value ) || !ParseInteger( value, rate ) || rate == 0u )
                {
                    return fail( "'tick-rate' expects a whole number of ticks per second" );
                }
                if ( rate != TICKS_PER_SECOND )
                {
                    return fail( "tick-rate " + std::to_string( rate ) + " does not match the engine's " + std::to_string( TICKS_PER_SECOND ) );
                }
                _hasTickRate = true;
                return noMoreTokens( tokens, "tick-rate" );
            }
            if ( Is( keyword, "window" ) )
            {
                U16 width = 0u;
                U16 height = 0u;
                if ( !once( _hasWindow, "window" ) )
                {
                    return false;
                }
                std::string_view heightToken;
                if ( !tokens.next( value ) || !tokens.next( heightToken ) || !ParseInteger( value, width ) || !ParseInteger( heightToken, height ) || width == 0u || height == 0u )
                {
                    return fail( "'window' expects a width and a height in window units" );
                }
                _script._windowWidth = width;
                _script._windowHeight = height;
                _defaults.centreCursor( width, height );
                _hasWindow = true;
                return noMoreTokens( tokens, "window" );
            }
            if ( Is( keyword, "start" ) )
            {
                if ( !once( _hasMidSession, "start" ) )
                {
                    return false;
                }
                if ( !tokens.next( value ) || !Is( value, "mid-session" ) )
                {
                    return fail( "expected 'start mid-session'" );
                }
                _script._startsMidSession = true;
                _hasMidSession = true;
                return noMoreTokens( tokens, "start mid-session" );
            }
            if ( Is( keyword, "look-scale" ) )
            {
                if ( !once( _hasLookScale, "look-scale" ) )
                {
                    return false;
                }
                if ( !tokens.next( value ) || !RenderSmokeTest::ParseDecimal( value, _lookScale ) || _lookScale <= 0.f )
                {
                    return fail( "'look-scale' expects a positive number of degrees per mouse count" );
                }
                _hasLookScale = true;
                return noMoreTokens( tokens, "look-scale" );
            }

            handledOut = false;
            return true;
        }

        bool ScriptParser::keyOrButton( LineTokens& tokens, const std::string_view keyword )
        {
            const bool isTap = Is( keyword, "tap" );
            const bool isPress = Is( keyword, "press" );

            std::string_view name;
            if ( !tokens.next( name ) )
            {
                return fail( "'" + std::string{ keyword } + "' expects a key name or mouse:BUTTON" );
            }

            RecordedInputEvent event{};
            if ( StartsWith( name, MOUSE_PREFIX ) )
            {
                MouseButton button = MouseButton::COUNT;
                if ( !ParseMouseButton( name.substr( MOUSE_PREFIX.size() ), button ) )
                {
                    return fail( "unknown mouse button '" + std::string{ name } + "'" );
                }
                event._type = RecordedInputType::MOUSE_BUTTON;
                event._code = to_U8( button );
                event._absX = _defaults._cursorX;
                event._absY = _defaults._cursorY;
            }
            else
            {
                const KeyCode key = ScriptKeyFromName( name );
                if ( key == KeyCode::KC_UNASSIGNED )
                {
                    return fail( "unknown key '" + std::string{ name } + "'" );
                }
                event._type = RecordedInputType::KEY;
                event._code = to_U8( key );
            }

            event._deviceIndex = _defaults._devices[to_base( KindOf( event._type ) )];
            bool hasMask = false;
            std::string_view option;
            while ( tokens.next( option ) )
            {
                if ( StartsWith( option, "mods=" ) )
                {
                    if ( hasMask || !ParseModifiers( option.substr( 5u ), event._modMask ) )
                    {
                        return fail( "'mods=' appears twice or names an unknown modifier in '" + std::string{ option } + "'" );
                    }
                    hasMask = true;
                }
                else if ( StartsWith( option, "dev=" ) )
                {
                    if ( !deviceOption( option, event._deviceIndex ) )
                    {
                        return false;
                    }
                }
                else if ( StartsWith( option, "at=" ) )
                {
                    if ( !positionOption( option, event ) )
                    {
                        return false;
                    }
                }
                else if ( Is( option, "autorepeat" ) )
                {
                    if ( !isPress || event._type != RecordedInputType::KEY || event._isRepeat )
                    {
                        return fail( "'autorepeat' only applies once to a key press" );
                    }
                    event._isRepeat = true;
                }
                else
                {
                    return fail( "unknown option '" + std::string{ option } + "'" );
                }
            }

            _hasAction = true;
            event._state = isPress || isTap ? InputState::PRESSED : InputState::RELEASED;
            if ( !addEvent( event, hasMask ) )
            {
                return false;
            }
            if ( isTap )
            {
                event._state = InputState::RELEASED;
                return addEvent( event, hasMask );
            }
            return true;
        }

        bool ScriptParser::move( LineTokens& tokens )
        {
            RecordedInputEvent event{};
            event._type = RecordedInputType::MOUSE_MOVE;
            event._deviceIndex = _defaults._devices[to_base( DeviceKind::MOUSE )];

            std::array<I32*, 4> values{ &event._absX, &event._absY, &event._relX, &event._relY };
            for ( I32* value : values )
            {
                std::string_view token;
                if ( !tokens.next( token ) || !ParseCoordinate( token, *value ) )
                {
                    return fail( "'move' expects absolute x and y, then relative x and y, in window units with at most three decimals" );
                }
            }

            std::string_view option;
            while ( tokens.next( option ) )
            {
                if ( !StartsWith( option, "dev=" ) )
                {
                    return fail( "unknown option '" + std::string{ option } + "'" );
                }
                if ( !deviceOption( option, event._deviceIndex ) )
                {
                    return false;
                }
            }

            _hasAction = true;
            return addEvent( event, false );
        }

        bool ScriptParser::wheel( LineTokens& tokens )
        {
            RecordedInputEvent event{};
            event._type = RecordedInputType::MOUSE_WHEEL;
            event._deviceIndex = _defaults._devices[to_base( DeviceKind::MOUSE )];
            event._absX = _defaults._cursorX;
            event._absY = _defaults._cursorY;

            constexpr I32 MAX_WHEEL_TICKS = Config::InputRecording::MAX_WHEEL_TICKS;
            static_assert( to_I64( MAX_WHEEL_TICKS ) * INPUT_COORDINATE_SCALE <= I32_MAX, "A wheel line's default amount must fit an I32" );

            std::string_view x;
            std::string_view y;
            if ( !tokens.next( x ) || !tokens.next( y ) || !ParseInteger( x, event._wheelX ) || !ParseInteger( y, event._wheelY ) ||
                 std::abs( to_I64( event._wheelX ) ) > MAX_WHEEL_TICKS || std::abs( to_I64( event._wheelY ) ) > MAX_WHEEL_TICKS )
            {
                return fail( "'wheel' expects whole scroll ticks for x and y, up to " + std::to_string( MAX_WHEEL_TICKS ) );
            }
            event._wheelAmountX = event._wheelX * INPUT_COORDINATE_SCALE;
            event._wheelAmountY = event._wheelY * INPUT_COORDINATE_SCALE;

            bool hasAmount = false;
            std::string_view option;
            while ( tokens.next( option ) )
            {
                if ( StartsWith( option, "amount=" ) )
                {
                    const std::string_view value = option.substr( 7u );
                    const size_t comma = value.find( ',' );
                    if ( hasAmount || comma == std::string_view::npos ||
                         !ParseCoordinate( value.substr( 0u, comma ), event._wheelAmountX ) || !ParseCoordinate( value.substr( comma + 1u ), event._wheelAmountY ) )
                    {
                        return fail( "'amount=' expects X,Y scrolled ticks with at most three decimals, once" );
                    }
                    hasAmount = true;
                }
                else if ( StartsWith( option, "at=" ) )
                {
                    if ( !positionOption( option, event ) )
                    {
                        return false;
                    }
                }
                else if ( StartsWith( option, "dev=" ) )
                {
                    if ( !deviceOption( option, event._deviceIndex ) )
                    {
                        return false;
                    }
                }
                else
                {
                    return fail( "unknown option '" + std::string{ option } + "'" );
                }
            }

            _hasAction = true;
            return addEvent( event, false );
        }

        bool ScriptParser::look( LineTokens& tokens )
        {
            constexpr I64 MAX_COUNTS = Config::InputRecording::MAX_LOOK_COUNTS;

            F32 yaw = 0.f;
            F32 pitch = 0.f;
            I64 countsX = 0;
            I64 countsY = 0;
            U32 ticks = 1u;
            bool hasAngles = false;
            bool hasCounts = false;
            bool hasOver = false;

            std::string_view item;
            while ( tokens.next( item ) )
            {
                std::string_view value;
                if ( Is( item, "yaw" ) || Is( item, "pitch" ) )
                {
                    F32& angle = Is( item, "yaw" ) ? yaw : pitch;
                    if ( hasCounts || !tokens.next( value ) || !RenderSmokeTest::ParseDecimal( value, angle ) )
                    {
                        return fail( "'yaw' and 'pitch' expect degrees and cannot be combined with 'counts'" );
                    }
                    hasAngles = true;
                }
                else if ( Is( item, "counts" ) )
                {
                    std::string_view valueY;
                    if ( hasAngles || hasCounts || !tokens.next( value ) || !tokens.next( valueY ) || !ParseInteger( value, countsX ) || !ParseInteger( valueY, countsY ) )
                    {
                        return fail( "'counts' expects whole mouse counts for x and y, once, without 'yaw' or 'pitch'" );
                    }
                    hasCounts = true;
                }
                else if ( Is( item, "over" ) )
                {
                    F32 seconds = 0.f;
                    if ( hasOver || !tokens.next( value ) || !RenderSmokeTest::ParseDecimal( value, seconds ) || !SecondsToTicks( seconds, ticks ) )
                    {
                        return fail( "'over' expects a duration in seconds, once" );
                    }
                    ticks = std::max( ticks, 1u );
                    hasOver = true;
                }
                else
                {
                    return fail( "unknown look item '" + std::string{ item } + "'" );
                }
            }

            if ( !hasAngles && !hasCounts )
            {
                return fail( "'look' needs yaw, pitch or counts" );
            }
            if ( hasAngles )
            {
                if ( !_hasLookScale )
                {
                    return fail( "'look yaw/pitch' needs a 'look-scale' header" );
                }
                // Range-check before rounding: llround of a value outside I64 is undefined
                const D64 scaledX = to_D64( yaw ) / to_D64( _lookScale );
                const D64 scaledY = to_D64( pitch ) / to_D64( _lookScale );
                if ( !std::isfinite( scaledX ) || !std::isfinite( scaledY ) || std::abs( scaledX ) > to_D64( MAX_COUNTS ) || std::abs( scaledY ) > to_D64( MAX_COUNTS ) )
                {
                    return fail( "'look' moves more than " + std::to_string( MAX_COUNTS ) + " mouse counts" );
                }
                countsX = std::llround( scaledX );
                countsY = std::llround( scaledY );
            }
            // Compare without negating: |I64 lowest| does not exist
            if ( countsX < -MAX_COUNTS || countsX > MAX_COUNTS || countsY < -MAX_COUNTS || countsY > MAX_COUNTS )
            {
                return fail( "'look' moves more than " + std::to_string( MAX_COUNTS ) + " mouse counts" );
            }

            // Each tick runs the loop below even when it adds no op (zero counts, merged waits), so charge them up front
            if ( !spendSteps( ticks ) )
            {
                return false;
            }

            _hasAction = true;
            I64 previousX = 0;
            I64 previousY = 0;
            for ( U32 i = 1u; i <= ticks; ++i )
            {
                const I64 totalX = RoundedDivide( countsX * i, ticks );
                const I64 totalY = RoundedDivide( countsY * i, ticks );
                if ( totalX != previousX || totalY != previousY )
                {
                    RecordedInputEvent event{};
                    event._type = RecordedInputType::MOUSE_MOVE;
                    event._deviceIndex = _defaults._devices[to_base( DeviceKind::MOUSE )];
                    event._absX = _defaults._cursorX;
                    event._absY = _defaults._cursorY;
                    event._relX = to_I32( ( totalX - previousX ) * INPUT_COORDINATE_SCALE );
                    event._relY = to_I32( ( totalY - previousY ) * INPUT_COORDINATE_SCALE );
                    if ( !addEvent( event, false ) )
                    {
                        return false;
                    }
                }
                previousX = totalX;
                previousY = totalY;
                if ( hasOver && !addWait( 1u ) )
                {
                    return false;
                }
            }
            return true;
        }

        bool ScriptParser::wait( LineTokens& tokens )
        {
            std::string_view amount;
            std::string_view unit;
            if ( !tokens.next( amount ) )
            {
                return fail( "'wait' expects seconds or 'N ticks'" );
            }

            U32 ticks = 0u;
            if ( tokens.next( unit ) )
            {
                constexpr U32 MAX_TICKS = Config::InputRecording::MAX_WAIT_SECONDS * TICKS_PER_SECOND;
                if ( !Is( unit, "ticks" ) || !ParseInteger( amount, ticks ) || ticks > MAX_TICKS )
                {
                    return fail( "'wait N ticks' expects a whole number of ticks up to " + std::to_string( MAX_TICKS ) );
                }
            }
            else
            {
                F32 seconds = 0.f;
                if ( !RenderSmokeTest::ParseDecimal( amount, seconds ) || !SecondsToTicks( seconds, ticks ) )
                {
                    return fail( "'wait' expects seconds between 0 and " + std::to_string( Config::InputRecording::MAX_WAIT_SECONDS ) );
                }
            }

            _hasAction = true;
            return addWait( ticks ) && noMoreTokens( tokens, "wait" );
        }

        bool ScriptParser::repeatOrEnd( LineTokens& tokens, const std::string_view keyword, ScriptPosition& nextInOut )
        {
            _hasAction = true;
            if ( Is( keyword, "repeat" ) )
            {
                std::string_view value;
                U32 count = 0u;
                if ( !tokens.next( value ) || !ParseInteger( value, count ) || count == 0u || count > Config::InputRecording::MAX_REPEAT_COUNT )
                {
                    return fail( "'repeat' expects a count from 1 to " + std::to_string( Config::InputRecording::MAX_REPEAT_COUNT ) );
                }
                if ( _repeats.size() >= Config::InputRecording::MAX_REPEAT_DEPTH )
                {
                    return fail( "repeat blocks nest deeper than " + std::to_string( Config::InputRecording::MAX_REPEAT_DEPTH ) );
                }
                _repeats.push_back( { nextInOut, _lineNumber, count } );
                return noMoreTokens( tokens, "repeat" );
            }

            if ( _repeats.empty() )
            {
                return fail( "'end' without 'repeat'" );
            }
            if ( !noMoreTokens( tokens, "end" ) )
            {
                return false;
            }
            RepeatBlock& block = _repeats.back();
            if ( --block._remaining > 0u )
            {
                nextInOut = block._body;
                return true;
            }
            _repeats.pop_back();
            return true;
        }

        bool ScriptParser::statement( LineTokens& tokens, const std::string_view keyword, ScriptPosition& nextInOut )
        {
            bool handled = false;
            if ( !header( tokens, keyword, handled ) )
            {
                return false;
            }
            if ( handled )
            {
                return true;
            }
            if ( Is( keyword, "press" ) || Is( keyword, "release" ) || Is( keyword, "tap" ) )
            {
                return keyOrButton( tokens, keyword );
            }
            if ( Is( keyword, "move" ) )
            {
                return move( tokens );
            }
            if ( Is( keyword, "wheel" ) )
            {
                return wheel( tokens );
            }
            if ( Is( keyword, "look" ) )
            {
                return look( tokens );
            }
            if ( Is( keyword, "wait" ) )
            {
                return wait( tokens );
            }
            if ( Is( keyword, "repeat" ) || Is( keyword, "end" ) )
            {
                return repeatOrEnd( tokens, keyword, nextInOut );
            }
            return fail( "unknown keyword '" + std::string{ keyword } + "'" );
        }

        bool ScriptParser::parse( std::string_view text, InputScript& scriptOut, std::string& errorOut )
        {
            if ( text.size() > Config::InputRecording::MAX_SCRIPT_BYTES )
            {
                errorOut = "the script is larger than " + std::to_string( Config::InputRecording::MAX_SCRIPT_BYTES ) + " bytes";
                return false;
            }

            constexpr std::string_view UTF8_BOM = "\xEF\xBB\xBF";
            if ( text.starts_with( UTF8_BOM ) )
            {
                text.remove_prefix( UTF8_BOM.size() );
            }

            // One pass over the file is free; only what repeat blocks and looks add on top spends the expansion budget
            constexpr size_t BYTES_PER_STEP = Config::InputRecording::EXPANSION_BYTES_PER_STEP;
            const size_t lineCount = to_size( std::ranges::count( text, '\n' ) ) + 1u;
            _stepsLeft = lineCount + text.size() / BYTES_PER_STEP + Config::InputRecording::MAX_EXPANSION_STEPS;
            ScriptPosition next{};
            while ( next._offset < text.size() )
            {
                size_t lineEnd = text.find( '\n', next._offset );
                if ( lineEnd == std::string_view::npos )
                {
                    lineEnd = text.size();
                }
                std::string_view line = text.substr( next._offset, lineEnd - next._offset );
                _lineNumber = next._lineNumber;
                next = { lineEnd + 1u, next._lineNumber + 1u };
                if ( !spendSteps( 1u + line.size() / BYTES_PER_STEP ) )
                {
                    errorOut = MOV( _error );
                    return false;
                }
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

                if ( !_hasHeader )
                {
                    std::string_view version;
                    if ( !Is( keyword, "inputscript" ) || !tokens.next( version ) || version != "1" || tokens.next( version ) )
                    {
                        errorOut = "line " + std::to_string( _lineNumber ) + ": expected the 'inputscript 1' header";
                        return false;
                    }
                    _hasHeader = true;
                    continue;
                }

                if ( !statement( tokens, keyword, next ) )
                {
                    errorOut = MOV( _error );
                    return false;
                }
            }

            if ( !_hasHeader )
            {
                errorOut = "the script has no 'inputscript 1' header";
                return false;
            }
            if ( !_repeats.empty() )
            {
                errorOut = "line " + std::to_string( _repeats.back()._repeatLineNumber ) + ": 'repeat' has no matching 'end'";
                return false;
            }

            _script._durationTicks = _tick;
            scriptOut = MOV( _script );
            errorOut.clear();
            return true;
        }

        void AppendPosition( std::string& out, const StreamDefaults& defaults, const RecordedInputEvent& event )
        {
            if ( event._absX != defaults._cursorX || event._absY != defaults._cursorY )
            {
                out += " at=";
                AppendCoordinate( out, event._absX );
                out += ',';
                AppendCoordinate( out, event._absY );
            }
        }

        void AppendDevice( std::string& out, StreamDefaults& defaults, const RecordedInputEvent& event )
        {
            if ( event._deviceIndex != defaults._devices[to_base( KindOf( event._type ) )] )
            {
                out += " dev=";
                out += std::to_string( event._deviceIndex );
            }
        }

        void AppendEvent( std::string& out, StreamDefaults& defaults, const RecordedInputEvent& event )
        {
            switch ( event._type )
            {
                case RecordedInputType::KEY:
                case RecordedInputType::MOUSE_BUTTON:
                {
                    out += event._state == InputState::PRESSED ? "press " : "release ";
                    if ( event._type == RecordedInputType::KEY )
                    {
                        const std::string name = ScriptKeyName( static_cast<KeyCode>( event._code ) );
                        DIVIDE_ASSERT( !name.empty(), "Input recordings only hold keys that have a name" );
                        out += name;
                    }
                    else
                    {
                        out += MOUSE_PREFIX;
                        out += MOUSE_BUTTON_NAMES[std::min( to_size( event._code ), MOUSE_BUTTON_NAMES.size() - 1u )];
                    }
                    if ( event._isRepeat )
                    {
                        out += " autorepeat";
                    }
                    if ( event._modMask != defaults.impliedMask( event ) )
                    {
                        out += " mods=";
                        AppendModifiers( out, event._modMask );
                    }
                    if ( event._type == RecordedInputType::MOUSE_BUTTON )
                    {
                        AppendPosition( out, defaults, event );
                    }
                } break;
                case RecordedInputType::MOUSE_MOVE:
                {
                    out += "move ";
                    AppendCoordinate( out, event._absX );
                    out += ' ';
                    AppendCoordinate( out, event._absY );
                    out += ' ';
                    AppendCoordinate( out, event._relX );
                    out += ' ';
                    AppendCoordinate( out, event._relY );
                } break;
                case RecordedInputType::MOUSE_WHEEL:
                {
                    out += "wheel ";
                    out += std::to_string( event._wheelX );
                    out += ' ';
                    out += std::to_string( event._wheelY );
                    if ( to_I64( event._wheelAmountX ) != to_I64( event._wheelX ) * INPUT_COORDINATE_SCALE ||
                         to_I64( event._wheelAmountY ) != to_I64( event._wheelY ) * INPUT_COORDINATE_SCALE )
                    {
                        out += " amount=";
                        AppendCoordinate( out, event._wheelAmountX );
                        out += ',';
                        AppendCoordinate( out, event._wheelAmountY );
                    }
                    AppendPosition( out, defaults, event );
                } break;
                case RecordedInputType::COUNT:
                default:
                {
                    // Leaves a line the reader rejects, so a new event type without a writer case cannot pass for another
                    out += "unwritten-event-type ";
                    out += std::to_string( to_base( event._type ) );
                    out += '\n';
                } return;
            }
            AppendDevice( out, defaults, event );
            out += '\n';
            defaults.commit( event );
        }
    } // namespace

    void HeldInput::apply( const RecordedInputEvent& event ) noexcept
    {
        const bool pressed = event._state == InputState::PRESSED;
        if ( event._type == RecordedInputType::KEY )
        {
            _keys.set( event._code, pressed );
        }
        else if ( event._type == RecordedInputType::MOUSE_BUTTON && event._code < _buttons.size() )
        {
            _buttons.set( event._code, pressed );
        }
    }

    bool HeldInput::isHeld( const RecordedInputEvent& event ) const noexcept
    {
        if ( event._type == RecordedInputType::KEY )
        {
            return _keys.test( event._code );
        }
        return event._type == RecordedInputType::MOUSE_BUTTON && event._code < _buttons.size() && _buttons.test( event._code );
    }

    bool HeldInput::any() const noexcept
    {
        return _keys.any() || _buttons.any();
    }

    U16 HeldInput::modifierMask() const noexcept
    {
        constexpr std::array MODIFIER_KEYS{ KeyCode::KC_LSHIFT, KeyCode::KC_RSHIFT, KeyCode::KC_LCONTROL, KeyCode::KC_RCONTROL,
                                            KeyCode::KC_LMENU,  KeyCode::KC_RMENU,  KeyCode::KC_LWIN,     KeyCode::KC_RWIN };
        U16 mask = 0u;
        for ( const KeyCode key : MODIFIER_KEYS )
        {
            if ( _keys.test( to_base( key ) ) )
            {
                mask |= KeyModifierForKey( key );
            }
        }
        return mask;
    }

    std::string ScriptKeyName( const KeyCode key )
    {
        const KeyNameEntry& entry = KeyNames()[to_base( key )];
        return std::string{ entry._name.data(), entry._length };
    }

    KeyCode ScriptKeyFromName( const std::string_view name )
    {
        const auto lower = []( const char c ) noexcept
        {
            return static_cast<char>( std::tolower( static_cast<unsigned char>( c ) ) );
        };

        if ( name.empty() )
        {
            return KeyCode::KC_UNASSIGNED;
        }
        for ( size_t code = 1u; code < KeyNames().size(); ++code )
        {
            const KeyNameEntry& entry = KeyNames()[code];
            if ( entry._length == name.size() &&
                 std::equal( name.begin(), name.end(), entry._lowerName.begin(), [&lower]( const char a, const char b ) noexcept { return lower( a ) == b; } ) )
            {
                return static_cast<KeyCode>( code );
            }
        }
        return KeyCode::KC_UNASSIGNED;
    }

    bool ParseInputScript( const std::string_view text, InputScript& scriptOut, std::string& errorOut )
    {
        ScriptParser parser{};
        return parser.parse( text, scriptOut, errorOut );
    }

    std::string WriteInputScript( const InputScript& script )
    {
        std::string out;
        out.reserve( 64u + script._ops.size() * 32u );
        out += "inputscript 1\n";
        out += "tick-rate ";
        out += std::to_string( TICKS_PER_SECOND );
        out += '\n';
        if ( script._windowWidth > 0u && script._windowHeight > 0u )
        {
            out += "window ";
            out += std::to_string( script._windowWidth );
            out += ' ';
            out += std::to_string( script._windowHeight );
            out += '\n';
        }
        if ( script._startsMidSession )
        {
            out += "start mid-session\n";
        }

        StreamDefaults defaults{};
        defaults.centreCursor( script._windowWidth, script._windowHeight );
        for ( const InputScriptOp& op : script._ops )
        {
            switch ( op._type )
            {
                case InputScriptOpType::EVENT:
                {
                    DIVIDE_ASSERT( op._value < script._events.size() );
                    AppendEvent( out, defaults, script._events[op._value] );
                } break;
                case InputScriptOpType::WAIT_TICKS:
                {
                    if ( op._value > 0u )
                    {
                        out += "wait ";
                        out += std::to_string( op._value );
                        out += " ticks\n";
                    }
                } break;
                case InputScriptOpType::COUNT:
                default:
                {
                    out += "unwritten-op-type ";
                    out += std::to_string( to_base( op._type ) );
                    out += '\n';
                } break;
            }
        }
        return out;
    }

    bool LoadInputScript( const ResourcePath& filePath, const std::string_view fileName, InputScript& scriptOut, std::string& errorOut )
    {
        U64 size = 0u;
        if ( fileSize( filePath / fileName, size ) != FileError::NONE )
        {
            errorOut = "the file could not be opened";
            return false;
        }
        if ( size > Config::InputRecording::MAX_SCRIPT_BYTES )
        {
            errorOut = "the script is larger than " + std::to_string( Config::InputRecording::MAX_SCRIPT_BYTES ) + " bytes";
            return false;
        }

        std::string text;
        if ( size > 0u && readFile( filePath, fileName, FileType::BINARY, text ) != FileError::NONE )
        {
            errorOut = "the file could not be read";
            return false;
        }
        return ParseInputScript( text, scriptOut, errorOut );
    }

    bool SaveInputScript( const InputScript& script, const ResourcePath& filePath, const std::string_view fileName, std::string& errorOut )
    {
        if ( createDirectory( filePath ) != FileError::NONE )
        {
            errorOut = "the directory could not be created";
            return false;
        }

        const std::string text = WriteInputScript( script );
        if ( text.size() > Config::InputRecording::MAX_SCRIPT_BYTES )
        {
            // A recording never gets here (see MAX_EVENT_TEXT_BYTES); a larger script would save but never load
            errorOut = "the script is larger than " + std::to_string( Config::InputRecording::MAX_SCRIPT_BYTES ) + " bytes and would not load";
            return false;
        }
        const FileError error = writeFile( filePath, fileName, text.data(), text.size(), FileType::BINARY );
        if ( error != FileError::NONE )
        {
            errorOut = std::string{ "the file could not be written: " } + Names::fileError[to_base( error )];
            return false;
        }
        errorOut.clear();
        return true;
    }
} // namespace Divide::Input
