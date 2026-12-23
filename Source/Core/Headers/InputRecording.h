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

    /// Routes a recorded event to an input aggregator as the event the input handler would have built from the device
    class RecordedInputDelivery
    {
      public:
        static void Deliver( const RecordedInputEvent& event, InputAggregatorInterface& target, DisplayWindow* window );
    };

    /// The device that last pressed each key and button, so a release made up for held input names the device that pressed it
    struct HeldInputDevices
    {
        std::array<U32, 256> _keys{};
        std::array<U32, to_base( MouseButton::COUNT )> _buttons{};

        /// Notes the device of a key or button press
        void apply( const RecordedInputEvent& event ) noexcept;
        /// The device that pressed the key or button of event
        [[nodiscard]] U32 deviceOf( const RecordedInputEvent& event ) const noexcept;
    };

    /// The key chord that toggles recording in editor builds
    struct RecordingHotkey
    {
        KeyCode _key{ KeyCode::KC_UNASSIGNED };
        bool _needsCtrl{ false };
        bool _needsShift{ false };
        bool _needsAlt{ false };

        /// A first press of the key, not an automatic repeat, while the required modifiers are held
        [[nodiscard]] bool matches( const KeyEvent& event ) const noexcept;
        /// The hotkey or one of the modifier keys the chord needs
        [[nodiscard]] bool isChordKey( KeyCode key ) const noexcept;
        [[nodiscard]] bool isChordModifier( KeyCode key ) const noexcept;
    };

    /// Config::InputRecording's chord, resolved by key name
    [[nodiscard]] RecordingHotkey DefaultRecordingHotkey() noexcept;

    struct InputRecordingStats
    {
        size_t _eventCount{ 0u };
        /// Gamepad, joystick, text and unnamed-key events the recording could not hold
        size_t _skippedEvents{ 0u };
        /// The buffer filled up and the recording ended before it was stopped
        bool _stoppedEarly{ false };
    };

    /// Records the keyboard and mouse events the Kernel receives, stamped with the first simulation tick that sees each one.
    /// Observes every event, recording or not, so it knows what is held when a recording starts.
    class InputRecorder
    {
      public:
        struct StartParams
        {
            /// Simulation tick the recording starts on
            U64 _tick{ 0u };
            /// Events the recording holds before it stops early
            size_t _capacity{ Config::InputRecording::MAX_EVENTS };
            /// Started by this hotkey: its chord keys held now are left out and their releases are not recorded
            const RecordingHotkey* _hotkey{ nullptr };
            /// Device keys held that the consumers have not seen pressed yet (DeviceInputGate::swallowed). They come back as
            /// presses later; with a hotkey, its chord keys among them are left out like held ones.
            const HeldInput* _swallowed{ nullptr };
            /// Main window size in window units
            U16 _windowWidth{ 0u };
            U16 _windowHeight{ 0u };
            bool _midSession{ false };
        };

        /// Allocates the event buffer and writes a press for every key and button already held. False if already recording.
        [[nodiscard]] bool start( const StartParams& params );
        /// tick is the simulation tick that will see the event
        void observeKey( const KeyEvent& event, U64 tick );
        void observeMouseButton( const MouseButtonEvent& event, U64 tick );
        void observeMouseMove( const MouseMoveEvent& event, U64 tick );
        /// Counts an event a recording cannot hold, such as gamepad or text input
        void observeUnsupported() noexcept;
        /// Ends the recording on tick, releasing everything still held, and frees the buffer. With the hotkey that ended it, the
        /// trailing presses of its chord modifiers are dropped. False if nothing was recording.
        [[nodiscard]] bool stop( U64 tick, const RecordingHotkey* hotkey, InputScript& scriptOut, InputRecordingStats& statsOut );

        [[nodiscard]] bool isRecording() const noexcept { return _isRecording; }
        /// The buffer is full: the owner should stop and save the recording
        [[nodiscard]] bool isFull() const noexcept { return _isFull; }
        [[nodiscard]] const HeldInput& held() const noexcept { return _held; }

      private:
        void observe( const RecordedInputEvent& event, U64 tick );
        void append( RecordedInputEvent event, U64 tick );

        HeldInputDevices _heldDevices;
        HeldInput _held;
        /// Hotkey chord keys held when recording started: their repeats and releases belong to the hotkey
        std::bitset<256> _suppressedKeys;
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

    /// Plays a compiled input script into an input aggregator, one fixed simulation tick at a time. Does not allocate after start.
    class InputPlayer
    {
      public:
        /// Takes the script and starts on tick. A window size the script states must equal the given one: coordinates are never
        /// rescaled. Fails with BUSY while running.
        [[nodiscard]] InputPlaybackError start( InputScript script, U64 tick, U16 windowWidth, U16 windowHeight );
        /// Delivers, in order, every event due on tick. Call once per fixed tick, before scene input is processed.
        /// Releases whatever the script still holds when it ends.
        void update( U64 tick, InputAggregatorInterface& target, DisplayWindow* window );
        /// Ends a running playback early, releasing everything it holds. Safe to call from a callback of an event update delivers:
        /// the update then delivers nothing more.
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

    /// Keeps device keyboard, mouse and gamepad input consistent for the input consumers around a playback, which owns input while it runs.
    /// Device events are dropped during a playback. Keys and buttons held when it starts are released for the consumers, and the
    /// device releases that follow, like those of presses dropped during the playback, are swallowed. Consumers therefore never
    /// see a key stay down after a playback or a release without its press. A key still held when the playback ends comes back
    /// with its next automatic repeat, which reaches the consumers as a new press. A modifier key, which may not repeat, also
    /// comes back with the first key or button event whose modifier mask carries it. A mouse button has no repeats and must be
    /// pressed again. Keys without an engine key code and unknown buttons are not tracked: they are dropped during a playback,
    /// but their later releases pass. Gamepad sticks and triggers held off centre when a playback starts are centred, and come
    /// back with their next motion event; gamepad buttons follow the rules of mouse buttons.
    class DeviceInputGate
    {
      public:
        /// Every device event, before it is routed. False when the event must be dropped. A key repeat that brings a swallowed
        /// key back is turned into a first press. Before an admitted key or button event, delivers to target a press of every
        /// swallowed modifier key its mask carries.
        [[nodiscard]] bool admitKey( KeyEvent& event, bool playbackRunning, InputAggregatorInterface& target, DisplayWindow* window );
        [[nodiscard]] bool admitMouseButton( const MouseButtonEvent& event, bool playbackRunning, InputAggregatorInterface& target, DisplayWindow* window );
        [[nodiscard]] bool admitMouseMove( const MouseMoveEvent& event, bool playbackRunning ) noexcept;
        /// A joystick event without a gamepad slot is not tracked, only dropped while a playback runs
        [[nodiscard]] bool admitJoystick( const JoystickEvent& event, bool playbackRunning ) noexcept;
        /// The gamepad is gone, so nothing it held may be released or swallowed later
        void forgetGamepad( U32 deviceIndex ) noexcept;
        /// A playback starts: delivers a release for every device key and button the consumers hold and swallows their device
        /// releases. Centres every gamepad axis they saw off centre.
        void releaseHeld( InputAggregatorInterface& target, DisplayWindow* window );

        /// Device keys and buttons the consumers saw pressed and not yet released
        [[nodiscard]] const HeldInput& held() const noexcept { return _held; }
        /// Device keys and buttons whose next release is dropped
        [[nodiscard]] const HeldInput& swallowed() const noexcept { return _swallowed; }

      private:
        /// May turn a repeat into a first press. With a target, delivers the swallowed modifier keys the event carries first.
        [[nodiscard]] bool admit( RecordedInputEvent& event, bool playbackRunning, InputAggregatorInterface* target, DisplayWindow* window );
        void restoreModifiers( const RecordedInputEvent& event, InputAggregatorInterface& target, DisplayWindow* window );
        void releaseHeldGamepads( InputAggregatorInterface& target, DisplayWindow* window );

        /// What one open gamepad last told the consumers. SDL numbers gamepad buttons below 32 and has six axes.
        struct GamepadState
        {
            static constexpr size_t MAX_BUTTONS = 32u;
            static constexpr size_t MAX_AXES = 6u;

            std::array<I16, MAX_AXES> _axes{};
            U32 _deviceIndex{ GamepadSlots::NO_DEVICE };
            std::bitset<MAX_BUTTONS> _heldButtons;
            /// Buttons whose next release is dropped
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
