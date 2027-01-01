// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Core/Headers/InputRecording.h"
#include "Core/Headers/LoopTimingData.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Input/Headers/InputAggregatorInterface.h"
#include "Scenes/Headers/SceneInput.h"

#include <SDL3/SDL_keycode.h>

namespace Divide
{
    namespace
    {
        using namespace Input;

        struct DeliveredInput
        {
            U64 _tick{ 0u };
            F32 _absX{ 0.f };
            F32 _absY{ 0.f };
            F32 _relX{ 0.f };
            F32 _relY{ 0.f };
            F32 _wheelAmountY{ 0.f };
            I32 _wheelY{ 0 };
            U32 _deviceIndex{ 0u };
            U16 _modMask{ 0u };
            RecordedInputType _type{ RecordedInputType::COUNT };
            U8 _code{ 0u };
            InputState _state{ InputState::COUNT };
        };

        class CaptureTarget final : public InputAggregatorInterface
        {
          public:
            vector<DeliveredInput> _delivered;
            vector<JoystickEvent> _joystickEvents;
            std::function<void( const DeliveredInput& )> _onDelivered;
            InputRecorder* _recorder{ nullptr };
            U64 _tick{ 0u };

          protected:
            void delivered( const DeliveredInput& input )
            {
                _delivered.push_back( input );
                if ( _onDelivered )
                {
                    _onDelivered( input );
                }
            }

            bool onKeyInternal( KeyEvent& argInOut ) override
            {
                if ( _recorder != nullptr )
                {
                    _recorder->observeKey( argInOut, _tick );
                }
                delivered( { ._tick = _tick,
                             ._deviceIndex = argInOut._deviceIndex,
                             ._modMask = argInOut._modMask,
                             ._type = RecordedInputType::KEY,
                             ._code = to_U8( argInOut._key ),
                             ._state = argInOut._state } );
                return true;
            }

            bool onMouseMovedInternal( MouseMoveEvent& argInOut ) override
            {
                const MouseState& state = argInOut.state();
                if ( _recorder != nullptr )
                {
                    _recorder->observeMouseMove( argInOut, _tick );
                }
                delivered( { ._tick = _tick,
                             ._absX = state.X.abs,
                             ._absY = state.Y.abs,
                             ._relX = state.X.rel,
                             ._relY = state.Y.rel,
                             ._wheelAmountY = state.Wheel.yAmount,
                             ._wheelY = state.Wheel.yTicks,
                             ._deviceIndex = argInOut._deviceIndex,
                             ._type = argInOut._wheelEvent ? RecordedInputType::MOUSE_WHEEL : RecordedInputType::MOUSE_MOVE } );
                return true;
            }

            bool onMouseButtonInternal( MouseButtonEvent& argInOut ) override
            {
                if ( _recorder != nullptr )
                {
                    _recorder->observeMouseButton( argInOut, _tick );
                }
                delivered( { ._tick = _tick,
                             ._absX = argInOut.state().X.abs,
                             ._absY = argInOut.state().Y.abs,
                             ._deviceIndex = argInOut._deviceIndex,
                             ._modMask = argInOut.modMask(),
                             ._type = RecordedInputType::MOUSE_BUTTON,
                             ._code = to_U8( argInOut.button() ),
                             ._state = argInOut.pressedState() } );
                return true;
            }

            bool onJoystickButtonInternal( JoystickEvent& argInOut ) override { _joystickEvents.push_back( argInOut ); return true; }
            bool onJoystickAxisMovedInternal( JoystickEvent& argInOut ) override { _joystickEvents.push_back( argInOut ); return true; }
            bool onJoystickPovMovedInternal( [[maybe_unused]] JoystickEvent& argInOut ) override { return false; }
            bool onJoystickBallMovedInternal( [[maybe_unused]] JoystickEvent& argInOut ) override { return false; }
            bool onJoystickRemapInternal( [[maybe_unused]] JoystickEvent& argInOut ) override { return false; }
            bool onTextInputInternal( [[maybe_unused]] TextInputEvent& argInOut ) override { return false; }
            bool onTextEditInternal( [[maybe_unused]] TextEditEvent& argInOut ) override { return false; }
            bool onDeviceAddOrRemoveInternal( [[maybe_unused]] InputEvent& argInOut ) override { return false; }
        };

        [[nodiscard]] InputScript Parse( const std::string_view text )
        {
            InputScript script{};
            std::string error;
            INFO( text );
            const bool parsed = ParseInputScript( text, script, error );
            INFO( error );
            REQUIRE( parsed );
            return script;
        }

        [[nodiscard]] JoystickEvent PadButton( const Joystick slot, const U32 device, const U8 button, const InputState state )
        {
            JoystickEvent event{ nullptr, device, false };
            event._type = JoystickElementType::BUTTON_PRESS;
            event._joystick = slot;
            event._elementIndex = button;
            event._state = state;
            return event;
        }

        [[nodiscard]] JoystickEvent PadAxis( const Joystick slot, const U32 device, const U8 axis, const I16 value )
        {
            JoystickEvent event{ nullptr, device, false };
            event._type = JoystickElementType::AXIS_MOVE;
            event._joystick = slot;
            event._elementIndex = axis;
            event._axisMovement[0] = value;
            event._axisMovement[1] = Config::Input::AXIS_DEADZONE;
            return event;
        }

        [[nodiscard]] KeyEvent Key( const KeyCode key, const InputState state, const U16 modMask = 0u, const bool isRepeat = false, const U32 device = 0u )
        {
            KeyEvent event{ nullptr, device };
            event._key = key;
            event._state = state;
            event._modMask = modMask;
            event._isRepeat = isRepeat;
            return event;
        }

        [[nodiscard]] MouseButtonEvent Button( const MouseButton button, const InputState state, const U32 device = 0u, const U16 modMask = 0u )
        {
            MouseButtonEvent event{ nullptr, device };
            event.button( button );
            event.pressedState( state );
            event.modMask( modMask );
            return event;
        }

        [[nodiscard]] bool AdmitKey( DeviceInputGate& gate, KeyEvent event, const bool playbackRunning, InputAggregatorInterface* target = nullptr )
        {
            CaptureTarget unused{};
            return gate.admitKey( event, playbackRunning, target != nullptr ? *target : unused, nullptr );
        }

        [[nodiscard]] bool AdmitButton( DeviceInputGate& gate, const MouseButtonEvent& event, const bool playbackRunning, InputAggregatorInterface* target = nullptr )
        {
            CaptureTarget unused{};
            return gate.admitMouseButton( event, playbackRunning, target != nullptr ? *target : unused, nullptr );
        }

        [[nodiscard]] std::string ParseError( const std::string_view text )
        {
            InputScript script{};
            std::string error;
            INFO( text );
            CHECK_FALSE( ParseInputScript( text, script, error ) );
            return error;
        }

        [[nodiscard]] std::string SecondsText( const D64 ticks )
        {
            return fmt::format( "{:.6f}", ticks / TICKS_PER_SECOND );
        }

        [[nodiscard]] vector<RecordedInputEvent> EventsInOrder( const InputScript& script )
        {
            vector<RecordedInputEvent> events;
            for ( const InputScriptOp& op : script._ops )
            {
                if ( op._type == InputScriptOpType::EVENT )
                {
                    events.push_back( script._events[op._value] );
                }
            }
            return events;
        }

        constexpr U16 LCTRL = to_base( KeyModifier::LCTRL );
        constexpr U16 LSHIFT = to_base( KeyModifier::LSHIFT );
    } // namespace

