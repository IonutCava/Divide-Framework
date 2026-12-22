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
#ifndef DVD_INPUT_GAMEPAD_SLOTS_H_
#define DVD_INPUT_GAMEPAD_SLOTS_H_

#include "Input.h"

namespace Divide::Input
{
    /// Gives each open gamepad a stable joystick slot, so the joystick1..N bindings follow a pad
    /// rather than its device ID, which grows with every reconnect. A slot frees when its pad closes.
    class GamepadSlots
    {
      public:
        static constexpr size_t CAPACITY = to_base( Joystick::COUNT );
        static constexpr U32 NO_DEVICE = 0u;

        /// The device's slot, taking the lowest free one for a new device. Joystick::COUNT when every slot is taken.
        Joystick acquire( const U32 deviceID ) noexcept
        {
            if ( deviceID == NO_DEVICE )
            {
                return Joystick::COUNT;
            }

            if ( const Joystick existing = find( deviceID ); existing != Joystick::COUNT )
            {
                return existing;
            }

            for ( size_t slot = 0u; slot < CAPACITY; ++slot )
            {
                if ( _devices[slot] == NO_DEVICE )
                {
                    _devices[slot] = deviceID;
                    return static_cast<Joystick>(slot);
                }
            }

            return Joystick::COUNT;
        }

        /// The device's slot, or Joystick::COUNT if it has none.
        [[nodiscard]] Joystick find( const U32 deviceID ) const noexcept
        {
            if ( deviceID != NO_DEVICE )
            {
                for ( size_t slot = 0u; slot < CAPACITY; ++slot )
                {
                    if ( _devices[slot] == deviceID )
                    {
                        return static_cast<Joystick>(slot);
                    }
                }
            }

            return Joystick::COUNT;
        }

        /// Frees the device's slot and returns it, or Joystick::COUNT if it had none.
        Joystick release( const U32 deviceID ) noexcept
        {
            const Joystick slot = find( deviceID );
            if ( slot != Joystick::COUNT )
            {
                _devices[to_base( slot )] = NO_DEVICE;
            }

            return slot;
        }

        /// The device in a slot, or NO_DEVICE.
        [[nodiscard]] U32 device( const Joystick slot ) const noexcept
        {
            return slot == Joystick::COUNT ? NO_DEVICE : _devices[to_base( slot )];
        }

      private:
        std::array<U32, CAPACITY> _devices{};
    };
} // namespace Divide::Input

#endif //DVD_INPUT_GAMEPAD_SLOTS_H_
