// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/InputRecording.h"

#include "Platform/Input/Headers/InputAggregatorInterface.h"

#include <SDL3/SDL_keyboard.h>

namespace Divide::Input
{
    namespace
    {
        constexpr size_t KEYBOARD_DEVICE = 0u;
        constexpr size_t MOUSE_DEVICE = 1u;
        /// Room kept past the capacity for the releases a stopped recording appends
        constexpr size_t RELEASE_RESERVE = 256u + to_base( MouseButton::COUNT );

        [[nodiscard]] size_t DeviceSlot( const RecordedInputType type ) noexcept
        {
            return type == RecordedInputType::KEY ? KEYBOARD_DEVICE : MOUSE_DEVICE;
        }

        [[nodiscard]] I32 ToThousandths( const F32 windowUnits ) noexcept
        {
            const D64 scaled = std::round( to_D64( windowUnits ) * INPUT_COORDINATE_SCALE );
            return to_I32( std::clamp( scaled, to_D64( std::numeric_limits<I32>::lowest() ), to_D64( I32_MAX ) ) );
        }

        [[nodiscard]] F32 ToWindowUnits( const I32 thousandths ) noexcept
        {
            return to_F32( thousandths ) / to_F32( INPUT_COORDINATE_SCALE );
        }

        [[nodiscard]] HeldInput Replay( const vector<RecordedInputEvent>& events ) noexcept
        {
            HeldInput held{};
            for ( const RecordedInputEvent& event : events )
            {
                held.apply( event );
            }
            return held;
        }

        [[nodiscard]] bool IsKeyPress( const RecordedInputEvent& event ) noexcept
        {
            return event._type == RecordedInputType::KEY && event._state == InputState::PRESSED;
        }
    } // namespace

    bool RecordingHotkey::matches( const KeyEvent& event ) const noexcept
    {
        constexpr U16 CTRL = to_base( KeyModifier::LCTRL ) | to_base( KeyModifier::RCTRL );
        constexpr U16 SHIFT = to_base( KeyModifier::LSHIFT ) | to_base( KeyModifier::RSHIFT );
        constexpr U16 ALT = to_base( KeyModifier::LALT ) | to_base( KeyModifier::RALT );

        if ( _key == KeyCode::KC_UNASSIGNED || event._key != _key || event._state != InputState::PRESSED || event._isRepeat )
        {
            return false;
        }
        return ( !_needsCtrl || ( event._modMask & CTRL ) != 0u ) &&
               ( !_needsShift || ( event._modMask & SHIFT ) != 0u ) &&
               ( !_needsAlt || ( event._modMask & ALT ) != 0u );
    }

    bool RecordingHotkey::isChordModifier( const KeyCode key ) const noexcept
    {
        switch ( key )
        {
            case KeyCode::KC_LCONTROL:
            case KeyCode::KC_RCONTROL: return _needsCtrl;
            case KeyCode::KC_LSHIFT:
            case KeyCode::KC_RSHIFT:   return _needsShift;
            case KeyCode::KC_LMENU:
            case KeyCode::KC_RMENU:    return _needsAlt;
            default: break;
        }
        return false;
    }

    bool RecordingHotkey::isChordKey( const KeyCode key ) const noexcept
    {
        return key == _key || isChordModifier( key );
    }

    RecordingHotkey DefaultRecordingHotkey() noexcept
    {
        RecordingHotkey hotkey{};
        hotkey._key = KeyCodeByName( Config::InputRecording::HOTKEY_KEY_NAME );
        hotkey._needsCtrl = Config::InputRecording::HOTKEY_NEEDS_CTRL;
        hotkey._needsShift = Config::InputRecording::HOTKEY_NEEDS_SHIFT;
        hotkey._needsAlt = Config::InputRecording::HOTKEY_NEEDS_ALT;
        return hotkey;
    }

