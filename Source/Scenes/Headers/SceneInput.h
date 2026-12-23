/*
   Copyright (c) 2018 DIVIDE-Studio
   Copyright (c) 2009 Ionut Cava

   This file is part of DIVIDE Framework.

   Permission is hereby granted, free of charge, to any person obtaining a copy
   of this software
   and associated documentation files (the "Software"), to deal in the Software
   without restriction,
   including without limitation the rights to use, copy, modify, merge, publish,
   distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so,
   subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED,
   INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
   PARTICULAR PURPOSE AND NONINFRINGEMENT.
   IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
   DAMAGES OR OTHER LIABILITY,
   WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
   IN CONNECTION WITH THE SOFTWARE
   OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

 */

#pragma once
#ifndef DVD_SCENE_INPUT_H_
#define DVD_SCENE_INPUT_H_

#include "SceneInputActions.h"
#include "Platform/Input/Headers/DeviceBindings.h"
#include "Platform/Input/Headers/GamepadSlots.h"
#include "Platform/Input/Headers/InputAggregatorInterface.h"

#include <EASTL/bonus/fixed_ring_buffer.h>

namespace Divide
{
    class Scene;

    struct JoystickMapKey
    {
        U32 _id{ 0u };
        Input::JoystickElementType _element{ Input::JoystickElementType::COUNT };

        bool operator==(const JoystickMapKey&) const = default;
    };


    struct JoystickMapKeyHash
    {
        std::size_t operator () ( const JoystickMapKey& p ) const
        {
            size_t hash = 17;
            Util::Hash_combine( hash, p._element, p._id );
            return hash;
        }
    };

    // This is the callback equivalent of PressReleaseAction with IDs resolved
    struct PressReleaseActionCbks
    {
        struct Entry
        {
            fixed_vector<Input::KeyCode, to_base( PressReleaseActions::Modifier::COUNT ), true> _modifiers;
            std::array<vector<DELEGATE<void, InputParams>>, to_base( PressReleaseActions::Action::COUNT )> _actions;
        };

        vector<Entry> _entries;

        void from( const PressReleaseActions& actions, const InputActionList& actionList );
    };

    // Resolved callbacks for each mapped binding. A pointer returned by find or resolve stays valid
    // until the next flush, or, if that flush runs during a dispatch, until the outermost dispatch returns
    class InputBindingCache
    {
      public:
        [[nodiscard]] const PressReleaseActionCbks* findKey( Input::KeyCode key ) const;
        [[nodiscard]] const PressReleaseActionCbks* findMouse( Input::MouseButton button ) const;
        [[nodiscard]] const PressReleaseActionCbks* findJoystick( Input::Joystick device, const JoystickMapKey& key ) const;

        const PressReleaseActionCbks* resolveKey( Input::KeyCode key, const PressReleaseActions& actions, const InputActionList& actionList );
        const PressReleaseActionCbks* resolveMouse( Input::MouseButton button, const PressReleaseActions& actions, const InputActionList& actionList );
        const PressReleaseActionCbks* resolveJoystick( Input::Joystick device, const JoystickMapKey& key, const PressReleaseActions& actions, const InputActionList& actionList );

        void beginDispatch() noexcept;
        void endDispatch();

        /// During a dispatch, retires the current entries instead of freeing them; later lookups resolve again
        void flush();

        [[nodiscard]] size_t retiredCount() const noexcept;

      private:
        using KeyCache = hashMap<Input::KeyCode, PressReleaseActionCbks>;
        using MouseCache = hashMap<Input::MouseButton, PressReleaseActionCbks>;
        // Node-based on purpose: moving or rehashing a map never moves an entry a dispatch is using
        using JoystickCacheEntry = hashMap<JoystickMapKey, PressReleaseActionCbks, JoystickMapKeyHash>;
        using JoystickCache = hashMap<BaseType<Input::Joystick>, JoystickCacheEntry>;

        struct Caches
        {
            KeyCache _keys;
            MouseCache _mice;
            JoystickCache _joysticks;
        };

        Caches _live;
        vector<Caches> _retired;
        size_t _dispatchDepth{ 0u };
    };

    class SceneInput final : public Input::InputAggregatorInterface
    {
      public:

        using KeyMap = hashMap<Input::KeyCode, PressReleaseActions>;
        using MouseMap = hashMap<Input::MouseButton, PressReleaseActions>;
        using JoystickMapEntry = ska::bytell_hash_map<JoystickMapKey, PressReleaseActions, JoystickMapKeyHash>;
        using JoystickMap = ska::bytell_hash_map<BaseType<Input::Joystick>, JoystickMapEntry>;

        struct KeyLogState
        {
            Input::KeyCode _key{ Input::KeyCode::KC_SLEEP };
            Input::InputState _state{ Input::InputState::COUNT };
        };

        struct MouseLogState
        {
            int2 _position{ VECTOR2_ZERO };
            Input::MouseButton _button{ Input::MouseButton::COUNT };
            Input::InputState _state{ Input::InputState::COUNT };
        };

        static constexpr size_t INPUT_LOG_CAPACITY = 128u;

        /// Keeps the newest INPUT_LOG_CAPACITY events; older ones are overwritten
        template<typename T>
        struct InputLog
        {
            eastl::fixed_ring_buffer<T, INPUT_LOG_CAPACITY> _entries = eastl::fixed_ring_buffer<T, INPUT_LOG_CAPACITY>( INPUT_LOG_CAPACITY );
        };

