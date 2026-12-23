// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/InputRecording.h"

#include "Platform/Input/Headers/InputAggregatorInterface.h"

#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_keyboard.h>

#include <algorithm>
#include <cmath>

namespace Divide::Input
{
    namespace
    {
        /// Room kept past the capacity for the releases a stopped recording appends
        constexpr size_t RELEASE_RESERVE = Config::InputRecording::MAX_RELEASE_EVENTS;
        static_assert( RELEASE_RESERVE >= 256u + to_base( MouseButton::COUNT ), "A stopped recording releases every key and button" );

        /// Coordinates and wheel amounts in thousandths, limited to what a script can hold (the parser reads +/- I32_MAX).
        /// NaN becomes 0.
        [[nodiscard]] I32 ToThousandths( const F32 value ) noexcept
        {
            const D64 scaled = std::round( to_D64( value ) * INPUT_COORDINATE_SCALE );
            if ( std::isnan( scaled ) )
            {
                return 0;
            }
            return to_I32( std::clamp( scaled, -to_D64( I32_MAX ), to_D64( I32_MAX ) ) );
        }

        [[nodiscard]] F32 FromThousandths( const I32 thousandths ) noexcept
        {
            return to_F32( thousandths ) / to_F32( INPUT_COORDINATE_SCALE );
        }

        /// The keys and buttons events leave held and, optionally, the device that pressed each
        [[nodiscard]] HeldInput Replay( const vector<RecordedInputEvent>& events, HeldInputDevices* devicesOut = nullptr ) noexcept
        {
            HeldInput held{};
            for ( const RecordedInputEvent& event : events )
            {
                held.apply( event );
                if ( devicesOut != nullptr )
                {
                    devicesOut->apply( event );
                }
            }
            return held;
        }

        [[nodiscard]] bool IsKeyPress( const RecordedInputEvent& event ) noexcept
        {
            return event._type == RecordedInputType::KEY && event._state == InputState::PRESSED;
        }

        [[nodiscard]] bool IsKeyOrButton( const RecordedInputEvent& event ) noexcept
        {
            return event._type == RecordedInputType::KEY || event._type == RecordedInputType::MOUSE_BUTTON;
        }

        /// KC_UNASSIGNED keys and unknown buttons come back with type COUNT: a recording cannot hold them
        [[nodiscard]] RecordedInputEvent FromKeyEvent( const KeyEvent& event ) noexcept
        {
            RecordedInputEvent recorded{};
            recorded._type = event._key == KeyCode::KC_UNASSIGNED ? RecordedInputType::COUNT : RecordedInputType::KEY;
            recorded._code = to_U8( event._key );
            recorded._state = event._state;
            recorded._isRepeat = event._isRepeat;
            recorded._modMask = event._modMask;
            recorded._deviceIndex = event._deviceIndex;
            return recorded;
        }

        [[nodiscard]] RecordedInputEvent FromMouseButtonEvent( const MouseButtonEvent& event ) noexcept
        {
            RecordedInputEvent recorded{};
            recorded._type = event.button() < MouseButton::COUNT ? RecordedInputType::MOUSE_BUTTON : RecordedInputType::COUNT;
            recorded._code = to_U8( event.button() );
            recorded._state = event.pressedState();
            recorded._modMask = event.modMask();
            recorded._deviceIndex = event._deviceIndex;
            recorded._absX = ToThousandths( event.state().X.abs );
            recorded._absY = ToThousandths( event.state().Y.abs );
            return recorded;
        }

        [[nodiscard]] RecordedInputEvent FromMouseMoveEvent( const MouseMoveEvent& event ) noexcept
        {
            RecordedInputEvent recorded{};
            recorded._deviceIndex = event._deviceIndex;
            if ( event._wheelEvent )
            {
                recorded._type = RecordedInputType::MOUSE_WHEEL;
                recorded._wheelX = event.state().Wheel.xTicks;
                recorded._wheelY = event.state().Wheel.yTicks;
                recorded._wheelAmountX = ToThousandths( event.state().Wheel.xAmount );
                recorded._wheelAmountY = ToThousandths( event.state().Wheel.yAmount );
            }
            else
            {
                recorded._type = RecordedInputType::MOUSE_MOVE;
                recorded._absX = ToThousandths( event.state().X.abs );
                recorded._absY = ToThousandths( event.state().Y.abs );
                recorded._relX = ToThousandths( event.state().X.rel );
                recorded._relY = ToThousandths( event.state().Y.rel );
            }
            return recorded;
        }