    bool InputRecorder::start( const StartParams& params )
    {
        if ( _isRecording )
        {
            return false;
        }

        _events.clear();
        _events.reserve( params._capacity + RELEASE_RESERVE );
        _suppressedKeys.reset();
        _startTick = params._tick;
        _capacity = params._capacity;
        _skippedEvents = 0u;
        _windowWidth = params._windowWidth;
        _windowHeight = params._windowHeight;
        _midSession = params._midSession;
        _isRecording = true;
        _isFull = false;

        // What is held now becomes presses on the first tick, in key code order and then button order
        HeldInput pressed{};
        for ( size_t key = 0u; key < _held._keys.size(); ++key )
        {
            if ( !_held._keys.test( key ) )
            {
                continue;
            }
            if ( params._hotkey != nullptr && params._hotkey->isChordKey( static_cast<KeyCode>( key ) ) )
            {
                _suppressedKeys.set( key );
                continue;
            }

            RecordedInputEvent event{};
            event._type = RecordedInputType::KEY;
            event._code = to_U8( key );
            event._deviceIndex = _lastDevices[KEYBOARD_DEVICE];
            pressed.apply( event );
            event._modMask = pressed.modifierMask() | _lockBits;
            append( event, params._tick );
        }
        for ( size_t button = 0u; button < _held._buttons.size(); ++button )
        {
            if ( !_held._buttons.test( button ) )
            {
                continue;
            }

            RecordedInputEvent event{};
            event._type = RecordedInputType::MOUSE_BUTTON;
            event._code = to_U8( button );
            event._deviceIndex = _lastDevices[MOUSE_DEVICE];
            event._absX = _cursorX;
            event._absY = _cursorY;
            event._modMask = pressed.modifierMask() | _lockBits;
            append( event, params._tick );
        }
        return true;
    }

    void InputRecorder::observeKey( const KeyEvent& event, const U64 tick )
    {
        if ( event._key == KeyCode::KC_UNASSIGNED )
        {
            observeUnsupported();
            return;
        }

        RecordedInputEvent recorded{};
        recorded._type = RecordedInputType::KEY;
        recorded._code = to_U8( event._key );
        recorded._state = event._state;
        recorded._isRepeat = event._isRepeat;
        recorded._modMask = event._modMask;
        recorded._deviceIndex = event._deviceIndex;
        observe( recorded, tick );
    }

    void InputRecorder::observeMouseButton( const MouseButtonEvent& event, const U64 tick )
    {
        if ( event.button() >= MouseButton::COUNT )
        {
            observeUnsupported();
            return;
        }

        RecordedInputEvent recorded{};
        recorded._type = RecordedInputType::MOUSE_BUTTON;
        recorded._code = to_U8( event.button() );
        recorded._state = event.pressedState();
        recorded._modMask = event.modMask();
        recorded._deviceIndex = event._deviceIndex;
        recorded._absX = ToThousandths( event.state().X.abs );
        recorded._absY = ToThousandths( event.state().Y.abs );
        observe( recorded, tick );
    }

    void InputRecorder::observeMouseMove( const MouseMoveEvent& event, const U64 tick )
    {
        RecordedInputEvent recorded{};
        recorded._deviceIndex = event._deviceIndex;
        if ( event._wheelEvent )
        {
            recorded._type = RecordedInputType::MOUSE_WHEEL;
            recorded._wheelX = event.state().Wheel.xTicks;
            recorded._wheelY = event.state().Wheel.yTicks;
        }
        else
        {
            recorded._type = RecordedInputType::MOUSE_MOVE;
            recorded._absX = ToThousandths( event.state().X.abs );
            recorded._absY = ToThousandths( event.state().Y.abs );
            recorded._relX = ToThousandths( event.state().X.rel );
            recorded._relY = ToThousandths( event.state().Y.rel );
        }
        observe( recorded, tick );
    }

    void InputRecorder::observeUnsupported() noexcept
    {
        if ( _isRecording )
        {
            ++_skippedEvents;
        }
    }

