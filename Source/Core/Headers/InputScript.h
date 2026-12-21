// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_CORE_INPUT_SCRIPT_H_
#define DVD_CORE_INPUT_SCRIPT_H_

#include "Platform/Input/Headers/Input.h"

namespace Divide::Input
{
    enum class RecordedInputType : U8
    {
        KEY          = 0u,
        MOUSE_BUTTON = 1u,
        MOUSE_MOVE   = 2u,
        MOUSE_WHEEL  = 3u,
        COUNT
    };

    /// Mouse coordinates are stored in thousandths of a window unit, so the text form holds them exactly
    constexpr I32 INPUT_COORDINATE_SCALE = 1000;

    /// One keyboard or mouse event as the Kernel received it
    struct RecordedInputEvent
    {
        /// Simulation ticks from the start of the recording or script to the first tick that sees the event
        U32 _tick{ 0u };
        /// MOUSE_BUTTON and MOUSE_MOVE: cursor position in the window, in thousandths of a window unit
        I32 _absX{ 0 };
        I32 _absY{ 0 };
        /// MOUSE_MOVE: motion since the previous event, in thousandths of a window unit
        I32 _relX{ 0 };
        I32 _relY{ 0 };
        /// MOUSE_WHEEL: whole scroll ticks, positive to the right and away from the user
        I32 _wheelX{ 0 };
        I32 _wheelY{ 0 };
        /// MOUSE_WHEEL: the scrolled amount in thousandths of a tick. Precise scrolling moves it without whole ticks.
        I32 _wheelAmountX{ 0 };
        I32 _wheelAmountY{ 0 };
        U32 _deviceIndex{ 0u };
        /// KEY and MOUSE_BUTTON: KeyModifier bits
        U16 _modMask{ 0u };
        RecordedInputType _type{ RecordedInputType::COUNT };
        /// KEY: KeyCode. MOUSE_BUTTON: MouseButton.
        U8 _code{ 0u };
        InputState _state{ InputState::PRESSED };
        /// KEY: a press the operating system repeated while the key stayed down
        bool _isRepeat{ false };

        bool operator==( const RecordedInputEvent& ) const = default;
    };
    static_assert( std::is_trivially_copyable_v<RecordedInputEvent> );

    /// The compiled form is a flat op list that a player walks one tick at a time. New op types extend it without changing EVENT or WAIT_TICKS.
    enum class InputScriptOpType : U8
    {
        /// Delivers InputScript::_events[_value] on the current tick
        EVENT      = 0u,
        /// Resumes _value ticks later
        WAIT_TICKS = 1u,
        COUNT
    };

    struct InputScriptOp
    {
        U32 _value{ 0u };
        InputScriptOpType _type{ InputScriptOpType::COUNT };

        bool operator==( const InputScriptOp& ) const = default;
    };

    struct InputScript
    {
        vector<RecordedInputEvent> _events;
        vector<InputScriptOp> _ops;
        /// Ticks from the start to the end of the last op
        U32 _durationTicks{ 0u };
        /// Window size, in window units, that absolute mouse coordinates refer to. Zero when the script does not state one.
        U16 _windowWidth{ 0u };
        U16 _windowHeight{ 0u };
        /// Recorded from a running session instead of from a fresh start of the scene
        bool _startsMidSession{ false };
    };

    /// Keys and mouse buttons held according to an event stream
    struct HeldInput
    {
        std::bitset<256> _keys;
        std::bitset<to_base( MouseButton::COUNT )> _buttons;

        void apply( const RecordedInputEvent& event ) noexcept;
        [[nodiscard]] bool isHeld( const RecordedInputEvent& event ) const noexcept;
        [[nodiscard]] bool any() const noexcept;
        /// KeyModifier bits of the held modifier keys
        [[nodiscard]] U16 modifierMask() const noexcept;
    };

    /// KeyModifier bits that stay set while a lock is on (Num, Caps, Mode), whatever is held
    constexpr U16 LOCK_MODIFIER_MASK = to_base( KeyModifier::NUM ) | to_base( KeyModifier::CAPS ) | to_base( KeyModifier::MODE );

    /// The name an .inputscript uses for a key: its SDL key name with spaces written as '_'. Empty for keys without one.
    [[nodiscard]] std::string ScriptKeyName( KeyCode key );
    /// Case-insensitive inverse of ScriptKeyName. KC_UNASSIGNED for unknown names.
    [[nodiscard]] KeyCode ScriptKeyFromName( std::string_view name );

    /// Parses an ".inputscript". On failure, errorOut names the line and scriptOut is left unchanged. Never throws.
    [[nodiscard]] bool ParseInputScript( std::string_view text, InputScript& scriptOut, std::string& errorOut );
    /// The text form of the script's events and waits, one line per event. Parsing it gives the same events on the same ticks.
    [[nodiscard]] std::string WriteInputScript( const InputScript& script );

    [[nodiscard]] bool LoadInputScript( const ResourcePath& filePath, std::string_view fileName, InputScript& scriptOut, std::string& errorOut );
    [[nodiscard]] bool SaveInputScript( const InputScript& script, const ResourcePath& filePath, std::string_view fileName, std::string& errorOut );
} // namespace Divide::Input

#endif // DVD_CORE_INPUT_SCRIPT_H_
