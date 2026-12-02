/*
   Copyright (c) 2026 DIVIDE-Studio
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
#ifndef DVD_FRAME_FORMAT_H_
#define DVD_FRAME_FORMAT_H_

#include "FrameArena.h"

#include <string_view>

namespace Divide::Util
{
    namespace detail
    {
        /// Formats into the calling thread's frame arena. NUL-terminated, never truncated.
        [[nodiscard]] std::string_view FrameVFormat( std::string_view format, fmt::format_args args );
    } // namespace detail

    /// Runtime-grammar formatting into the frame arena. The result (length excludes the NUL) lives until the
    /// thread's arena is reset or rewound. Only valid where Memory::ThreadFrameArenaAvailable() holds.
    template<typename... Args>
    [[nodiscard]] std::string_view FrameFormat( const std::string_view format, Args&&... args )
    {
        return detail::FrameVFormat( format, fmt::make_format_args( args... ) );
    }
} // namespace Divide::Util

#endif //DVD_FRAME_FORMAT_H_
