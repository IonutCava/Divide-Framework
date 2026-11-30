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
#ifndef DVD_CAMERA_LOOK_LOCK_H_
#define DVD_CAMERA_LOOK_LOCK_H_

namespace Divide
{
    /// Tracks which local players hold camera look. Every player shares one relative mouse mode,
    /// so only the first lock and the last unlock may change it.
    class CameraLookLock
    {
    public:
        enum class Transition : U8
        {
            NONE = 0,
            PLAYER_ONLY,
            FIRST_LOCK,
            LAST_UNLOCK
        };

        [[nodiscard]] Transition setLocked( const PlayerIndex index, const bool lockState ) noexcept
        {
            if ( isLocked( index ) == lockState )
            {
                return Transition::NONE;
            }

            const bool wasAnyLocked = anyLocked();
            _lockedPlayerMask = lockState ? to_U8( _lockedPlayerMask | PlayerBit( index ) )
                                          : to_U8( _lockedPlayerMask & ~PlayerBit( index ) );

            if ( lockState )
            {
                return wasAnyLocked ? Transition::PLAYER_ONLY : Transition::FIRST_LOCK;
            }

            return anyLocked() ? Transition::PLAYER_ONLY : Transition::LAST_UNLOCK;
        }

        [[nodiscard]] bool isLocked( const PlayerIndex index ) const noexcept
        {
            return (_lockedPlayerMask & PlayerBit( index )) != 0u;
        }

        [[nodiscard]] bool anyLocked() const noexcept
        {
            return _lockedPlayerMask != 0u;
        }

        /// Clears every lock bit. Returns LAST_UNLOCK when anything was locked, otherwise NONE.
        [[nodiscard]] Transition releaseAll() noexcept
        {
            if ( !anyLocked() )
            {
                return Transition::NONE;
            }

            _lockedPlayerMask = 0u;
            return Transition::LAST_UNLOCK;
        }

    private:
        static_assert(Config::MAX_LOCAL_PLAYER_COUNT <= 8u, "_lockedPlayerMask holds one bit per local player");

        [[nodiscard]] static U8 PlayerBit( const PlayerIndex index ) noexcept
        {
            DIVIDE_ASSERT( index < Config::MAX_LOCAL_PLAYER_COUNT );
            return to_U8( 1u << index );
        }

        U8 _lockedPlayerMask = 0u;
    };

} //namespace Divide

#endif //DVD_CAMERA_LOOK_LOCK_H_