        using KeyLog = InputLog<KeyLogState>;
        using MouseBtnLog = InputLog<MouseLogState>;

        explicit SceneInput( Scene& parentScene );

        [[nodiscard]] bool onKeyInternal(Input::KeyEvent& argInOut) override;
        [[nodiscard]] bool onMouseMovedInternal(Input::MouseMoveEvent& argInOut) override;
        [[nodiscard]] bool onMouseButtonInternal(Input::MouseButtonEvent& argInOut) override;
        [[nodiscard]] bool onJoystickButtonInternal(Input::JoystickEvent& argInOut) override;
        [[nodiscard]] bool onJoystickAxisMovedInternal(Input::JoystickEvent& argInOut) override;
        [[nodiscard]] bool onJoystickPovMovedInternal(Input::JoystickEvent& argInOut) override;
        [[nodiscard]] bool onJoystickBallMovedInternal(Input::JoystickEvent& argInOut) override;
        [[nodiscard]] bool onJoystickRemapInternal(Input::JoystickEvent& argInOut) override;
        [[nodiscard]] bool onTextInputInternal(Input::TextInputEvent& argInOut) override;
        [[nodiscard]] bool onTextEditInternal(Input::TextEditEvent& argInOut) override;
        [[nodiscard]] bool onDeviceAddOrRemoveInternal(Input::InputEvent& argInOut) override;

        /// Returns false if the key is already assigned and couldn't be merged
        /// Call removeKeyMapping for the specified key first
        bool addKeyMapping( Input::KeyCode key, const PressReleaseActions::Entry& keyCbks );
        /// Returns false if the key wasn't previously assigned
        bool removeKeyMapping( Input::KeyCode key );
        /// Returns the key's resolved callbacks, or nullptr if the key has no mapping.
        /// The result stays valid until the next flushCache()
        [[nodiscard]] const PressReleaseActionCbks* getKeyMapping( Input::KeyCode key );

        /// Returns false if the button is already assigned.
        /// Call removeButtonMapping for the specified key first
        bool addMouseMapping( Input::MouseButton button, const PressReleaseActions::Entry& btnCbks );
        /// Returns false if the button wasn't previously assigned
        bool removeMouseMapping( Input::MouseButton button );
        /// Returns the button's resolved callbacks, or nullptr if the button has no mapping.
        /// The result stays valid until the next flushCache()
        [[nodiscard]] const PressReleaseActionCbks* getMouseMapping( Input::MouseButton button );

        /// Returns false if the button is already assigned.
        /// Call removeJoystickMapping for the specified key first
        bool addJoystickMapping( Input::Joystick device, Input::JoystickElementType elementType, U32 id, const PressReleaseActions::Entry& btnCbks );
        /// Returns false if the button wasn't previously assigned
        bool removeJoystickMapping( Input::Joystick device, Input::JoystickElementType elementType, U32 id );
        /// Returns the element's resolved callbacks, or nullptr if the element has no mapping.
        /// The result stays valid until the next flushCache()
        [[nodiscard]] const PressReleaseActionCbks* getJoystickMapping( Input::Joystick device, Input::JoystickElementType elementType, U32 id );


        InputActionList& actionList() noexcept;

        /// The player the device drives. Scene callbacks only see devices that drive a player; any other device gets player 0.
        [[nodiscard]] PlayerIndex getPlayerIndexForDevice( Input::InputDeviceType deviceType, U32 deviceIndex ) const;

        /// Binds a device to a local player. Keyboard and mouse start with the first player to join. See Input::DeviceBindings.
        bool bindDevice( PlayerIndex player, Input::InputDeviceType deviceType, U32 deviceIndex );
        void unbindDevice( Input::InputDeviceType deviceType, U32 deviceIndex );
        /// Binds the lowest-slot open gamepad that drives nobody. Returns its device ID, or GamepadSlots::NO_DEVICE if every open pad is bound.
        U32 bindFirstFreeGamepad( PlayerIndex player );
        [[nodiscard]] const Input::DeviceBindings& deviceBindings() const noexcept { return _deviceBindings; }

        /// Called from an input callback, running dispatches keep their callbacks and later lookups see the current mappings
        void flushCache();

        void onPlayerAdd( U8 index );
        void onPlayerRemove( U8 index );

        void onSetActive();
        void onRemoveActive();

        protected:
        bool handleCallbacks( const PressReleaseActionCbks* cbks,
                              const InputParams& params,
                              bool onPress );

        /// False for a device that drives no player; its events are dropped.
        [[nodiscard]] bool drivesPlayer( const Input::InputEvent& event ) const noexcept;
        /// Call when a device changes player: its release events no longer reach the player it was moving.
        /// This also stops movement the player holds on another device, because devices share one movement state.
        void releaseHeldMovement( PlayerIndex player ) noexcept;
        /// The same for every player, for when any device may have changed player
        void releaseHeldMovement() noexcept;

      private:
        Scene& _parentScene;

        KeyMap _keyMap;
        MouseMap _mouseMap;
        JoystickMap _joystickMap;

        InputBindingCache _bindingCache;

        InputActionList _actionList;

        std::array<KeyLog, Config::MAX_LOCAL_PLAYER_COUNT> _keyLog;
        std::array<MouseBtnLog, Config::MAX_LOCAL_PLAYER_COUNT> _mouseBtnLog;

        Input::DeviceBindings _deviceBindings;

    };  // SceneInput

    FWD_DECLARE_MANAGED_CLASS( SceneInput );

}  // namespace Divide
#endif  //DVD_SCENE_INPUT_H_
