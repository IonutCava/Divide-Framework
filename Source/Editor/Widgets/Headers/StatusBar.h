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
#ifndef DVD_EDITOR_STATUS_BAR_H_
#define DVD_EDITOR_STATUS_BAR_H_

#include "Core/Headers/PlatformContextComponent.h"

namespace Divide
{
    class StatusBar final : public PlatformContextComponent
    {
        static constexpr size_t MAX_MESSAGE_LENGTH  = 255u;
        static constexpr size_t MAX_QUEUED_MESSAGES = 16u;

        struct Message
        {
            std::array<char, MAX_MESSAGE_LENGTH + 1u> _text{};
            U16                                       _length     = 0u;
            F32 _durationMS = 0.f;
            bool _error = false;
        };

        public:
            explicit StatusBar(PlatformContext& context) noexcept;

            void draw(bool readOnly) const;
            void update(U64 deltaTimeUS) noexcept;

            void showMessage( std::string_view message, F32 durationMS, bool error ) noexcept;

        private:
            std::array<Message, MAX_QUEUED_MESSAGES> _messages{};
            U8                                       _head  = 0u;
            U8                                       _count = 0u;
    };

    FWD_DECLARE_MANAGED_CLASS(StatusBar);
} //namespace Divide

#endif //DVD_EDITOR_STATUS_BAR_H_
