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

    constexpr I32 INPUT_COORDINATE_SCALE = 1000; ///< Coordinates are stored in thousandths, so the text form holds them exactly

    struct RecordedInputEvent
    {
        U32 _tick{ 0u }; ///< From the start of the recording to the first tick that sees the event
        I32 _absX{ 0 }; ///< Thousandths of a window unit
        I32 _absY{ 0 };
        I32 _relX{ 0 };
        I32 _relY{ 0 };
        I32 _wheelX{ 0 }; ///< Whole scroll ticks
        I32 _wheelY{ 0 };
        I32 _wheelAmountX{ 0 }; ///< Thousandths of a scroll tick
        I32 _wheelAmountY{ 0 };
        U32 _deviceIndex{ 0u };
        U16 _modMask{ 0u }; ///< KeyModifier bits
        RecordedInputType _type{ RecordedInputType::COUNT };
        U8 _code{ 0u }; ///< KeyCode or MouseButton
        InputState _state{ InputState::PRESSED };
        bool _isRepeat{ false };

        bool operator==( const RecordedInputEvent& ) const = default;
    };
    static_assert( std::is_trivially_copyable_v<RecordedInputEvent> );

    enum class InputScriptOpType : U8
    {
        EVENT      = 0u, ///< Delivers _events[_value]
        WAIT_TICKS = 1u, ///< Resumes _value ticks later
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
        U32 _durationTicks{ 0u };
        U16 _windowWidth{ 0u }; ///< Window units; zero when the script states no size
        U16 _windowHeight{ 0u };
        bool _startsMidSession{ false };
    };

    struct HeldInput
    {
        std::bitset<256> _keys;
        std::bitset<to_base( MouseButton::COUNT )> _buttons;

        void apply( const RecordedInputEvent& event ) noexcept;
        [[nodiscard]] bool isHeld( const RecordedInputEvent& event ) const noexcept;
        [[nodiscard]] bool any() const noexcept;
        [[nodiscard]] U16 modifierMask() const noexcept;
    };

    constexpr U16 LOCK_MODIFIER_MASK = to_base( KeyModifier::NUM ) | to_base( KeyModifier::CAPS ) | to_base( KeyModifier::MODE );

    /// The SDL key name with spaces written as '_'. Empty for keys without one.
    [[nodiscard]] std::string ScriptKeyName( KeyCode key );
    /// Case-insensitive. KC_UNASSIGNED for unknown names.
    [[nodiscard]] KeyCode ScriptKeyFromName( std::string_view name );

    /// On failure, errorOut names the line and scriptOut is left unchanged
    [[nodiscard]] bool ParseInputScript( std::string_view text, InputScript& scriptOut, std::string& errorOut );
    [[nodiscard]] std::string WriteInputScript( const InputScript& script );

    [[nodiscard]] bool LoadInputScript( const ResourcePath& filePath, std::string_view fileName, InputScript& scriptOut, std::string& errorOut );
    [[nodiscard]] bool SaveInputScript( const InputScript& script, const ResourcePath& filePath, std::string_view fileName, std::string& errorOut );
} // namespace Divide::Input

#endif // DVD_CORE_INPUT_SCRIPT_H_
