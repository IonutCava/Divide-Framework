// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_CORE_INPUT_RECORDING_H_
#define DVD_CORE_INPUT_RECORDING_H_

#include "InputScript.h"
#include "Platform/Input/Headers/GamepadSlots.h"

namespace Divide
{
    class DisplayWindow;
}

namespace Divide::Input
{
    struct KeyEvent;
    struct MouseButtonEvent;
    struct MouseMoveEvent;
    struct JoystickEvent;
    struct InputAggregatorInterface;

    class RecordedInputDelivery
    {
      public:
        static void Deliver( const RecordedInputEvent& event, InputAggregatorInterface& target, DisplayWindow* window );
    };

    /// The device that last pressed each key and button
    struct HeldInputDevices
    {
        std::array<U32, 256> _keys{};
        std::array<U32, to_base( MouseButton::COUNT )> _buttons{};

        void apply( const RecordedInputEvent& event ) noexcept;
        [[nodiscard]] U32 deviceOf( const RecordedInputEvent& event ) const noexcept;
    };

    struct RecordingHotkey
    {
        KeyCode _key{ KeyCode::KC_UNASSIGNED };
        bool _needsCtrl{ false };
        bool _needsShift{ false };
        bool _needsAlt{ false };

        [[nodiscard]] bool matches( const KeyEvent& event ) const noexcept;
        [[nodiscard]] bool isChordKey( KeyCode key ) const noexcept;
        [[nodiscard]] bool isChordModifier( KeyCode key ) const noexcept;
    };

    [[nodiscard]] RecordingHotkey DefaultRecordingHotkey() noexcept;

    struct InputRecordingStats
    {
        size_t _eventCount{ 0u };
        size_t _skippedEvents{ 0u }; ///< Events a recording cannot hold
        bool _stoppedEarly{ false }; ///< The buffer was full
    };

    /// Observes every event, recording or not, so it knows what is held when a recording starts
    class InputRecorder
    {
      public:
        struct StartParams
        {
            U64 _tick{ 0u };
            size_t _capacity{ Config::InputRecording::MAX_EVENTS };
            const RecordingHotkey* _hotkey{ nullptr }; ///< Its chord keys are left out of the recording
            const HeldInput* _swallowed{ nullptr }; ///< DeviceInputGate::swallowed
            U16 _windowWidth{ 0u }; ///< Window units
            U16 _windowHeight{ 0u };
            bool _midSession{ false };
        };

        /// Writes a press for every key and button already held
        [[nodiscard]] bool start( const StartParams& params );
        void observeKey( const KeyEvent& event, U64 tick );
        /// Mouse input in other windows is left out: a script has no window to play it in
        void observeMouseButton( const MouseButtonEvent& event, U64 tick, bool inMainWindow = true );
        void observeMouseMove( const MouseMoveEvent& event, U64 tick, bool inMainWindow = true );
        void observeUnsupported() noexcept;
        /// Releases everything still held. With a hotkey, the trailing presses of its chord modifiers are dropped.
        [[nodiscard]] bool stop( U64 tick, const RecordingHotkey* hotkey, InputScript& scriptOut, InputRecordingStats& statsOut );

        [[nodiscard]] bool isRecording() const noexcept { return _isRecording; }
        [[nodiscard]] bool isFull() const noexcept { return _isFull; }
        [[nodiscard]] const HeldInput& held() const noexcept { return _held; }

      private:
        void observe( const RecordedInputEvent& event, U64 tick );
        void append( RecordedInputEvent event, U64 tick );

        HeldInputDevices _heldDevices;
        HeldInput _held;
        std::bitset<256> _suppressedKeys; ///< Hotkey chord keys held when recording started
        vector<RecordedInputEvent> _events;
        U64 _startTick{ 0u };
        size_t _capacity{ 0u };
        size_t _skippedEvents{ 0u };
        I32 _cursorX{ 0 };
        I32 _cursorY{ 0 };
        U16 _windowWidth{ 0u };
        U16 _windowHeight{ 0u };
        U16 _lockBits{ 0u };
        bool _isRecording{ false };
        bool _isFull{ false };
        bool _midSession{ false };
    };

