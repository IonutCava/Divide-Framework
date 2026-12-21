/*
   Copyright (c) 2018-2026 DIVIDE-Studio
   Copyright (c) 2009-2026 Ionut Cava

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
#ifndef DVD_INPUT_DEVICE_BINDINGS_H_
#define DVD_INPUT_DEVICE_BINDINGS_H_

#include "Input.h"

namespace Divide::Input
{
    /// Which local player each input device drives. The game binds devices, for example from its lobby.
    /// With one local player every device drives that player; with more, a device with no binding drives nobody.
    /// Keyboards and mice count as one device per type, whatever SDL ID an event carries.
    class DeviceBindings
    {
      public:
        static constexpr PlayerIndex NO_PLAYER = U8_MAX;
        /// One binding per device type per player covers keyboard, mouse and a pad each.
        static constexpr size_t CAPACITY = to_base( InputDeviceType::COUNT ) * Config::MAX_LOCAL_PLAYER_COUNT;

        /// Binds the device to the player, moving it from any other player. False if the player is out of range or the table is full.
        bool bind( const InputDeviceType type, const U32 device, const PlayerIndex player ) noexcept
        {
            if ( player >= Config::MAX_LOCAL_PLAYER_COUNT || type == InputDeviceType::COUNT )
            {
                return false;
            }

            const U32 key = DeviceKey( type, device );
            Entry* freeEntry = nullptr;
            for ( Entry& entry : _entries )
            {
                if ( entry._player == NO_PLAYER )
                {
                    if ( freeEntry == nullptr )
                    {
                        freeEntry = &entry;
                    }
                }
                else if ( entry._type == type && entry._device == key )
                {
                    entry._player = player;
                    return true;
                }
            }

            if ( freeEntry == nullptr )
            {
                return false;
            }

            *freeEntry = Entry{ ._device = key, ._type = type, ._player = player };
            return true;
        }

        void unbindDevice( const InputDeviceType type, const U32 device ) noexcept
        {
            const U32 key = DeviceKey( type, device );
            for ( Entry& entry : _entries )
            {
                if ( entry._player != NO_PLAYER && entry._type == type && entry._device == key )
                {
                    entry = {};
                }
            }
        }

        void unbindPlayer( const PlayerIndex player ) noexcept
        {
            for ( Entry& entry : _entries )
            {
                if ( entry._player == player )
                {
                    entry = {};
                }
            }
        }

        /// The player the device is bound to, or NO_PLAYER.
        [[nodiscard]] PlayerIndex boundPlayer( const InputDeviceType type, const U32 device ) const noexcept
        {
            const U32 key = DeviceKey( type, device );
            for ( const Entry& entry : _entries )
            {
                if ( entry._player != NO_PLAYER && entry._type == type && entry._device == key )
                {
                    return entry._player;
                }
            }

            return NO_PLAYER;
        }

        /// The player the device drives in a scene with playerCount local players, or NO_PLAYER.
        [[nodiscard]] PlayerIndex playerForDevice( const InputDeviceType type, const U32 device, const U8 playerCount ) const noexcept
        {
            return playerCount <= 1u ? PlayerIndex{ 0u } : boundPlayer( type, device );
        }

      private:
        [[nodiscard]] static U32 DeviceKey( const InputDeviceType type, const U32 device ) noexcept
        {
            return type == InputDeviceType::KEYBOARD || type == InputDeviceType::MOUSE ? 0u : device;
        }

        struct Entry
        {
            U32 _device{ 0u };
            InputDeviceType _type{ InputDeviceType::COUNT };
            PlayerIndex _player{ NO_PLAYER };
        };

        std::array<Entry, CAPACITY> _entries{};
    };
} // namespace Divide::Input

#endif //DVD_INPUT_DEVICE_BINDINGS_H_
