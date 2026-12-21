// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Core/Headers/InputRecording.h"
#include "Core/Headers/LoopTimingData.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Input/Headers/InputAggregatorInterface.h"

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
            I32 _wheelY{ 0 };
            U16 _modMask{ 0u };
            RecordedInputType _type{ RecordedInputType::COUNT };
            U8 _code{ 0u };
            InputState _state{ InputState::COUNT };
        };

        /// Captures what a player delivers and, optionally, feeds it to a recorder on the target's current tick
        class CaptureTarget final : public InputAggregatorInterface
        {
          public:
            vector<DeliveredInput> _delivered;
            InputRecorder* _recorder{ nullptr };
            U64 _tick{ 0u };

          protected:
            bool onKeyInternal( KeyEvent& argInOut ) override
            {
                _delivered.push_back( { ._tick = _tick, ._modMask = argInOut._modMask, ._type = RecordedInputType::KEY, ._code = to_U8( argInOut._key ), ._state = argInOut._state } );
                if ( _recorder != nullptr )
                {
                    _recorder->observeKey( argInOut, _tick );
                }
                return true;
            }

            bool onMouseMovedInternal( MouseMoveEvent& argInOut ) override
            {
                const MouseState& state = argInOut.state();
                _delivered.push_back( { ._tick = _tick,
                                        ._absX = state.X.abs,
                                        ._absY = state.Y.abs,
                                        ._relX = state.X.rel,
                                        ._relY = state.Y.rel,
                                        ._wheelY = state.Wheel.yTicks,
                                        ._type = argInOut._wheelEvent ? RecordedInputType::MOUSE_WHEEL : RecordedInputType::MOUSE_MOVE } );
                if ( _recorder != nullptr )
                {
                    _recorder->observeMouseMove( argInOut, _tick );
                }
                return true;
            }

            bool onMouseButtonInternal( MouseButtonEvent& argInOut ) override
            {
                _delivered.push_back( { ._tick = _tick,
                                        ._absX = argInOut.state().X.abs,
                                        ._absY = argInOut.state().Y.abs,
                                        ._modMask = argInOut.modMask(),
                                        ._type = RecordedInputType::MOUSE_BUTTON,
                                        ._code = to_U8( argInOut.button() ),
                                        ._state = argInOut.pressedState() } );
                if ( _recorder != nullptr )
                {
                    _recorder->observeMouseButton( argInOut, _tick );
                }
                return true;
            }

            bool onJoystickButtonInternal( [[maybe_unused]] JoystickEvent& argInOut ) override { return false; }
            bool onJoystickAxisMovedInternal( [[maybe_unused]] JoystickEvent& argInOut ) override { return false; }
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

        [[nodiscard]] KeyEvent Key( const KeyCode key, const InputState state, const U16 modMask = 0u, const bool isRepeat = false )
        {
            KeyEvent event{ nullptr, 0u };
            event._key = key;
            event._state = state;
            event._modMask = modMask;
            event._isRepeat = isRepeat;
            return event;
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
        // Seconds are written as whole ticks
        CHECK( written.find( "wait 0." ) == std::string::npos );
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
        // The chord pressed to stop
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
            // Only what the recording pressed is released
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
} // namespace Divide