    void InputRecorder::observe( const RecordedInputEvent& event, const U64 tick )
    {
        if ( event._type == RecordedInputType::KEY || event._type == RecordedInputType::MOUSE_BUTTON )
        {
            _lockBits = event._modMask & LOCK_MODIFIER_MASK;
        }
        if ( event._type == RecordedInputType::MOUSE_MOVE || event._type == RecordedInputType::MOUSE_BUTTON )
        {
            _cursorX = event._absX;
            _cursorY = event._absY;
        }
        _lastDevices[DeviceSlot( event._type )] = event._deviceIndex;

        if ( event._type == RecordedInputType::KEY && _suppressedKeys.test( event._code ) )
        {
            // The hotkey chord's own repeats and release
            if ( event._state == InputState::RELEASED )
            {
                _suppressedKeys.reset( event._code );
            }
        }
        else if ( _isRecording )
        {
            append( event, tick );
        }
        _held.apply( event );
    }

    void InputRecorder::append( RecordedInputEvent event, const U64 tick )
    {
        if ( _isFull )
        {
            return;
        }
        if ( _events.size() >= _capacity )
        {
            _isFull = true;
            return;
        }
        event._tick = to_U32( std::min( tick > _startTick ? tick - _startTick : 0u, to_U64( U32_MAX ) ) );
        _events.push_back( event );
    }

    bool InputRecorder::stop( const U64 tick, const RecordingHotkey* hotkey, InputScript& scriptOut, InputRecordingStats& statsOut )
    {
        if ( !_isRecording )
        {
            return false;
        }

        const U32 endTick = to_U32( std::min( tick > _startTick ? tick - _startTick : 0u, to_U64( U32_MAX ) ) );

        if ( hotkey != nullptr )
        {
            // Chord modifiers pressed to stop: drop their presses from the end, looking past mouse motion only
            const HeldInput heldAtEnd = Replay( _events );
            const auto isStopChordPress = [hotkey, &heldAtEnd]( const RecordedInputEvent& event )
            {
                return IsKeyPress( event ) && hotkey->isChordModifier( static_cast<KeyCode>( event._code ) ) && heldAtEnd._keys.test( event._code );
            };

            size_t tailStart = _events.size();
            while ( tailStart > 0u )
            {
                const RecordedInputEvent& event = _events[tailStart - 1u];
                if ( !isStopChordPress( event ) && event._type != RecordedInputType::MOUSE_MOVE && event._type != RecordedInputType::MOUSE_WHEEL )
                {
                    break;
                }
                --tailStart;
            }
            size_t kept = tailStart;
            for ( size_t i = tailStart; i < _events.size(); ++i )
            {
                if ( !isStopChordPress( _events[i] ) )
                {
                    _events[kept++] = _events[i];
                }
            }
            _events.resize( kept );
        }

        // Release everything the recorded stream still holds so a playback never leaves input down
        HeldInput held = Replay( _events );
        U16 lockBits = 0u;
        for ( const RecordedInputEvent& event : _events )
        {
            if ( event._type == RecordedInputType::KEY || event._type == RecordedInputType::MOUSE_BUTTON )
            {
                lockBits = event._modMask & LOCK_MODIFIER_MASK;
            }
        }
        for ( size_t key = 0u; key < held._keys.size(); ++key )
        {
            if ( held._keys.test( key ) )
            {
                RecordedInputEvent event{};
                event._type = RecordedInputType::KEY;
                event._code = to_U8( key );
                event._state = InputState::RELEASED;
                event._deviceIndex = _lastDevices[KEYBOARD_DEVICE];
                event._tick = endTick;
                held.apply( event );
                event._modMask = held.modifierMask() | lockBits;
                _events.push_back( event );
            }
        }
        for ( size_t button = 0u; button < held._buttons.size(); ++button )
        {
            if ( held._buttons.test( button ) )
            {
                RecordedInputEvent event{};
                event._type = RecordedInputType::MOUSE_BUTTON;
                event._code = to_U8( button );
                event._state = InputState::RELEASED;
                event._deviceIndex = _lastDevices[MOUSE_DEVICE];
                event._absX = _cursorX;
                event._absY = _cursorY;
                event._modMask = held.modifierMask() | lockBits;
                event._tick = endTick;
                held.apply( event );
                _events.push_back( event );
            }
        }

        InputScript script{};
        script._windowWidth = _windowWidth;
        script._windowHeight = _windowHeight;
        script._startsMidSession = _midSession;
        script._events = MOV( _events );
        script._ops.reserve( script._events.size() * 2u + 1u );
        U32 currentTick = 0u;
        for ( size_t i = 0u; i < script._events.size(); ++i )
        {
            const U32 eventTick = script._events[i]._tick;
            if ( eventTick > currentTick )
            {
                script._ops.push_back( { eventTick - currentTick, InputScriptOpType::WAIT_TICKS } );
                currentTick = eventTick;
            }
            script._ops.push_back( { to_U32( i ), InputScriptOpType::EVENT } );
        }
        if ( endTick > currentTick )
        {
            script._ops.push_back( { endTick - currentTick, InputScriptOpType::WAIT_TICKS } );
            currentTick = endTick;
        }
        script._durationTicks = currentTick;

        statsOut._eventCount = script._events.size();
        statsOut._skippedEvents = _skippedEvents;
        statsOut._stoppedEarly = _isFull;
        scriptOut = MOV( script );

        _events = {};
        _suppressedKeys.reset();
        _isRecording = false;
        _isFull = false;
        return true;
    }