        /// Where and how the releases of held input are stamped
        struct ReleaseContext
        {
            /// Each release names the device that pressed its key or button
            const HeldInputDevices* _devices{ nullptr };
            I32 _cursorX{ 0 };
            I32 _cursorY{ 0 };
            U32 _tick{ 0u };
            U16 _lockBits{ 0u };
        };

        /// The keys behind the KeyModifier bits that are not locks
        constexpr std::array MODIFIER_KEYS{ KeyCode::KC_LSHIFT, KeyCode::KC_RSHIFT, KeyCode::KC_LCONTROL, KeyCode::KC_RCONTROL,
                                            KeyCode::KC_LMENU,  KeyCode::KC_RMENU,  KeyCode::KC_LWIN,     KeyCode::KC_RWIN };

        [[nodiscard]] bool IsModifierKey( const size_t key ) noexcept
        {
            return KeyModifierForKey( static_cast<KeyCode>( key ) ) != 0u;
        }

        /// Calls emit with a release for every held key, modifier keys last, and then every held button. Each carries the
        /// modifier keys still held after it plus the lock bits.
        template<typename Emit>
        void EmitReleases( HeldInput held, const ReleaseContext& context, Emit&& emit )
        {
            for ( const bool modifierPass : { false, true } )
            {
                for ( size_t key = 0u; key < held._keys.size(); ++key )
                {
                    if ( !held._keys.test( key ) || IsModifierKey( key ) != modifierPass )
                    {
                        continue;
                    }

                    RecordedInputEvent event{};
                    event._type = RecordedInputType::KEY;
                    event._code = to_U8( key );
                    event._state = InputState::RELEASED;
                    event._deviceIndex = context._devices->deviceOf( event );
                    event._tick = context._tick;
                    held.apply( event );
                    event._modMask = held.modifierMask() | context._lockBits;
                    emit( event );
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
                    event._deviceIndex = context._devices->deviceOf( event );
                    event._absX = context._cursorX;
                    event._absY = context._cursorY;
                    event._tick = context._tick;
                    held.apply( event );
                    event._modMask = held.modifierMask() | context._lockBits;
                    emit( event );
                }
            }
        }
    } // namespace

    void HeldInputDevices::apply( const RecordedInputEvent& event ) noexcept
    {
        if ( event._state != InputState::PRESSED )
        {
            return;
        }
        if ( event._type == RecordedInputType::KEY )
        {
            _keys[event._code] = event._deviceIndex;
        }
        else if ( event._type == RecordedInputType::MOUSE_BUTTON && event._code < _buttons.size() )
        {
            _buttons[event._code] = event._deviceIndex;
        }
    }

    U32 HeldInputDevices::deviceOf( const RecordedInputEvent& event ) const noexcept
    {
        if ( event._type == RecordedInputType::KEY )
        {
            return _keys[event._code];
        }
        return event._type == RecordedInputType::MOUSE_BUTTON && event._code < _buttons.size() ? _buttons[event._code] : 0u;
    }

