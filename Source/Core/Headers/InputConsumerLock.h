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
#ifndef DVD_CORE_INPUT_CONSUMER_LOCK_H_
#define DVD_CORE_INPUT_CONSUMER_LOCK_H_

namespace Divide
{
    /// Order is very important! This is the order in which input will be checked against
    /// and all input consumers may modify the passed in event for later layers to use
    /// (e.g. the editor may remap mouse positions to match the scene view)
    enum class InputConsumerType : U8
    {
        Editor,
        GUI,
        Scene,
        COUNT
    };

    /// Records which input consumers a kernel input lock shuts out. It is separate from each consumer's
    /// own processInput() flag, which the consumer's owner sets (for example while the editor is closed),
    /// so releasing a lock never re-enables a consumer that its owner turned off.
    class InputConsumerLock
    {
    public:
        /// Shuts out every consumer except owner. COUNT shuts out every consumer.
        void lockTo( const InputConsumerType owner ) noexcept
        {
            _lockedOutMask = to_U8( _lockedOutMask | OthersMask( owner ) );
        }

        /// Lets back in every consumer that lockTo( owner ) shut out. COUNT lets every consumer back in.
        void unlockFrom( const InputConsumerType owner ) noexcept
        {
            _lockedOutMask = to_U8( _lockedOutMask & ~OthersMask( owner ) );
        }

        [[nodiscard]] bool isLockedOut( const InputConsumerType type ) const noexcept
        {
            return (_lockedOutMask & ConsumerBit( type )) != 0u;
        }

        [[nodiscard]] bool anyLockedOut() const noexcept
        {
            return _lockedOutMask != 0u;
        }

    private:
        static_assert(to_base( InputConsumerType::COUNT ) <= 8u, "_lockedOutMask holds one bit per input consumer");

        static constexpr U8 AllConsumersMask = to_U8( (1u << to_base( InputConsumerType::COUNT )) - 1u );

        [[nodiscard]] static U8 ConsumerBit( const InputConsumerType type ) noexcept
        {
            DIVIDE_ASSERT( type != InputConsumerType::COUNT );
            return to_U8( 1u << to_base( type ) );
        }

        [[nodiscard]] static U8 OthersMask( const InputConsumerType owner ) noexcept
        {
            return owner == InputConsumerType::COUNT ? AllConsumersMask : to_U8( AllConsumersMask & ~ConsumerBit( owner ) );
        }

        U8 _lockedOutMask = 0u;
    };

} //namespace Divide

#endif //DVD_CORE_INPUT_CONSUMER_LOCK_H_