    TEST_CASE( "Input scripts compile statements into events on ticks", "[input][input_script]" )
    {
        const InputScript script = Parse( "inputscript 1\n"
                                          "# comment line\n"
                                          "TICK-RATE " + std::to_string( TICKS_PER_SECOND ) + "\n"
                                          "window 1280 720\n"
                                          "start mid-session\n"
                                          "\n"
                                          "Press w   # trailing comment\n"
                                          "wait 2 ticks\n"
                                          "release W\n"
                                          "tap mouse:RIGHT\n"
                                          "move 10.5 20 -1.25 3\n"
                                          "wheel 0 -2\n"
                                          "press Left_Ctrl\n"
                                          "press F mods=LCtrl,LShift\n" );

        CHECK( script._windowWidth == 1280u );
        CHECK( script._windowHeight == 720u );
        CHECK( script._startsMidSession );
        CHECK( script._durationTicks == 2u );

        const vector<RecordedInputEvent> events = EventsInOrder( script );
        REQUIRE( events.size() == 8u );
        CHECK( events[0]._type == RecordedInputType::KEY );
        CHECK( events[0]._code == to_base( KeyCode::KC_W ) );
        CHECK( events[0]._tick == 0u );
        CHECK( events[1]._state == InputState::RELEASED );
        CHECK( events[1]._tick == 2u );
        // A button without at= happens at the window centre until something moves the cursor
        CHECK( events[2]._type == RecordedInputType::MOUSE_BUTTON );
        CHECK( events[2]._code == to_base( MouseButton::MB_Right ) );
        CHECK( events[2]._absX == 640 * INPUT_COORDINATE_SCALE );
        CHECK( events[3]._state == InputState::RELEASED );
        CHECK( events[3]._tick == 2u );
        CHECK( events[4]._absX == 10'500 );
        CHECK( events[4]._absY == 20'000 );
        CHECK( events[4]._relX == -1'250 );
        CHECK( events[4]._relY == 3'000 );
        CHECK( events[5]._wheelY == -2 );
        CHECK( events[6]._modMask == LCTRL );
        CHECK( events[7]._modMask == ( LCTRL | LSHIFT ) );
    }

    TEST_CASE( "Input scripts reject bad lines by number and leave the output unchanged", "[input][input_script]" )
    {
        struct Rejection
        {
            std::string_view _text;
            std::string_view _expected;
        };

        const std::string tickRateMismatch = "inputscript 1\ntick-rate " + std::to_string( TICKS_PER_SECOND + 1u ) + "\n";
        std::string tooDeep = "inputscript 1\n";
        for ( size_t i = 0u; i <= Config::InputRecording::MAX_REPEAT_DEPTH; ++i )
        {
            tooDeep += "repeat 2\n";
        }

        const std::array rejections{
            Rejection{ "press W\n", "line 1:" },
            Rejection{ "inputscript 2\n", "line 1:" },
            Rejection{ "", "no 'inputscript 1' header" },
            Rejection{ "inputscript 1\npress NotAKey\n", "line 2: unknown key" },
            Rejection{ "inputscript 1\n\npress mouse:Thumb\n", "line 3: unknown mouse button" },
            Rejection{ "inputscript 1\nwait soon\n", "line 2:" },
            Rejection{ "inputscript 1\nwait -1\n", "line 2:" },
            Rejection{ "inputscript 1\nwait 3 frames\n", "line 2:" },
            Rejection{ "inputscript 1\nmove 1 2 3\n", "line 2:" },
            Rejection{ "inputscript 1\nmove 1.2345 0 0 0\n", "line 2:" },
            Rejection{ "inputscript 1\nwheel 0.5 1\n", "line 2:" },
            Rejection{ "inputscript 1\nrepeat 2\npress W\n", "line 2: 'repeat' has no matching 'end'" },
            Rejection{ "inputscript 1\nend\n", "line 2: 'end' without 'repeat'" },
            Rejection{ "inputscript 1\nrepeat 0\nend\n", "line 2:" },
            Rejection{ tooDeep, "nest deeper" },
            Rejection{ tickRateMismatch, "line 2: tick-rate" },
            Rejection{ "inputscript 1\njump\n", "line 2: unknown keyword 'jump'" },
            Rejection{ "inputscript 1\npress W\nwindow 640 480\n", "line 3:" },
            Rejection{ "inputscript 1\nwindow 640 480\nwindow 640 480\n", "line 3:" },
            Rejection{ "inputscript 1\nlook yaw 10\n", "line 2: 'look yaw/pitch' needs a 'look-scale' header" },
            Rejection{ "inputscript 1\nlook-scale 0.1\nlook yaw 10 counts 1 1\n", "line 3:" },
            Rejection{ "inputscript 1\npress W mods=LCtrl,Hyper\n", "line 2:" },
            Rejection{ "inputscript 1\nrelease W autorepeat\n", "line 2:" },
            Rejection{ "inputscript 1\npress W at=1,1\n", "line 2:" },
            Rejection{ "inputscript 1\npress W dev=x\n", "line 2:" },
        };

        for ( const Rejection& rejection : rejections )
        {
            INFO( rejection._text );
            InputScript script{};
            script._durationTicks = 1234u;
            script._windowWidth = 7u;
            std::string error;
            CHECK_FALSE( ParseInputScript( rejection._text, script, error ) );
            INFO( error );
            CHECK( error.find( rejection._expected ) != std::string::npos );
            CHECK( script._durationTicks == 1234u );
            CHECK( script._windowWidth == 7u );
            CHECK( script._ops.empty() );
        }
    }

    TEST_CASE( "Input script waits round seconds to the nearest tick", "[input][input_script]" )
    {
        CHECK( Parse( "inputscript 1\nwait " + SecondsText( 10.4 ) + "\n" )._durationTicks == 10u );
        CHECK( Parse( "inputscript 1\nwait " + SecondsText( 10.6 ) + "\n" )._durationTicks == 11u );
        CHECK( Parse( "inputscript 1\nwait 0\n" )._durationTicks == 0u );
        CHECK( Parse( "inputscript 1\nwait 3 ticks\nwait 2 TICKS\n" )._durationTicks == 5u );
        CHECK( Parse( "inputscript 1\nrepeat 3\nrepeat 2\nwait 1 ticks\nend\nend\n" )._durationTicks == 6u );
    }

    TEST_CASE( "Input script look moves spread counts evenly with an exact total", "[input][input_script]" )
    {
        const InputScript counts = Parse( "inputscript 1\nlook counts 10 -7 over " + SecondsText( 4.0 ) + "\n" );
        CHECK( counts._durationTicks == 4u );

        const vector<RecordedInputEvent> moves = EventsInOrder( counts );
        REQUIRE( moves.size() == 4u );
        I32 totalX = 0;
        I32 totalY = 0;
        for ( size_t i = 0u; i < moves.size(); ++i )
        {
            CHECK( moves[i]._tick == i );
            CHECK( moves[i]._type == RecordedInputType::MOUSE_MOVE );
            // 10 counts over 4 ticks is 2 or 3 per tick; -7 is -1 or -2
            CHECK( std::abs( moves[i]._relX / INPUT_COORDINATE_SCALE ) >= 2 );
            CHECK( std::abs( moves[i]._relX / INPUT_COORDINATE_SCALE ) <= 3 );
            CHECK( std::abs( moves[i]._relY / INPUT_COORDINATE_SCALE ) >= 1 );
            CHECK( std::abs( moves[i]._relY / INPUT_COORDINATE_SCALE ) <= 2 );
            totalX += moves[i]._relX;
            totalY += moves[i]._relY;
        }
        CHECK( totalX == 10 * INPUT_COORDINATE_SCALE );
        CHECK( totalY == -7 * INPUT_COORDINATE_SCALE );

        // 0.5 degrees per count: 10 degrees right and 5 up are 20 and -10 counts, on one tick without 'over'
        const vector<RecordedInputEvent> angles = EventsInOrder( Parse( "inputscript 1\nlook-scale 0.5\nlook yaw 10 pitch -5\n" ) );
        REQUIRE( angles.size() == 1u );
        CHECK( angles[0]._relX == 20 * INPUT_COORDINATE_SCALE );
        CHECK( angles[0]._relY == -10 * INPUT_COORDINATE_SCALE );

        // Fewer counts than ticks leaves ticks without motion but keeps the time
        const InputScript sparse = Parse( "inputscript 1\nlook counts 2 0 over " + SecondsText( 5.0 ) + "\n" );
        CHECK( sparse._durationTicks == 5u );
        CHECK( EventsInOrder( sparse ).size() == 2u );
    }

    TEST_CASE( "Written input scripts parse back to the same events and text", "[input][input_script]" )
    {
        const InputScript authored = Parse( "inputscript 1\n"
                                            "window 1920 1080\n"
                                            "start mid-session\n"
                                            "look-scale 0.25\n"
                                            "press Left_Shift\n"
                                            "press W mods=LShift,Num\n"
                                            "press W autorepeat\n"
                                            "wait 0.1\n"
                                            "repeat 2\n"
                                            "  tap Space dev=2\n"
                                            "  look yaw 3 pitch -1.5 over 0.2\n"
                                            "end\n"
                                            "move 100.125 200 0.5 -0.001 dev=7\n"
                                            "press mouse:Left at=5,6.5\n"
                                            "wheel 1 -1\n"
                                            "wheel 0 0 amount=0.25,-0.5\n"
                                            "release mouse:Left mods=none\n"
                                            "release W\n"
                                            "release Left_Shift\n"
                                            "press Keypad_+\n"
                                            "release Keypad_+\n"
                                            "wait 3 ticks\n" );

        const std::string written = WriteInputScript( authored );
        INFO( written );
        const InputScript reparsed = Parse( written );
        CHECK( WriteInputScript( reparsed ) == written );
        CHECK( EventsInOrder( reparsed ) == EventsInOrder( authored ) );
        CHECK( reparsed._durationTicks == authored._durationTicks );
        CHECK( reparsed._startsMidSession );
        CHECK( written.find( "wait 3 ticks\n" ) != std::string::npos );
        CHECK( written.find( "wait 0." ) == std::string::npos );
        // A wheel amount is written only where it differs from the whole ticks
        CHECK( written.find( "wheel 1 -1\n" ) != std::string::npos );
        CHECK( written.find( "wheel 0 0 amount=0.25,-0.5\n" ) != std::string::npos );
    }

    TEST_CASE( "Every recorded input type has a reader and a writer case", "[input][input_script]" )
    {
        for ( U8 type = 0u; type < to_base( RecordedInputType::COUNT ); ++type )
        {
            INFO( "RecordedInputType " << to_U32( type ) << " has no .inputscript reader or writer case" );
            RecordedInputEvent event{};
            event._type = static_cast<RecordedInputType>( type );
            switch ( event._type )
            {
                case RecordedInputType::KEY:
                {
                    event._code = to_base( KeyCode::KC_A );
                    event._modMask = to_base( KeyModifier::CAPS );
                } break;
                case RecordedInputType::MOUSE_BUTTON:
                {
                    event._code = to_base( MouseButton::MB_Middle );
                    event._absX = 1'500;
                    event._absY = -2'250;
                } break;
                case RecordedInputType::MOUSE_MOVE:
                {
                    event._absX = 1'500;
                    event._absY = -2'250;
                    event._relX = 4'000;
                    event._relY = -1;
                } break;
                case RecordedInputType::MOUSE_WHEEL:
                {
                    event._wheelX = 3;
                    event._wheelY = -4;
                    event._absX = 1'500;
                    event._absY = -2'250;
                    event._wheelAmountX = 2500;
                    event._wheelAmountY = -4000;
                } break;
                case RecordedInputType::COUNT:
                default: break;
            }
            event._deviceIndex = 5u;

            InputScript script{};
            script._events.push_back( event );
            script._ops.push_back( { 0u, InputScriptOpType::EVENT } );

            InputScript parsed{};
            std::string error;
            const bool isParsed = ParseInputScript( WriteInputScript( script ), parsed, error );
            INFO( error );
            CHECK( isParsed );
            REQUIRE( parsed._events.size() == 1u );
            CHECK( parsed._events[0] == event );
        }
    }

    TEST_CASE( "Every named key round-trips through its input script name", "[input][input_script]" )
    {
        size_t named = 0u;
        for ( U32 code = 1u; code <= U8_MAX; ++code )
        {
            const KeyCode key = static_cast<KeyCode>( code );
            if ( SDLKeyCodeFromKey( key ) == SDLK_UNKNOWN )
            {
                continue;
            }
            const std::string name = ScriptKeyName( key );
            INFO( "KeyCode " << code << " name '" << name << "'" );
            REQUIRE_FALSE( name.empty() );
            CHECK( name.find_first_of( " \t#" ) == std::string::npos );
            CHECK( ScriptKeyFromName( name ) == key );
            ++named;
        }
        CHECK( named > 100u );
        CHECK( ScriptKeyFromName( "left_ctrl" ) == KeyCode::KC_LCONTROL );
        CHECK( ScriptKeyFromName( "NotAKey" ) == KeyCode::KC_UNASSIGNED );
    }

    TEST_CASE( "Input scripts save and load through FileManagement", "[input][input_script]" )
    {
        const InputScript script = Parse( "inputscript 1\nwindow 800 600\npress Q\nwait 4 ticks\nrelease Q\n" );
        const ResourcePath directory = getTemporaryDirectory() / "DivideInputScriptTests";
        constexpr std::string_view fileName = "roundtrip.inputscript";

        std::string error;
        REQUIRE( SaveInputScript( script, directory, fileName, error ) );
        InputScript loaded{};
        CHECK( LoadInputScript( directory, fileName, loaded, error ) );
        CHECK( WriteInputScript( loaded ) == WriteInputScript( script ) );
        CHECK_FALSE( LoadInputScript( directory, "missing.inputscript", loaded, error ) );

        CHECK( deleteFile( directory, fileName ) == FileError::NONE );
        CHECK( removeDirectory( directory ) == FileError::NONE );
    }

    TEST_CASE( "Input recordings stamp events with the first tick that sees them", "[input][input_recording]" )
    {
        InputRecorder recorder{};
        InputRecorder::StartParams params{};
        params._tick = 100u;
        REQUIRE( recorder.start( params ) );
        CHECK_FALSE( recorder.start( params ) );

        // Two frames that ran no tick, then a frame that ran three
        recorder.observeKey( Key( KeyCode::KC_W, InputState::PRESSED ), 100u );
        recorder.observeKey( Key( KeyCode::KC_A, InputState::PRESSED ), 100u );
        recorder.observeKey( Key( KeyCode::KC_A, InputState::RELEASED ), 103u );
        recorder.observeKey( Key( KeyCode::KC_W, InputState::RELEASED ), 110u );

        InputScript script{};
        InputRecordingStats stats{};
        REQUIRE( recorder.stop( 115u, nullptr, script, stats ) );
        CHECK_FALSE( recorder.isRecording() );
        CHECK( stats._eventCount == 4u );
        CHECK_FALSE( stats._stoppedEarly );
        CHECK( script._durationTicks == 15u );

        const vector<RecordedInputEvent> events = EventsInOrder( script );
        REQUIRE( events.size() == 4u );
        CHECK( events[0]._tick == 0u );
        CHECK( events[1]._tick == 0u );
        CHECK( events[2]._tick == 3u );
        CHECK( events[3]._tick == 10u );

        // The text form keeps the ticks, including the time after the last event
        const InputScript reparsed = Parse( WriteInputScript( script ) );
        CHECK( EventsInOrder( reparsed ) == events );
        CHECK( reparsed._durationTicks == 15u );
    }

    TEST_CASE( "Input recordings start and stop around the hotkey chord", "[input][input_recording]" )
    {
        RecordingHotkey hotkey{};
        hotkey._key = KeyCode::KC_F9;
        hotkey._needsCtrl = true;
        hotkey._needsShift = true;

        CHECK( hotkey.matches( Key( KeyCode::KC_F9, InputState::PRESSED, LCTRL | to_base( KeyModifier::RSHIFT ) ) ) );
        CHECK_FALSE( hotkey.matches( Key( KeyCode::KC_F9, InputState::PRESSED, LCTRL ) ) );
        CHECK_FALSE( hotkey.matches( Key( KeyCode::KC_F9, InputState::PRESSED, LCTRL | LSHIFT, true ) ) );
        CHECK_FALSE( hotkey.matches( Key( KeyCode::KC_F9, InputState::RELEASED, LCTRL | LSHIFT ) ) );

        InputRecorder recorder{};
        recorder.observeKey( Key( KeyCode::KC_D, InputState::PRESSED ), 0u );
        recorder.observeKey( Key( KeyCode::KC_LCONTROL, InputState::PRESSED, LCTRL ), 0u );
        recorder.observeKey( Key( KeyCode::KC_LSHIFT, InputState::PRESSED, LCTRL | LSHIFT ), 0u );

        InputRecorder::StartParams params{};
        params._tick = 10u;
        params._hotkey = &hotkey;
        params._midSession = true;
        REQUIRE( recorder.start( params ) );

        // The chord's repeats and releases belong to the hotkey that started the recording
        recorder.observeKey( Key( KeyCode::KC_LSHIFT, InputState::PRESSED, LCTRL | LSHIFT, true ), 10u );
        recorder.observeKey( Key( KeyCode::KC_LSHIFT, InputState::RELEASED, LCTRL ), 11u );
        recorder.observeKey( Key( KeyCode::KC_LCONTROL, InputState::RELEASED ), 11u );
        recorder.observeKey( Key( KeyCode::KC_SPACE, InputState::PRESSED ), 12u );
        recorder.observeKey( Key( KeyCode::KC_SPACE, InputState::RELEASED ), 13u );
        // Pressed again later, a chord modifier is ordinary input
        recorder.observeKey( Key( KeyCode::KC_LSHIFT, InputState::PRESSED, LSHIFT ), 14u );
        recorder.observeKey( Key( KeyCode::KC_LSHIFT, InputState::RELEASED ), 15u );
        recorder.observeKey( Key( KeyCode::KC_RCONTROL, InputState::PRESSED, to_base( KeyModifier::RCTRL ) ), 20u );
        recorder.observeKey( Key( KeyCode::KC_RSHIFT, InputState::PRESSED, to_base( KeyModifier::RCTRL ) | to_base( KeyModifier::RSHIFT ) ), 20u );

        InputScript script{};
        InputRecordingStats stats{};
        REQUIRE( recorder.stop( 21u, &hotkey, script, stats ) );
        CHECK( script._startsMidSession );

        const vector<RecordedInputEvent> events = EventsInOrder( script );
        REQUIRE( events.size() == 6u );
        CHECK( events[0]._code == to_base( KeyCode::KC_D ) );
        CHECK( events[0]._state == InputState::PRESSED );
        CHECK( events[0]._tick == 0u );
        CHECK( events[1]._code == to_base( KeyCode::KC_SPACE ) );
        CHECK( events[2]._code == to_base( KeyCode::KC_SPACE ) );
        CHECK( events[3]._code == to_base( KeyCode::KC_LSHIFT ) );
        CHECK( events[4]._code == to_base( KeyCode::KC_LSHIFT ) );
        // D is still held, so the recording releases it on the stop tick
        CHECK( events[5]._code == to_base( KeyCode::KC_D ) );
        CHECK( events[5]._state == InputState::RELEASED );
        CHECK( events[5]._tick == 11u );
        CHECK( WriteInputScript( script ).find( "start mid-session\n" ) != std::string::npos );
    }

    TEST_CASE( "Input recordings release held keys and buttons when they stop", "[input][input_recording]" )
    {
        InputRecorder recorder{};
        CaptureTarget target{};
        target._recorder = &recorder;

        InputRecorder::StartParams params{};
        params._windowWidth = 800u;
        params._windowHeight = 600u;
        REQUIRE( recorder.start( params ) );

        // The person still holds the button and the key when the recording stops
        InputPlayer player{};
        REQUIRE( player.start( Parse( "inputscript 1\nmove 300 200 0 0\npress mouse:Right\npress E\nwait 9 ticks\n" ), 0u, 0u, 0u ) == InputPlaybackError::NONE );
        player.update( 0u, target, nullptr );
        REQUIRE( target._delivered.size() == 3u );

        InputScript script{};
        InputRecordingStats stats{};
        REQUIRE( recorder.stop( 4u, nullptr, script, stats ) );
        CHECK( script._windowWidth == 800u );

        const vector<RecordedInputEvent> events = EventsInOrder( script );
        REQUIRE( events.size() == 5u );
        CHECK( events[3]._type == RecordedInputType::KEY );
        CHECK( events[3]._code == to_base( KeyCode::KC_E ) );
        CHECK( events[3]._state == InputState::RELEASED );
        CHECK( events[3]._tick == 4u );
        CHECK( events[4]._type == RecordedInputType::MOUSE_BUTTON );
        CHECK( events[4]._state == InputState::RELEASED );
        CHECK( events[4]._absX == 300 * INPUT_COORDINATE_SCALE );
        CHECK( events[4]._tick == 4u );
    }

    TEST_CASE( "Input recordings stop at capacity and keep what they captured", "[input][input_recording]" )
    {
        InputRecorder recorder{};
        InputRecorder::StartParams params{};
        params._capacity = 3u;
        REQUIRE( recorder.start( params ) );

        const std::array keys{ KeyCode::KC_1, KeyCode::KC_2, KeyCode::KC_3, KeyCode::KC_4, KeyCode::KC_5 };
        for ( size_t i = 0u; i < keys.size(); ++i )
        {
            recorder.observeKey( Key( keys[i], InputState::PRESSED ), i );
            CHECK( recorder.isFull() == ( i >= 3u ) );
        }
        recorder.observeUnsupported();

        InputScript script{};
        InputRecordingStats stats{};
        REQUIRE( recorder.stop( 5u, nullptr, script, stats ) );
        CHECK( stats._stoppedEarly );
        CHECK( stats._skippedEvents == 1u );

        const vector<RecordedInputEvent> events = EventsInOrder( script );
        REQUIRE( events.size() == 6u );
        for ( size_t i = 0u; i < 3u; ++i )
        {
            CHECK( events[i]._code == to_base( keys[i] ) );
            CHECK( events[i]._state == InputState::PRESSED );
            CHECK( events[i]._tick == i );
            CHECK( events[3u + i]._state == InputState::RELEASED );
            CHECK( events[3u + i]._code == to_base( keys[i] ) );
        }
    }

    TEST_CASE( "Input playback delivers due events in order and releases held input at the end", "[input][input_playback]" )
    {
        CaptureTarget target{};
        InputPlayer player{};
        const InputScript script = Parse( "inputscript 1\n"
                                          "window 640 480\n"
                                          "press W\n"
                                          "press mouse:Left at=10,20.5\n"
                                          "wait 2 ticks\n"
                                          "release W\n"
                                          "move 30 40 1.5 -2\n"
                                          "wheel 0 3\n"
                                          "wait 1 ticks\n" );
        CHECK( player.start( script, 50u, 800u, 600u ) == InputPlaybackError::WINDOW_SIZE_MISMATCH );
        CHECK( player.state() == InputPlaybackState::ERROR );
        CHECK_FALSE( player.isRunning() );

        REQUIRE( player.start( script, 50u, 640u, 480u ) == InputPlaybackError::NONE );
        CHECK( player.start( script, 50u, 640u, 480u ) == InputPlaybackError::BUSY );
        for ( target._tick = 48u; target._tick < 60u; ++target._tick )
        {
            player.update( target._tick, target, nullptr );
        }
        CHECK( player.state() == InputPlaybackState::FINISHED );

        const vector<DeliveredInput>& delivered = target._delivered;
        REQUIRE( delivered.size() == 6u );
        CHECK( delivered[0]._tick == 50u );
        CHECK( delivered[0]._code == to_base( KeyCode::KC_W ) );
        CHECK( delivered[1]._tick == 50u );
        CHECK( delivered[1]._type == RecordedInputType::MOUSE_BUTTON );
        CHECK( delivered[1]._absX == 10.f );
        CHECK( delivered[1]._absY == 20.5f );
        CHECK( delivered[2]._tick == 52u );
        CHECK( delivered[2]._state == InputState::RELEASED );
        CHECK( delivered[3]._tick == 52u );
        CHECK( delivered[3]._relX == 1.5f );
        CHECK( delivered[3]._relY == -2.f );
        CHECK( delivered[4]._type == RecordedInputType::MOUSE_WHEEL );
        CHECK( delivered[4]._wheelY == 3 );
        // The script ends one tick later still holding the left button
        CHECK( delivered[5]._tick == 53u );
        CHECK( delivered[5]._type == RecordedInputType::MOUSE_BUTTON );
        CHECK( delivered[5]._state == InputState::RELEASED );
        CHECK( delivered[5]._absX == 30.f );
    }

    TEST_CASE( "Stopping input playback early releases what the script holds", "[input][input_playback]" )
    {
        CaptureTarget target{};
        InputPlayer player{};
        REQUIRE( player.start( Parse( "inputscript 1\npress Left_Shift\npress D\nwait 100 ticks\nrelease D\n" ), 0u, 0u, 0u ) == InputPlaybackError::NONE );
        player.update( 0u, target, nullptr );
        player.update( 1u, target, nullptr );
        REQUIRE( target._delivered.size() == 2u );
        CHECK( target._delivered[1]._modMask == LSHIFT );

        player.stop( target, nullptr );
        CHECK( player.state() == InputPlaybackState::STOPPED );
        REQUIRE( target._delivered.size() == 4u );
        CHECK( target._delivered[2]._state == InputState::RELEASED );
        CHECK( target._delivered[3]._state == InputState::RELEASED );
        // Releases leave the modifier mask without the key they release
        CHECK( target._delivered[3]._modMask == 0u );

        player.update( 200u, target, nullptr );
        CHECK( target._delivered.size() == 4u );
    }

    TEST_CASE( "Input scripts bound repeat expansion that adds no ops", "[input][input_script]" )
    {
        // Eight nested repeats of 10000 visit about 10^32 lines; the parse must give up with a line number instead
        std::string nestedWaits = "inputscript 1\n";
        std::string nestedEmpty = "inputscript 1\n";
        std::string nestedZeroWaits = "inputscript 1\n";
        for ( size_t depth = 0u; depth < Config::InputRecording::MAX_REPEAT_DEPTH; ++depth )
        {
            nestedWaits += "repeat 10000\n";
            nestedEmpty += "repeat 10000\n";
            nestedZeroWaits += "repeat 10000\n";
        }
        nestedWaits += "wait 1 ticks\n";
        nestedZeroWaits += "wait 0\n";
        for ( size_t depth = 0u; depth < Config::InputRecording::MAX_REPEAT_DEPTH; ++depth )
        {
            nestedWaits += "end\n";
            nestedEmpty += "end\n";
            nestedZeroWaits += "end\n";
        }

        for ( const std::string& text : { nestedWaits, nestedEmpty, nestedZeroWaits } )
        {
            const std::string error = ParseError( text );
            CHECK( error.starts_with( "line " ) );
            CHECK( error.find( "steps of repeated lines and look ticks" ) != std::string::npos );
        }

        // Scanning one long line again and again costs as much as many short ones
        for ( const std::string& filler : { std::string( 1'000'000u, ' ' ), "#" + std::string( 1'000'000u, 'x' ) } )
        {
            const std::string error = ParseError( "inputscript 1\nrepeat 10000\nrepeat 10000\n" + filler + "\nend\nend\n" );
            CHECK( error.starts_with( "line 4:" ) );
            CHECK( error.find( "steps of repeated lines and look ticks" ) != std::string::npos );

            const InputScript once = Parse( "inputscript 1\n" + filler + "\nwait 1 ticks\n" );
            CHECK( once._durationTicks == 1u );
        }

        // Large repeats that stay within the budget still compile
        const InputScript script = Parse( "inputscript 1\nrepeat 10000\nrepeat 10\nwait 1 ticks\nend\nend\n" );
        CHECK( script._durationTicks == 100000u );
    }

    TEST_CASE( "Input script look moves reject angles and counts outside the count limit", "[input][input_script]" )
    {
        CHECK( ParseError( "inputscript 1\nlook-scale 1e-38\nlook yaw 3e38 pitch 0\n" ).starts_with( "line 3:" ) );
        CHECK( ParseError( "inputscript 1\nlook-scale 1e-30\nlook yaw 0 pitch -1\n" ).starts_with( "line 3:" ) );
        CHECK( ParseError( "inputscript 1\nlook counts -9223372036854775808 0\n" ).starts_with( "line 2:" ) );
        CHECK( ParseError( "inputscript 1\nlook counts 0 9223372036854775807 over 3600\n" ).starts_with( "line 2:" ) );

        const InputScript script = Parse( "inputscript 1\nlook counts -1000000 1000000 over 2\n" );
        I64 totalX = 0;
        I64 totalY = 0;
        for ( const RecordedInputEvent& event : script._events )
        {
            totalX += event._relX / INPUT_COORDINATE_SCALE;
            totalY += event._relY / INPUT_COORDINATE_SCALE;
        }
        CHECK( totalX == -1000000 );
        CHECK( totalY == 1000000 );
    }

    TEST_CASE( "Input scripts ignore a UTF-8 byte order mark before the header", "[input][input_script]" )
    {
        const InputScript script = Parse( "\xEF\xBB\xBFinputscript 1\npress Q\n" );
        REQUIRE( script._events.size() == 1u );
        CHECK( script._events[0]._code == to_base( KeyCode::KC_Q ) );
        CHECK( ParseError( "inputscript 1\n\xEF\xBB\xBFpress Q\n" ).starts_with( "line 2:" ) );
    }

    TEST_CASE( "Key modifier masks follow SDL modifiers and modifier keys", "[input]" )
    {
        CHECK( KeyModifierMaskFromSDL( SDL_KMOD_NONE ) == 0u );
        CHECK( KeyModifierMaskFromSDL( SDL_KMOD_LSHIFT ) == LSHIFT );
        CHECK( KeyModifierMaskFromSDL( SDL_KMOD_LCTRL | SDL_KMOD_RALT ) == ( LCTRL | to_base( KeyModifier::RALT ) ) );
        CHECK( KeyModifierMaskFromSDL( SDL_KMOD_CAPS | SDL_KMOD_NUM | SDL_KMOD_MODE ) == LOCK_MODIFIER_MASK );
        CHECK( KeyModifierMaskFromSDL( SDL_KMOD_LGUI | SDL_KMOD_RGUI ) == ( to_base( KeyModifier::LGUI ) | to_base( KeyModifier::RGUI ) ) );

        CHECK( KeyModifierForKey( KeyCode::KC_LSHIFT ) == LSHIFT );
        CHECK( KeyModifierForKey( KeyCode::KC_RCONTROL ) == to_base( KeyModifier::RCTRL ) );
        CHECK( KeyModifierForKey( KeyCode::KC_LMENU ) == to_base( KeyModifier::LALT ) );
        CHECK( KeyModifierForKey( KeyCode::KC_RWIN ) == to_base( KeyModifier::RGUI ) );
        CHECK( KeyModifierForKey( KeyCode::KC_W ) == 0u );
        CHECK( KeyModifierForKey( KeyCode::KC_CAPITAL ) == 0u );
    }

    TEST_CASE( "Scene bindings test the modifiers an event carries", "[input]" )
    {
        PressReleaseActionCbks::Entry plain{};
        CHECK( plain.modifiersHeld( 0u ) );
        CHECK( plain.modifiersHeld( LSHIFT ) );

        PressReleaseActionCbks::Entry ctrlBinding{};
        ctrlBinding._modifiers.push_back( KeyCode::KC_LCONTROL );
        CHECK( ctrlBinding.modifiersHeld( LCTRL ) );
        CHECK( ctrlBinding.modifiersHeld( LCTRL | LSHIFT | to_base( KeyModifier::CAPS ) ) );
        CHECK_FALSE( ctrlBinding.modifiersHeld( 0u ) );
        CHECK_FALSE( ctrlBinding.modifiersHeld( to_base( KeyModifier::RCTRL ) ) );

        ctrlBinding._modifiers.push_back( KeyCode::KC_RSHIFT );
        CHECK_FALSE( ctrlBinding.modifiersHeld( LCTRL ) );
        CHECK( ctrlBinding.modifiersHeld( LCTRL | to_base( KeyModifier::RSHIFT ) ) );
    }

    TEST_CASE( "Releases made up for held input still run the release action of a modifier binding", "[input][input_playback]" )
    {
        U32 presses = 0u;
        U32 releases = 0u;
        PressReleaseActionCbks binding{};
        PressReleaseActionCbks::Entry& entry = binding._entries.emplace_back();
        entry._modifiers.push_back( KeyCode::KC_LCONTROL );
        entry._actions[to_base( PressReleaseActions::Action::PRESS )].push_back( [&presses]( InputParams ) { ++presses; } );
        entry._actions[to_base( PressReleaseActions::Action::RELEASE )].push_back( [&releases]( InputParams ) { ++releases; } );

        CaptureTarget target{};
        target._onDelivered = [&binding]( const DeliveredInput& input )
        {
            if ( input._type == RecordedInputType::MOUSE_BUTTON )
            {
                const bool ran = binding.run( InputParams{ InputDeviceType::MOUSE, input._deviceIndex, input._code }, input._modMask, input._state == InputState::PRESSED );
                CHECK( ran );
            }
        };

        SECTION( "At the end of a playback" )
        {
            InputPlayer player{};
            REQUIRE( player.start( Parse( "inputscript 1\npress Left_Ctrl\npress mouse:Left\nwait 1 ticks\n" ), 0u, 0u, 0u ) == InputPlaybackError::NONE );
            player.update( 0u, target, nullptr );
            CHECK( presses == 1u );
            player.update( 1u, target, nullptr );
        }
        SECTION( "When a playback starts over live input" )
        {
            DeviceInputGate gate{};
            CHECK( AdmitKey( gate, Key( KeyCode::KC_LCONTROL, InputState::PRESSED, LCTRL ), false ) );
            CHECK( AdmitButton( gate, Button( MouseButton::MB_Left, InputState::PRESSED, 0u, LCTRL ), false ) );
            gate.releaseHeld( target, nullptr );
        }
        CHECK( releases == 1u );
        REQUIRE( target._delivered.size() >= 2u );
        CHECK( target._delivered[target._delivered.size() - 2u]._modMask == LCTRL );
        CHECK( target._delivered.back()._code == to_base( KeyCode::KC_LCONTROL ) );
        CHECK( target._delivered.back()._modMask == 0u );
    }

    TEST_CASE( "Input recordings leave out mouse input from other windows", "[input][input_recording]" )
    {
        InputRecorder recorder{};
        CaptureTarget target{};
        target._recorder = &recorder;
        // Held in another window before the recording starts
        recorder.observeMouseButton( Button( MouseButton::MB_Middle, InputState::PRESSED ), 0u, false );
        REQUIRE( recorder.start( {} ) );

        InputPlayer player{};
        REQUIRE( player.start( Parse( "inputscript 1\nmove 30 40 0 0\npress mouse:Left\nwait 9 ticks\n" ), 0u, 0u, 0u ) == InputPlaybackError::NONE );
        player.update( 0u, target, nullptr );

        recorder.observeMouseMove( MouseMoveEvent{ nullptr, 0u, false }, 1u, false );
        recorder.observeMouseMove( MouseMoveEvent{ nullptr, 0u, true }, 1u, false );
        recorder.observeMouseButton( Button( MouseButton::MB_Right, InputState::PRESSED ), 1u, false );
        recorder.observeMouseButton( Button( MouseButton::MB_Right, InputState::RELEASED ), 1u );
        recorder.observeMouseButton( Button( MouseButton::MB_Left, InputState::RELEASED ), 2u, false );

        InputScript script{};
        InputRecordingStats stats{};
        REQUIRE( recorder.stop( 3u, nullptr, script, stats ) );
        CHECK( stats._skippedEvents == 4u );
        const vector<RecordedInputEvent> events = EventsInOrder( script );
        REQUIRE( events.size() == 3u );
        CHECK( events[2]._code == to_base( MouseButton::MB_Left ) );
        CHECK( events[2]._state == InputState::RELEASED );
        CHECK( events[2]._tick == 2u );
        CHECK( events[2]._absX == 30 * INPUT_COORDINATE_SCALE );
        CHECK( events[2]._absY == 40 * INPUT_COORDINATE_SCALE );
    }

    TEST_CASE( "Wheel events keep the cursor position", "[input][input_recording]" )
    {
        InputRecorder recorder{};
        CaptureTarget target{};
        target._recorder = &recorder;
        REQUIRE( recorder.start( {} ) );

        InputPlayer player{};
        REQUIRE( player.start( Parse( "inputscript 1\nmove 30 40 0 0\nwheel 0 1\nwheel 0 1 at=50.5,60\nwheel 0 1\n" ), 0u, 0u, 0u ) == InputPlaybackError::NONE );
        player.update( 0u, target, nullptr );
        REQUIRE( target._delivered.size() == 4u );
        CHECK( target._delivered[1]._absX == 30.f );
        CHECK( target._delivered[1]._absY == 40.f );
        CHECK( target._delivered[2]._absX == 50.5f );
        CHECK( target._delivered[3]._absX == 50.5f );

        InputScript script{};
        InputRecordingStats stats{};
        REQUIRE( recorder.stop( 0u, nullptr, script, stats ) );
        CHECK( WriteInputScript( script ).ends_with( "move 30 40 0 0\nwheel 0 1\nwheel 0 1 at=50.5,60\nwheel 0 1\n" ) );
    }

    TEST_CASE( "Input recordings press held modifier keys before the keys they modify", "[input][input_recording]" )
    {
        InputRecorder recorder{};
        recorder.observeKey( Key( KeyCode::KC_W, InputState::PRESSED, 0u ), 1u );
        recorder.observeKey( Key( KeyCode::KC_LSHIFT, InputState::PRESSED, LSHIFT ), 2u );
        recorder.observeMouseButton( Button( MouseButton::MB_Left, InputState::PRESSED ), 3u );
        REQUIRE( recorder.start( {} ) );

        InputScript script{};
        InputRecordingStats stats{};
        REQUIRE( recorder.stop( 1u, nullptr, script, stats ) );
        const vector<RecordedInputEvent> events = EventsInOrder( script );
        REQUIRE( events.size() == 6u );
        CHECK( events[0]._code == to_base( KeyCode::KC_LSHIFT ) );
        CHECK( events[0]._modMask == LSHIFT );
        CHECK( events[1]._code == to_base( KeyCode::KC_W ) );
        CHECK( events[1]._modMask == LSHIFT );
        CHECK( events[2]._type == RecordedInputType::MOUSE_BUTTON );
        CHECK( events[2]._modMask == LSHIFT );
        // The written form needs no explicit mods= for them
        CHECK( WriteInputScript( script ).find( "mods=" ) == std::string::npos );
    }

    TEST_CASE( "Input recordings keep precise wheel amounts", "[input][input_recording]" )
    {
        InputRecorder recorder{};
        CaptureTarget target{};
        target._recorder = &recorder;
        REQUIRE( recorder.start( {} ) );

        InputPlayer player{};
        REQUIRE( player.start( Parse( "inputscript 1\nwheel 0 0 amount=0,0.25\nwheel 0 1\n" ), 0u, 0u, 0u ) == InputPlaybackError::NONE );
        player.update( 0u, target, nullptr );
        REQUIRE( target._delivered.size() == 2u );
        CHECK( target._delivered[0]._wheelY == 0 );
        CHECK( target._delivered[0]._wheelAmountY == 0.25f );
        CHECK( target._delivered[1]._wheelAmountY == 1.f );

        InputScript script{};
        InputRecordingStats stats{};
        REQUIRE( recorder.stop( 0u, nullptr, script, stats ) );
        const std::string written = WriteInputScript( script );
        INFO( written );
        CHECK( written.find( "wheel 0 0 amount=0,0.25\n" ) != std::string::npos );
        CHECK( written.find( "wheel 0 1\n" ) != std::string::npos );
    }

    TEST_CASE( "Stopping input playback from a delivered event's callback ends delivery", "[input][input_playback]" )
    {
        CaptureTarget target{};
        InputPlayer player{};
        REQUIRE( player.start( Parse( "inputscript 1\npress A\npress B\npress C\n" ), 0u, 0u, 0u ) == InputPlaybackError::NONE );
        target._onDelivered = [&]( const DeliveredInput& input )
        {
            if ( input._code == to_base( KeyCode::KC_B ) && input._state == InputState::PRESSED )
            {
                player.stop( target, nullptr );
            }
        };
        player.update( 0u, target, nullptr );
        CHECK( player.state() == InputPlaybackState::STOPPED );

        // A and B pressed, then released once each by the stop; C is never delivered
        const vector<DeliveredInput>& delivered = target._delivered;
        REQUIRE( delivered.size() == 4u );
        CHECK( delivered[2]._code == to_base( KeyCode::KC_A ) );
        CHECK( delivered[2]._state == InputState::RELEASED );
        CHECK( delivered[3]._code == to_base( KeyCode::KC_B ) );
        CHECK( delivered[3]._state == InputState::RELEASED );

        // Stopping from the final releases of a finished playback releases nothing twice
        CaptureTarget finishing{};
        InputPlayer finishingPlayer{};
        REQUIRE( finishingPlayer.start( Parse( "inputscript 1\npress A\npress B\n" ), 0u, 0u, 0u ) == InputPlaybackError::NONE );
        finishing._onDelivered = [&]( const DeliveredInput& input )
        {
            if ( input._state == InputState::RELEASED )
            {
                finishingPlayer.stop( finishing, nullptr );
            }
        };
        finishingPlayer.update( 0u, finishing, nullptr );
        CHECK( finishingPlayer.state() == InputPlaybackState::FINISHED );
        CHECK( finishing._delivered.size() == 4u );
    }

    TEST_CASE( "The device input gate keeps held input consistent around a playback", "[input][input_playback]" )
    {
        CaptureTarget target{};
        DeviceInputGate gate{};

        // Held before the playback: W and the left button
        CHECK( AdmitKey( gate, Key( KeyCode::KC_LSHIFT, InputState::PRESSED, LSHIFT ), false ) );
        CHECK( AdmitKey( gate, Key( KeyCode::KC_W, InputState::PRESSED, LSHIFT ), false ) );
        CHECK( AdmitButton( gate, Button( MouseButton::MB_Left, InputState::PRESSED ), false ) );
        CHECK( AdmitKey( gate, Key( KeyCode::KC_E, InputState::PRESSED ), false ) );
        CHECK( AdmitKey( gate, Key( KeyCode::KC_E, InputState::RELEASED ), false ) );

        // The playback starts: consumers get releases for what is held, modifier keys last so the others carry them
        gate.releaseHeld( target, nullptr );
        REQUIRE( target._delivered.size() == 3u );
        CHECK( target._delivered[0]._code == to_base( KeyCode::KC_W ) );
        CHECK( target._delivered[0]._state == InputState::RELEASED );
        CHECK( target._delivered[0]._modMask == LSHIFT );
        CHECK( target._delivered[1]._type == RecordedInputType::MOUSE_BUTTON );
        CHECK( target._delivered[1]._state == InputState::RELEASED );
        CHECK( target._delivered[1]._modMask == LSHIFT );
        CHECK( target._delivered[2]._code == to_base( KeyCode::KC_LSHIFT ) );
        CHECK( target._delivered[2]._modMask == 0u );
        CHECK_FALSE( gate.held().any() );

        CHECK_FALSE( AdmitKey( gate, Key( KeyCode::KC_W, InputState::PRESSED, LSHIFT, true ), true ) );
        CHECK_FALSE( AdmitKey( gate, Key( KeyCode::KC_LSHIFT, InputState::RELEASED ), true ) );
        CHECK_FALSE( AdmitKey( gate, Key( KeyCode::KC_D, InputState::PRESSED ), true ) );
        CHECK_FALSE( gate.admitMouseMove( MouseMoveEvent{ nullptr, 0u, false }, true ) );

        // After it, the releases of input the consumers never saw pressed are swallowed
        CHECK_FALSE( AdmitKey( gate, Key( KeyCode::KC_D, InputState::RELEASED ), false ) );
        CHECK_FALSE( AdmitButton( gate, Button( MouseButton::MB_Left, InputState::RELEASED ), false ) );
        CHECK( gate.admitMouseMove( MouseMoveEvent{ nullptr, 0u, false }, false ) );

        // W is still down from before the playback: its next repeat reaches the consumers as a first press, and W is held as
        // usual from then on
        KeyEvent wRepeat = Key( KeyCode::KC_W, InputState::PRESSED, 0u, true );
        CHECK( gate.admitKey( wRepeat, false, target, nullptr ) );
        CHECK_FALSE( wRepeat._isRepeat );
        CHECK( gate.held()._keys.test( to_base( KeyCode::KC_W ) ) );
        KeyEvent wNextRepeat = Key( KeyCode::KC_W, InputState::PRESSED, 0u, true );
        CHECK( gate.admitKey( wNextRepeat, false, target, nullptr ) );
        CHECK( wNextRepeat._isRepeat );
        CHECK( AdmitKey( gate, Key( KeyCode::KC_W, InputState::RELEASED ), false ) );
        CHECK_FALSE( gate.swallowed().any() );

        CHECK( AdmitKey( gate, Key( KeyCode::KC_D, InputState::PRESSED ), false ) );
        CHECK( AdmitKey( gate, Key( KeyCode::KC_D, InputState::RELEASED ), false ) );
        CHECK_FALSE( gate.held().any() );
    }

    TEST_CASE( "The device input gate releases and centres gamepads for a playback", "[input][input_playback]" )
    {
        constexpr Joystick SLOT = Joystick::JOYSTICK_2;
        constexpr U32 PAD = 7u;
        constexpr U8 HELD = 3u, PRESSED_DURING = 4u, RELEASED_DURING = 5u;
        CaptureTarget target{};
        DeviceInputGate gate{};

        CHECK( gate.admitJoystick( PadAxis( SLOT, PAD, 0u, -20000 ), false ) );
        CHECK( gate.admitJoystick( PadAxis( SLOT, PAD, 1u, 20000 ), false ) );
        CHECK( gate.admitJoystick( PadAxis( SLOT, PAD, 1u, 0 ), false ) );
        CHECK( gate.admitJoystick( PadButton( SLOT, PAD, HELD, InputState::PRESSED ), false ) );
        CHECK( gate.admitJoystick( PadButton( SLOT, PAD, RELEASED_DURING, InputState::PRESSED ), false ) );

        // The playback starts: held buttons are released and only the axis left off centre is centred, all for the same pad
        gate.releaseHeld( target, nullptr );
        CHECK( target._delivered.empty() );
        REQUIRE( target._joystickEvents.size() == 3u );
        for ( const JoystickEvent& event : target._joystickEvents )
        {
            CHECK( event._joystick == SLOT );
            CHECK( event._deviceIndex == PAD );
            CHECK( event._deviceType == InputDeviceType::GAMEPAD );
        }
        CHECK( target._joystickEvents[0]._elementIndex == HELD );
        CHECK( target._joystickEvents[0]._state == InputState::RELEASED );
        CHECK( target._joystickEvents[1]._elementIndex == RELEASED_DURING );
        CHECK( target._joystickEvents[1]._state == InputState::RELEASED );
        CHECK( target._joystickEvents[2]._type == JoystickElementType::AXIS_MOVE );
        CHECK( target._joystickEvents[2]._elementIndex == 0u );
        CHECK( target._joystickEvents[2]._axisMovement[0] == 0 );
        CHECK( target._joystickEvents[2]._axisMovement[1] == Config::Input::AXIS_DEADZONE );

        CHECK_FALSE( gate.admitJoystick( PadAxis( SLOT, PAD, 0u, -30000 ), true ) );
        CHECK_FALSE( gate.admitJoystick( PadButton( SLOT, PAD, PRESSED_DURING, InputState::PRESSED ), true ) );
        CHECK_FALSE( gate.admitJoystick( PadButton( SLOT, PAD, RELEASED_DURING, InputState::RELEASED ), true ) );

        // A second playback has nothing to release: the consumers saw none of that
        target._joystickEvents.clear();
        gate.releaseHeld( target, nullptr );
        CHECK( target._joystickEvents.empty() );

        // Afterwards the releases the consumers must not see are swallowed once, and the stick acts from its next movement
        CHECK_FALSE( gate.admitJoystick( PadButton( SLOT, PAD, HELD, InputState::RELEASED ), false ) );
        CHECK_FALSE( gate.admitJoystick( PadButton( SLOT, PAD, PRESSED_DURING, InputState::RELEASED ), false ) );
        CHECK( gate.admitJoystick( PadButton( SLOT, PAD, RELEASED_DURING, InputState::PRESSED ), false ) );
        CHECK( gate.admitJoystick( PadButton( SLOT, PAD, RELEASED_DURING, InputState::RELEASED ), false ) );
        CHECK( gate.admitJoystick( PadAxis( SLOT, PAD, 0u, -10000 ), false ) );
    }

    TEST_CASE( "The device input gate forgets a gamepad that is gone", "[input][input_playback]" )
    {
        constexpr Joystick SLOT = Joystick::JOYSTICK_1;
        CaptureTarget target{};
        DeviceInputGate gate{};

        // A release for a pad that is gone would give the dead device a player again
        CHECK( gate.admitJoystick( PadAxis( SLOT, 7u, 0u, 20000 ), false ) );
        CHECK( gate.admitJoystick( PadButton( SLOT, 7u, 0u, InputState::PRESSED ), false ) );
        gate.forgetGamepad( 7u );
        gate.releaseHeld( target, nullptr );
        CHECK( target._joystickEvents.empty() );

        // Another pad in the same slot does not inherit swallowed releases
        CHECK_FALSE( gate.admitJoystick( PadButton( SLOT, 7u, 0u, InputState::PRESSED ), true ) );
        CHECK( gate.admitJoystick( PadButton( SLOT, 8u, 0u, InputState::RELEASED ), false ) );

        // Joysticks without a slot are only dropped during a playback
        CHECK( gate.admitJoystick( PadButton( Joystick::COUNT, 9u, 0u, InputState::PRESSED ), false ) );
        CHECK_FALSE( gate.admitJoystick( PadButton( Joystick::COUNT, 9u, 0u, InputState::RELEASED ), true ) );
        gate.releaseHeld( target, nullptr );
        CHECK( target._joystickEvents.empty() );
    }

    TEST_CASE( "The device input gate passes a new press whose release went missing", "[input][input_playback]" )
    {
        CaptureTarget target{};
        DeviceInputGate gate{};
        CHECK( AdmitKey( gate, Key( KeyCode::KC_Q, InputState::PRESSED ), false ) );
        gate.releaseHeld( target, nullptr );
        CHECK( target._delivered.size() == 1u );

        // Q's release never arrives (focus lost); a later first press must not be swallowed
        CHECK( AdmitKey( gate, Key( KeyCode::KC_Q, InputState::PRESSED ), false ) );
        CHECK( gate.held()._keys.test( to_base( KeyCode::KC_Q ) ) );
        CHECK_FALSE( gate.swallowed()._keys.test( to_base( KeyCode::KC_Q ) ) );
        CHECK( AdmitKey( gate, Key( KeyCode::KC_Q, InputState::RELEASED ), false ) );
    }

    TEST_CASE( "Input script look moves spend the expansion budget on every tick", "[input][input_script]" )
    {
        // 10000 passes of a look spread over 216000 ticks would loop about 10^9 times while adding no ops
        const std::string error = ParseError( "inputscript 1\nrepeat 10000\nlook counts 0 0 over 3600\nend\n" );
        CHECK( error.starts_with( "line 3:" ) );
        CHECK( error.find( "steps of repeated lines and look ticks" ) != std::string::npos );

        const InputScript script = Parse( "inputscript 1\nlook counts 0 0 over 3600\n" );
        CHECK( script._durationTicks == 3600u * TICKS_PER_SECOND );
    }

    TEST_CASE( "Input script coordinates reject long fractions", "[input][input_script]" )
    {
        CHECK( ParseError( "inputscript 1\nmove 1.1234567890123456789012 0 0 0\n" ).starts_with( "line 2:" ) );
        CHECK( ParseError( "inputscript 1\nmove 1.0000 0 0 0\n" ).starts_with( "line 2:" ) );
        CHECK( ParseError( "inputscript 1\nwheel 0 0 amount=0,0.99999999999999999999\n" ).starts_with( "line 2:" ) );
        const InputScript script = Parse( "inputscript 1\nmove 1.125 -2147483.647 0 0\n" );
        REQUIRE( script._events.size() == 1u );
        CHECK( script._events[0]._absX == 1125 );
        CHECK( script._events[0]._absY == -I32_MAX );
    }

    TEST_CASE( "Input recordings write coordinates at the script limits that parse back", "[input][input_recording]" )
    {
        // As floats, +/-2147483.647 round past the limit; the recorder must clamp them to values the parser reads
        InputRecorder recorder{};
        CaptureTarget target{};
        target._recorder = &recorder;
        REQUIRE( recorder.start( {} ) );

        InputPlayer player{};
        REQUIRE( player.start( Parse( "inputscript 1\nmove 2147483.647 -2147483.647 -2147483.647 2147483.647\n" ), 0u, 0u, 0u ) == InputPlaybackError::NONE );
        player.update( 0u, target, nullptr );

        InputScript script{};
        InputRecordingStats stats{};
        REQUIRE( recorder.stop( 0u, nullptr, script, stats ) );
        const InputScript reparsed = Parse( WriteInputScript( script ) );
        REQUIRE( reparsed._events.size() == 1u );
        CHECK( reparsed._events[0]._absX == I32_MAX );
        CHECK( reparsed._events[0]._absY == -I32_MAX );
        CHECK( reparsed._events[0]._relX == -I32_MAX );
        CHECK( reparsed._events[0]._relY == I32_MAX );
    }

    TEST_CASE( "A full input recording with every line at its widest loads back", "[input][input_recording]" )
    {
        KeyCode longestKey = KeyCode::KC_UNASSIGNED;
        for ( size_t code = 1u; code < 256u; ++code )
        {
            if ( ScriptKeyName( static_cast<KeyCode>( code ) ).size() > ScriptKeyName( longestKey ).size() )
            {
                longestKey = static_cast<KeyCode>( code );
            }
        }
        U16 allModifiers = 0u;
        for ( const KeyModifier modifier : { KeyModifier::LSHIFT, KeyModifier::RSHIFT, KeyModifier::LCTRL, KeyModifier::RCTRL, KeyModifier::LALT, KeyModifier::RALT,
                                             KeyModifier::LGUI, KeyModifier::RGUI, KeyModifier::NUM, KeyModifier::CAPS, KeyModifier::MODE } )
        {
            allModifiers |= to_base( modifier );
        }

        // Every event differs from the defaults in every option and waits a five-digit tick count before it
        constexpr size_t EVENT_COUNT = Config::InputRecording::MAX_EVENTS + Config::InputRecording::MAX_RELEASE_EVENTS;
        constexpr U32 TICKS_BETWEEN = 65000u;
        InputScript script{};
        script._windowWidth = 65535u;
        script._windowHeight = 65535u;
        script._startsMidSession = true;
        script._events.reserve( EVENT_COUNT );
        script._ops.reserve( EVENT_COUNT * 2u );
        for ( size_t i = 0u; i < EVENT_COUNT; ++i )
        {
            RecordedInputEvent event{};
            event._tick = to_U32( ( i + 1u ) * TICKS_BETWEEN );
            event._modMask = allModifiers;
            event._deviceIndex = U32_MAX - to_U32( ( i / 2u ) % 2u );
            if ( i % 2u == 0u )
            {
                event._type = RecordedInputType::KEY;
                event._code = to_U8( longestKey );
                event._state = InputState::PRESSED;
                event._isRepeat = true;
            }
            else
            {
                event._type = RecordedInputType::MOUSE_BUTTON;
                event._code = to_U8( MouseButton::MB_Button7 );
                event._state = InputState::RELEASED;
                event._absX = -I32_MAX + to_I32( ( i / 2u ) % 2u );
                event._absY = -I32_MAX;
            }
            script._ops.push_back( { TICKS_BETWEEN, InputScriptOpType::WAIT_TICKS } );
            script._ops.push_back( { to_U32( i ), InputScriptOpType::EVENT } );
            script._events.push_back( event );
        }

        const std::string text = WriteInputScript( script );
        CHECK( text.size() <= Config::InputRecording::MAX_SCRIPT_BYTES );

        // The widest event line, with the wait line before it, fits the per-event budget the load limit is sized from
        REQUIRE( text.ends_with( '\n' ) );
        size_t widestEventText = 0u;
        size_t waitLineLength = 0u;
        for ( size_t offset = 0u; offset < text.size(); )
        {
            const size_t lineEnd = text.find( '\n', offset );
            const std::string_view line{ text.data() + offset, lineEnd - offset + 1u };
            if ( line.starts_with( "wait " ) )
            {
                waitLineLength = line.size();
            }
            else
            {
                widestEventText = std::max( widestEventText, waitLineLength + line.size() );
                waitLineLength = 0u;
            }
            offset = lineEnd + 1u;
        }
        INFO( "widest event text: " << widestEventText );
        CHECK( widestEventText <= Config::InputRecording::MAX_EVENT_TEXT_BYTES );

        InputScript reparsed{};
        std::string error;
        REQUIRE( ParseInputScript( text, reparsed, error ) );
        CHECK( reparsed._events.size() == EVENT_COUNT );
        CHECK( reparsed._events.back()._deviceIndex == script._events.back()._deviceIndex );
        CHECK( reparsed._events.back()._absX == script._events.back()._absX );
    }

    TEST_CASE( "Releases made up for held input name the device that pressed it", "[input][input_playback]" )
    {
        // The gate: two mice and a keyboard hold input when a playback starts; a third mouse moved last
        CaptureTarget target{};
        DeviceInputGate gate{};
        CHECK( AdmitKey( gate, Key( KeyCode::KC_W, InputState::PRESSED, 0u, false, 5u ), false ) );
        CHECK( AdmitButton( gate, Button( MouseButton::MB_Left, InputState::PRESSED, 1u ), false ) );
        CHECK( AdmitButton( gate, Button( MouseButton::MB_Right, InputState::PRESSED, 2u ), false ) );
        CHECK( gate.admitMouseMove( MouseMoveEvent{ nullptr, 3u, false }, false ) );
        gate.releaseHeld( target, nullptr );
        REQUIRE( target._delivered.size() == 3u );
        CHECK( target._delivered[0]._deviceIndex == 5u );
        CHECK( target._delivered[1]._code == to_base( MouseButton::MB_Left ) );
        CHECK( target._delivered[1]._deviceIndex == 1u );
        CHECK( target._delivered[2]._code == to_base( MouseButton::MB_Right ) );
        CHECK( target._delivered[2]._deviceIndex == 2u );

        CaptureTarget played{};
        InputPlayer player{};
        REQUIRE( player.start( Parse( "inputscript 1\npress mouse:Left dev=1\npress mouse:Right dev=2\nmove 0 0 0 0 dev=3\n" ), 0u, 0u, 0u ) == InputPlaybackError::NONE );
        player.update( 0u, played, nullptr );
        REQUIRE( played._delivered.size() == 5u );
        CHECK( played._delivered[3]._code == to_base( MouseButton::MB_Left ) );
        CHECK( played._delivered[3]._deviceIndex == 1u );
        CHECK( played._delivered[4]._code == to_base( MouseButton::MB_Right ) );
        CHECK( played._delivered[4]._deviceIndex == 2u );

        InputRecorder recorder{};
        REQUIRE( recorder.start( {} ) );
        recorder.observeMouseButton( Button( MouseButton::MB_Left, InputState::PRESSED, 1u ), 0u );
        recorder.observeMouseButton( Button( MouseButton::MB_Right, InputState::PRESSED, 2u ), 0u );
        InputScript script{};
        InputRecordingStats stats{};
        REQUIRE( recorder.stop( 1u, nullptr, script, stats ) );
        const vector<RecordedInputEvent> events = EventsInOrder( script );
        REQUIRE( events.size() == 4u );
        CHECK( events[2]._deviceIndex == 1u );
        CHECK( events[3]._deviceIndex == 2u );
    }

    TEST_CASE( "A key pressed during a playback and held past its end comes back with its next repeat", "[input][input_playback]" )
    {
        CaptureTarget target{};
        DeviceInputGate gate{};
        CHECK_FALSE( AdmitKey( gate, Key( KeyCode::KC_K, InputState::PRESSED ), true ) );
        CHECK_FALSE( AdmitKey( gate, Key( KeyCode::KC_K, InputState::PRESSED, 0u, true ), true ) );

        KeyEvent repeat = Key( KeyCode::KC_K, InputState::PRESSED, 0u, true );
        CHECK( gate.admitKey( repeat, false, target, nullptr ) );
        CHECK_FALSE( repeat._isRepeat );
        CHECK( AdmitKey( gate, Key( KeyCode::KC_K, InputState::RELEASED ), false ) );
        CHECK_FALSE( gate.held().any() );
        CHECK_FALSE( gate.swallowed().any() );

        // A mouse button has no repeats: held through the end, its release is swallowed and it needs a new press
        CHECK_FALSE( AdmitButton( gate, Button( MouseButton::MB_Left, InputState::PRESSED ), true ) );
        CHECK_FALSE( AdmitButton( gate, Button( MouseButton::MB_Left, InputState::RELEASED ), false ) );
        CHECK( AdmitButton( gate, Button( MouseButton::MB_Left, InputState::PRESSED ), false ) );
    }

    TEST_CASE( "Modifier keys held past a playback come back with the first event that carries them", "[input][input_playback]" )
    {
        CaptureTarget target{};
        DeviceInputGate gate{};

        // Pressed during the playback on keyboards 7 and 8: no repeats follow, as on macOS and X11
        CHECK_FALSE( AdmitKey( gate, Key( KeyCode::KC_LSHIFT, InputState::PRESSED, LSHIFT, false, 7u ), true ) );
        CHECK_FALSE( AdmitKey( gate, Key( KeyCode::KC_RCONTROL, InputState::PRESSED, LSHIFT | to_base( KeyModifier::RCTRL ), false, 8u ), true ) );

        // A button event that carries LShift brings it back first, from the keyboard that pressed it
        CHECK( AdmitButton( gate, Button( MouseButton::MB_Left, InputState::PRESSED, 0u, LSHIFT ), false, &target ) );
        REQUIRE( target._delivered.size() == 1u );
        CHECK( target._delivered[0]._code == to_base( KeyCode::KC_LSHIFT ) );
        CHECK( target._delivered[0]._state == InputState::PRESSED );
        CHECK( target._delivered[0]._deviceIndex == 7u );
        CHECK( target._delivered[0]._modMask == LSHIFT );
        CHECK( gate.held()._keys.test( to_base( KeyCode::KC_LSHIFT ) ) );
        CHECK( gate.swallowed()._keys.test( to_base( KeyCode::KC_RCONTROL ) ) );

        // A key event that carries both brings back RCtrl only; LShift is already back
        CHECK( AdmitKey( gate, Key( KeyCode::KC_W, InputState::PRESSED, LSHIFT | to_base( KeyModifier::RCTRL ) ), false, &target ) );
        REQUIRE( target._delivered.size() == 2u );
        CHECK( target._delivered[1]._code == to_base( KeyCode::KC_RCONTROL ) );
        CHECK( target._delivered[1]._deviceIndex == 8u );
        CHECK( target._delivered[1]._modMask == ( LSHIFT | to_base( KeyModifier::RCTRL ) ) );
        CHECK_FALSE( gate.swallowed().any() );

        CHECK( AdmitKey( gate, Key( KeyCode::KC_RCONTROL, InputState::RELEASED, LSHIFT ), false, &target ) );
        CHECK( AdmitKey( gate, Key( KeyCode::KC_LSHIFT, InputState::RELEASED ), false, &target ) );

        // A modifier's own repeat brings it back as the event itself, with nothing delivered before it
        CHECK_FALSE( AdmitKey( gate, Key( KeyCode::KC_LSHIFT, InputState::PRESSED, LSHIFT ), true ) );
        KeyEvent shiftRepeat = Key( KeyCode::KC_LSHIFT, InputState::PRESSED, LSHIFT, true );
        CHECK( gate.admitKey( shiftRepeat, false, target, nullptr ) );
        CHECK_FALSE( shiftRepeat._isRepeat );
        CHECK( target._delivered.size() == 2u );
    }

    TEST_CASE( "A hotkey recording started after a playback leaves out the chord keys still down from it", "[input][input_recording]" )
    {
        const RecordingHotkey hotkey = DefaultRecordingHotkey();
        InputRecorder recorder{};
        CaptureTarget target{};
        target._recorder = &recorder;
        DeviceInputGate gate{};

        // Ctrl and Shift go down during a playback; once it ends, F9 starts a recording before any other event arrives
        CHECK_FALSE( AdmitKey( gate, Key( KeyCode::KC_LCONTROL, InputState::PRESSED, LCTRL ), true ) );
        CHECK_FALSE( AdmitKey( gate, Key( KeyCode::KC_LSHIFT, InputState::PRESSED, LCTRL | LSHIFT ), true ) );
        InputRecorder::StartParams params{};
        params._hotkey = &hotkey;
        params._swallowed = &gate.swallowed();
        REQUIRE( recorder.start( params ) );

        // The next event brings both back for the consumers; the recording keeps only the event itself
        KeyEvent w = Key( KeyCode::KC_W, InputState::PRESSED, LCTRL | LSHIFT );
        REQUIRE( gate.admitKey( w, false, target, nullptr ) );
        CHECK( target._delivered.size() == 2u );
        recorder.observeKey( w, 0u );
        CHECK( AdmitKey( gate, Key( KeyCode::KC_LSHIFT, InputState::RELEASED, LCTRL ), false, &target ) );
        recorder.observeKey( Key( KeyCode::KC_LSHIFT, InputState::RELEASED, LCTRL ), 1u );

        InputScript script{};
        InputRecordingStats stats{};
        REQUIRE( recorder.stop( 2u, &hotkey, script, stats ) );
        for ( const RecordedInputEvent& event : script._events )
        {
            CHECK( event._code != to_base( KeyCode::KC_LCONTROL ) );
            CHECK( event._code != to_base( KeyCode::KC_LSHIFT ) );
        }
        const vector<RecordedInputEvent> events = EventsInOrder( script );
        REQUIRE( events.size() == 2u );
        CHECK( events[0]._code == to_base( KeyCode::KC_W ) );
        CHECK( events[0]._state == InputState::PRESSED );
        CHECK( events[1]._code == to_base( KeyCode::KC_W ) );
        CHECK( events[1]._state == InputState::RELEASED );
    }
} // namespace Divide