    enum class InputPlaybackState : U8
    {
        IDLE     = 0u,
        RUNNING  = 1u,
        FINISHED = 2u,
        STOPPED  = 3u,
        ERROR    = 4u,
        COUNT
    };

    enum class InputPlaybackError : U8
    {
        NONE                 = 0u,
        BUSY                 = 1u,
        WINDOW_SIZE_MISMATCH = 2u,
        COUNT
    };

    class InputPlayer
    {
      public:
        [[nodiscard]] InputPlaybackError start( InputScript script, U64 tick, U16 windowWidth, U16 windowHeight );
        /// Call once per fixed tick, before scene input is processed
        void update( U64 tick, InputAggregatorInterface& target, DisplayWindow* window );
        /// Safe to call from a callback of an event update delivers
        void stop( InputAggregatorInterface& target, DisplayWindow* window );

        [[nodiscard]] InputPlaybackState state() const noexcept { return _state; }
        [[nodiscard]] bool isRunning() const noexcept { return _state == InputPlaybackState::RUNNING; }
        [[nodiscard]] InputPlaybackError error() const noexcept { return _error; }
        [[nodiscard]] const InputScript& script() const noexcept { return _script; }

      private:
        void deliver( const RecordedInputEvent& event, InputAggregatorInterface& target, DisplayWindow* window );
        void releaseHeld( InputAggregatorInterface& target, DisplayWindow* window );

        HeldInputDevices _heldDevices;
        InputScript _script;
        HeldInput _held;
        U64 _resumeTick{ 0u };
        size_t _nextOp{ 0u };
        I32 _cursorX{ 0 };
        I32 _cursorY{ 0 };
        U16 _lockBits{ 0u };
        InputPlaybackState _state{ InputPlaybackState::IDLE };
        InputPlaybackError _error{ InputPlaybackError::NONE };
    };

    /// Drops device input during a playback and hides from the consumers every release whose press they never saw. See Decision 0048.
    class DeviceInputGate
    {
      public:
        /// False when the event must be dropped. May turn a repeat into a first press and first delivers the swallowed modifier
        /// keys the event carries.
        [[nodiscard]] bool admitKey( KeyEvent& event, bool playbackRunning, InputAggregatorInterface& target, DisplayWindow* window );
        [[nodiscard]] bool admitMouseButton( const MouseButtonEvent& event, bool playbackRunning, InputAggregatorInterface& target, DisplayWindow* window );
        [[nodiscard]] bool admitMouseMove( const MouseMoveEvent& event, bool playbackRunning ) noexcept;
        [[nodiscard]] bool admitJoystick( const JoystickEvent& event, bool playbackRunning ) noexcept;
        void forgetGamepad( U32 deviceIndex ) noexcept;
        /// Call when a playback starts
        void releaseHeld( InputAggregatorInterface& target, DisplayWindow* window );

        [[nodiscard]] const HeldInput& held() const noexcept { return _held; }
        [[nodiscard]] const HeldInput& swallowed() const noexcept { return _swallowed; }

      private:
        [[nodiscard]] bool admit( RecordedInputEvent& event, bool playbackRunning, InputAggregatorInterface* target, DisplayWindow* window );
        void restoreModifiers( const RecordedInputEvent& event, InputAggregatorInterface& target, DisplayWindow* window );
        void releaseHeldGamepads( InputAggregatorInterface& target, DisplayWindow* window );

        /// What one open gamepad last told the consumers
        struct GamepadState
        {
            static constexpr size_t MAX_BUTTONS = 32u;
            static constexpr size_t MAX_AXES = 6u;

            std::array<I16, MAX_AXES> _axes{};
            U32 _deviceIndex{ GamepadSlots::NO_DEVICE };
            std::bitset<MAX_BUTTONS> _heldButtons;
            std::bitset<MAX_BUTTONS> _swallowedButtons;
        };

        std::array<GamepadState, GamepadSlots::CAPACITY> _gamepads{};
        HeldInputDevices _heldDevices;
        HeldInput _held;
        HeldInput _swallowed;
        I32 _cursorX{ 0 };
        I32 _cursorY{ 0 };
        U16 _lockBits{ 0u };
    };
} // namespace Divide::Input

#endif // DVD_CORE_INPUT_RECORDING_H_