    InputPlaybackError InputPlayer::start( InputScript script, const U64 tick, const U16 windowWidth, const U16 windowHeight )
    {
        if ( isRunning() )
        {
            return InputPlaybackError::BUSY;
        }

        const bool statesWindow = script._windowWidth > 0u && script._windowHeight > 0u;
        if ( statesWindow && ( script._windowWidth != windowWidth || script._windowHeight != windowHeight ) )
        {
            _state = InputPlaybackState::ERROR;
            _error = InputPlaybackError::WINDOW_SIZE_MISMATCH;
            return _error;
        }

        _script = MOV( script );
        _held = {};
        _resumeTick = tick;
        _nextOp = 0u;
        _lastDevices = {};
        _cursorX = to_I32( windowWidth ) * INPUT_COORDINATE_SCALE / 2;
        _cursorY = to_I32( windowHeight ) * INPUT_COORDINATE_SCALE / 2;
        _lockBits = 0u;
        _state = InputPlaybackState::RUNNING;
        _error = InputPlaybackError::NONE;
        return _error;
    }

    void InputPlayer::update( const U64 tick, InputAggregatorInterface& target, DisplayWindow* window )
    {
        if ( !isRunning() || tick < _resumeTick )
        {
            return;
        }

        while ( _nextOp < _script._ops.size() )
        {
            const InputScriptOp op = _script._ops[_nextOp++];
            switch ( op._type )
            {
                case InputScriptOpType::EVENT:
                {
                    DIVIDE_ASSERT( op._value < _script._events.size() );
                    deliver( _script._events[op._value], target, window );
                } break;
                case InputScriptOpType::WAIT_TICKS:
                {
                    if ( op._value > 0u )
                    {
                        _resumeTick = tick + op._value;
                        return;
                    }
                } break;
                case InputScriptOpType::COUNT:
                default:
                {
                    DIVIDE_ASSERT( false, "InputPlayer: unknown input script op" );
                } break;
            }
        }

        releaseHeld( target, window );
        _state = InputPlaybackState::FINISHED;
    }

    void InputPlayer::stop( InputAggregatorInterface& target, DisplayWindow* window )
    {
        if ( !isRunning() )
        {
            return;
        }
        releaseHeld( target, window );
        _state = InputPlaybackState::STOPPED;
    }