    void RecordedInputDelivery::Deliver( const RecordedInputEvent& event, InputAggregatorInterface& target, DisplayWindow* window )
    {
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
                state.X.abs = FromThousandths( event._absX );
                state.Y.abs = FromThousandths( event._absY );
                target.onMouseButton( arg );
            } break;
            case RecordedInputType::MOUSE_MOVE:
            {
                MouseMoveEvent arg{ window, event._deviceIndex, false };
                MouseState& state = Attorney::MouseEventInputHandler::state( arg );
                state.X.abs = FromThousandths( event._absX );
                state.Y.abs = FromThousandths( event._absY );
                state.X.rel = FromThousandths( event._relX );
                state.Y.rel = FromThousandths( event._relY );
                target.onMouseMoved( arg );
            } break;
            case RecordedInputType::MOUSE_WHEEL:
            {
                MouseMoveEvent arg{ window, event._deviceIndex, true };
                MouseState& state = Attorney::MouseEventInputHandler::state( arg );
                state.Wheel.xTicks = event._wheelX;
                state.Wheel.yTicks = event._wheelY;
                state.Wheel.xAmount = FromThousandths( event._wheelAmountX );
                state.Wheel.yAmount = FromThousandths( event._wheelAmountY );
                target.onMouseMoved( arg );
            } break;
            case RecordedInputType::COUNT:
            default:
            {
                DIVIDE_ASSERT( false, "RecordedInputDelivery: unknown recorded input type" );
            } break;
        }
    }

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
        hotkey._key = ScriptKeyFromName( Config::InputRecording::HOTKEY_KEY_NAME );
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
        if ( params._hotkey != nullptr && params._swallowed != nullptr )
        {
            // Chord keys still down from a playback come back as presses once the hotkey has started the recording
            for ( size_t key = 0u; key < params._swallowed->_keys.size(); ++key )
            {
                if ( params._swallowed->_keys.test( key ) && params._hotkey->isChordKey( static_cast<KeyCode>( key ) ) )
                {
                    _suppressedKeys.set( key );
                }
            }
        }
        _startTick = params._tick;
        _capacity = params._capacity;
        _skippedEvents = 0u;
        _windowWidth = params._windowWidth;
        _windowHeight = params._windowHeight;
        _midSession = params._midSession;
        _isRecording = true;
        _isFull = false;

        // What is held now becomes presses on the first tick: modifier keys first, so every later press carries them, then the
        // other keys in key code order and then the buttons
        HeldInput pressed{};
        for ( const bool modifierPass : { true, false } )
        {
            for ( size_t key = 0u; key < _held._keys.size(); ++key )
            {
                if ( !_held._keys.test( key ) || IsModifierKey( key ) != modifierPass )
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
                event._deviceIndex = _heldDevices.deviceOf( event );
                pressed.apply( event );
                event._modMask = pressed.modifierMask() | _lockBits;
                append( event, params._tick );
            }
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
            event._deviceIndex = _heldDevices.deviceOf( event );
            event._absX = _cursorX;
            event._absY = _cursorY;
            event._modMask = pressed.modifierMask() | _lockBits;
            append( event, params._tick );
        }
        return true;
    }

    void InputRecorder::observeKey( const KeyEvent& event, const U64 tick )
    {
        const RecordedInputEvent recorded = FromKeyEvent( event );
        if ( recorded._type == RecordedInputType::COUNT )
        {
            observeUnsupported();
            return;
        }
        observe( recorded, tick );
    }

    void InputRecorder::observeMouseButton( const MouseButtonEvent& event, const U64 tick )
    {
        const RecordedInputEvent recorded = FromMouseButtonEvent( event );
        if ( recorded._type == RecordedInputType::COUNT )
        {
            observeUnsupported();
            return;
        }
        observe( recorded, tick );
    }

    void InputRecorder::observeMouseMove( const MouseMoveEvent& event, const U64 tick )
    {
        observe( FromMouseMoveEvent( event ), tick );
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
        if ( IsKeyOrButton( event ) )
        {
            _lockBits = event._modMask & LOCK_MODIFIER_MASK;
        }
        if ( event._type == RecordedInputType::MOUSE_MOVE || event._type == RecordedInputType::MOUSE_BUTTON )
        {
            _cursorX = event._absX;
            _cursorY = event._absY;
        }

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
        _heldDevices.apply( event );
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
        HeldInputDevices streamDevices{};
        const HeldInput streamHeld = Replay( _events, &streamDevices );
        ReleaseContext context{};
        context._devices = &streamDevices;
        context._cursorX = _cursorX;
        context._cursorY = _cursorY;
        context._tick = endTick;
        for ( const RecordedInputEvent& event : _events )
        {
            if ( IsKeyOrButton( event ) )
            {
                context._lockBits = event._modMask & LOCK_MODIFIER_MASK;
            }
        }
        EmitReleases( streamHeld, context, [this]( const RecordedInputEvent& release )
        {
            _events.push_back( release );
        } );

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
        _heldDevices = {};
        _resumeTick = tick;
        _nextOp = 0u;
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
                    if ( !isRunning() )
                    {
                        // A callback of that event stopped the playback, which released what it held
                        return;
                    }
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

        // Change state first: a callback of a release that stops the playback must find it already over
        _state = InputPlaybackState::FINISHED;
        releaseHeld( target, window );
    }

    void InputPlayer::stop( InputAggregatorInterface& target, DisplayWindow* window )
    {
        if ( !isRunning() )
        {
            return;
        }
        _state = InputPlaybackState::STOPPED;
        releaseHeld( target, window );
    }

    void InputPlayer::deliver( const RecordedInputEvent& event, InputAggregatorInterface& target, DisplayWindow* window )
    {
        _held.apply( event );
        _heldDevices.apply( event );
        if ( IsKeyOrButton( event ) )
        {
            _lockBits = event._modMask & LOCK_MODIFIER_MASK;
        }
        if ( event._type == RecordedInputType::MOUSE_MOVE || event._type == RecordedInputType::MOUSE_BUTTON )
        {
            _cursorX = event._absX;
            _cursorY = event._absY;
        }
        RecordedInputDelivery::Deliver( event, target, window );
    }

    void InputPlayer::releaseHeld( InputAggregatorInterface& target, DisplayWindow* window )
    {
        ReleaseContext context{};
        context._devices = &_heldDevices;
        context._cursorX = _cursorX;
        context._cursorY = _cursorY;
        context._lockBits = _lockBits;
        EmitReleases( _held, context, [&]( const RecordedInputEvent& release )
        {
            deliver( release, target, window );
        } );
    }

    bool DeviceInputGate::admitKey( KeyEvent& event, const bool playbackRunning, InputAggregatorInterface& target, DisplayWindow* window )
    {
        RecordedInputEvent recorded = FromKeyEvent( event );
        const bool admitted = admit( recorded, playbackRunning, &target, window );
        event._isRepeat = recorded._isRepeat;
        return admitted;
    }

    bool DeviceInputGate::admitMouseButton( const MouseButtonEvent& event, const bool playbackRunning, InputAggregatorInterface& target, DisplayWindow* window )
    {
        RecordedInputEvent recorded = FromMouseButtonEvent( event );
        return admit( recorded, playbackRunning, &target, window );
    }

    bool DeviceInputGate::admitMouseMove( const MouseMoveEvent& event, const bool playbackRunning ) noexcept
    {
        // Moves carry no modifier mask, so nothing is delivered
        RecordedInputEvent recorded = FromMouseMoveEvent( event );
        return admit( recorded, playbackRunning, nullptr, nullptr );
    }

    bool DeviceInputGate::admit( RecordedInputEvent& event, const bool playbackRunning, InputAggregatorInterface* target, DisplayWindow* window )
    {
        if ( event._type == RecordedInputType::COUNT )
        {
            // Unnamed keys and unknown buttons are not tracked
            return !playbackRunning;
        }

        if ( event._type == RecordedInputType::MOUSE_MOVE || event._type == RecordedInputType::MOUSE_BUTTON )
        {
            _cursorX = event._absX;
            _cursorY = event._absY;
        }
        if ( !IsKeyOrButton( event ) )
        {
            return !playbackRunning;
        }
        _lockBits = event._modMask & LOCK_MODIFIER_MASK;

        if ( playbackRunning )
        {
            // A press dropped now leaves a release (and repeats) to swallow later; a release ends that
            _swallowed.apply( event );
            _heldDevices.apply( event );
            return false;
        }
        if ( _swallowed.isHeld( event ) )
        {
            if ( event._state == InputState::RELEASED )
            {
                // The consumers never saw this press, or already saw it released
                _swallowed.apply( event );
                return false;
            }
            // The key is still down after the playback (a repeat) or its release went missing (a new press). Either way the
            // consumers get a first press, and the key is held as usual from here.
            RecordedInputEvent swallowEnds = event;
            swallowEnds._state = InputState::RELEASED;
            _swallowed.apply( swallowEnds );
            event._isRepeat = false;
        }
        if ( target != nullptr )
        {
            restoreModifiers( event, *target, window );
        }
        _held.apply( event );
        _heldDevices.apply( event );
        return true;
    }

    void DeviceInputGate::restoreModifiers( const RecordedInputEvent& event, InputAggregatorInterface& target, DisplayWindow* window )
    {
        for ( const KeyCode key : MODIFIER_KEYS )
        {
            const size_t code = to_base( key );
            const bool isEventKey = event._type == RecordedInputType::KEY && event._code == code;
            if ( isEventKey || !_swallowed._keys.test( code ) || ( event._modMask & KeyModifierForKey( key ) ) == 0u )
            {
                continue;
            }

            // Update the state before delivering: a consumer may route more input while it handles the press
            RecordedInputEvent press{};
            press._type = RecordedInputType::KEY;
            press._code = to_U8( code );
            press._state = InputState::PRESSED;
            press._deviceIndex = _heldDevices.deviceOf( press );
            _swallowed._keys.reset( code );
            _held.apply( press );
            press._modMask = _held.modifierMask() | _lockBits;
            RecordedInputDelivery::Deliver( press, target, window );
        }
    }

    bool DeviceInputGate::admitJoystick( const JoystickEvent& event, const bool playbackRunning ) noexcept
    {
        static_assert( SDL_GAMEPAD_BUTTON_COUNT <= GamepadState::MAX_BUTTONS && SDL_GAMEPAD_AXIS_COUNT <= GamepadState::MAX_AXES );

        if ( event._joystick == Joystick::COUNT )
        {
            return !playbackRunning;
        }

        GamepadState& gamepad = _gamepads[to_base( event._joystick )];
        if ( gamepad._deviceIndex != event._deviceIndex )
        {
            gamepad = {};
            gamepad._deviceIndex = event._deviceIndex;
        }

        const size_t element = event._elementIndex;
        if ( event._type == JoystickElementType::AXIS_MOVE && element < GamepadState::MAX_AXES && !playbackRunning )
        {
            gamepad._axes[element] = event._axisMovement[0];
        }
        else if ( event._type == JoystickElementType::BUTTON_PRESS && element < GamepadState::MAX_BUTTONS )
        {
            const bool pressed = event._state == InputState::PRESSED;
            if ( playbackRunning )
            {
                // A press dropped now leaves a release to swallow later; a release ends that
                gamepad._swallowedButtons.set( element, pressed );
                return false;
            }

            const bool swallowed = gamepad._swallowedButtons.test( element );
            gamepad._swallowedButtons.reset( element );
            if ( swallowed && !pressed )
            {
                return false;
            }
            gamepad._heldButtons.set( element, pressed );
        }

        return !playbackRunning;
    }

    void DeviceInputGate::forgetGamepad( const U32 deviceIndex ) noexcept
    {
        for ( GamepadState& gamepad : _gamepads )
        {
            if ( gamepad._deviceIndex == deviceIndex )
            {
                gamepad = {};
            }
        }
    }

    void DeviceInputGate::releaseHeldGamepads( InputAggregatorInterface& target, DisplayWindow* window )
    {
        for ( size_t slot = 0u; slot < _gamepads.size(); ++slot )
        {
            // Update the state before delivering: a consumer may route more input while it handles the releases
            GamepadState& gamepad = _gamepads[slot];
            const GamepadState held = gamepad;
            gamepad._swallowedButtons |= held._heldButtons;
            gamepad._heldButtons.reset();
            gamepad._axes.fill( 0 );

            JoystickEvent event{ window, held._deviceIndex, false };
            event._joystick = static_cast<Joystick>( slot );

            event._type = JoystickElementType::BUTTON_PRESS;
            event._state = InputState::RELEASED;
            for ( size_t button = 0u; button < GamepadState::MAX_BUTTONS; ++button )
            {
                if ( held._heldButtons.test( button ) )
                {
                    JoystickEvent release = event;
                    release._elementIndex = to_U8( button );
                    target.onJoystickButton( release );
                }
            }

            event._type = JoystickElementType::AXIS_MOVE;
            event._state = InputState::COUNT;
            event._axisMovement[0] = 0;
            event._axisMovement[1] = 0;
            for ( size_t axis = 0u; axis < GamepadState::MAX_AXES; ++axis )
            {
                if ( held._axes[axis] != 0 )
                {
                    JoystickEvent centre = event;
                    centre._elementIndex = to_U8( axis );
                    target.onJoystickAxisMoved( centre );
                }
            }
        }
    }

    void DeviceInputGate::releaseHeld( InputAggregatorInterface& target, DisplayWindow* window )
    {
        // Take the set first: a consumer may start or stop things while the releases are delivered
        const HeldInput held = std::exchange( _held, {} );
        const HeldInputDevices devices = _heldDevices;
        ReleaseContext context{};
        context._devices = &devices;
        context._cursorX = _cursorX;
        context._cursorY = _cursorY;
        context._lockBits = _lockBits;

        _swallowed._keys |= held._keys;
        _swallowed._buttons |= held._buttons;
        EmitReleases( held, context, [&]( const RecordedInputEvent& release )
        {
            RecordedInputDelivery::Deliver( release, target, window );
        } );

        releaseHeldGamepads( target, window );
    }
} // namespace Divide::Input