    void InputPlayer::deliver( const RecordedInputEvent& event, InputAggregatorInterface& target, DisplayWindow* window )
    {
        _held.apply( event );
        _lastDevices[DeviceSlot( event._type )] = event._deviceIndex;

        switch ( event._type )
        {
            case RecordedInputType::KEY:
            {
                KeyEvent arg{ window, event._deviceIndex };
                arg._key = static_cast<KeyCode>( event._code );
                arg._state = event._state;
                arg._isRepeat = event._isRepeat;
                arg._modMask = event._modMask;
                arg._sdlKey = SDLKeyCodeFromKey( arg._key );
                arg._sdlScancode = SDL_GetScancodeFromKey( arg._sdlKey, nullptr );
                _lockBits = event._modMask & LOCK_MODIFIER_MASK;
                target.onKey( arg );
            } break;
            case RecordedInputType::MOUSE_BUTTON:
            {
                MouseButtonEvent arg{ window, event._deviceIndex };
                arg.pressedState( event._state );
                arg.button( static_cast<MouseButton>( event._code ) );
                arg.numCliks( 1u );
                arg.modMask( event._modMask );
                MouseState& state = Attorney::MouseEventInputHandler::state( arg );
                state.X.abs = ToWindowUnits( event._absX );
                state.Y.abs = ToWindowUnits( event._absY );
                _lockBits = event._modMask & LOCK_MODIFIER_MASK;
                _cursorX = event._absX;
                _cursorY = event._absY;
                target.onMouseButton( arg );
            } break;
            case RecordedInputType::MOUSE_MOVE:
            {
                MouseMoveEvent arg{ window, event._deviceIndex, false };
                MouseState& state = Attorney::MouseEventInputHandler::state( arg );
                state.X.abs = ToWindowUnits( event._absX );
                state.Y.abs = ToWindowUnits( event._absY );
                state.X.rel = ToWindowUnits( event._relX );
                state.Y.rel = ToWindowUnits( event._relY );
                _cursorX = event._absX;
                _cursorY = event._absY;
                target.onMouseMoved( arg );
            } break;
            case RecordedInputType::MOUSE_WHEEL:
            {
                MouseMoveEvent arg{ window, event._deviceIndex, true };
                MouseState& state = Attorney::MouseEventInputHandler::state( arg );
                state.Wheel.xTicks = event._wheelX;
                state.Wheel.yTicks = event._wheelY;
                state.Wheel.xAmount = to_F32( event._wheelX );
                state.Wheel.yAmount = to_F32( event._wheelY );
                target.onMouseMoved( arg );
            } break;
            case RecordedInputType::COUNT:
            default:
            {
                DIVIDE_ASSERT( false, "InputPlayer: unknown recorded input type" );
            } break;
        }
    }

    void InputPlayer::releaseHeld( InputAggregatorInterface& target, DisplayWindow* window )
    {
        for ( size_t key = 0u; key < _held._keys.size(); ++key )
        {
            if ( _held._keys.test( key ) )
            {
                RecordedInputEvent event{};
                event._type = RecordedInputType::KEY;
                event._code = to_U8( key );
                event._state = InputState::RELEASED;
                event._deviceIndex = _lastDevices[KEYBOARD_DEVICE];
                HeldInput after = _held;
                after.apply( event );
                event._modMask = after.modifierMask() | _lockBits;
                deliver( event, target, window );
            }
        }
        for ( size_t button = 0u; button < _held._buttons.size(); ++button )
        {
            if ( _held._buttons.test( button ) )
            {
                RecordedInputEvent event{};
                event._type = RecordedInputType::MOUSE_BUTTON;
                event._code = to_U8( button );
                event._state = InputState::RELEASED;
                event._deviceIndex = _lastDevices[MOUSE_DEVICE];
                event._absX = _cursorX;
                event._absY = _cursorY;
                event._modMask = _held.modifierMask() | _lockBits;
                deliver( event, target, window );
            }
        }
    }
} // namespace Divide::Input
