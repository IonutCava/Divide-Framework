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
#ifndef DVD_NATIVE_FILE_DIALOG_H_
#define DVD_NATIVE_FILE_DIALOG_H_

#include "Platform/File/Headers/ResourcePath.h"

struct SDL_Window;

namespace Divide
{
    struct FileDialogFilter
    {
        const char* _name = nullptr;
        const char* _extensions = nullptr; ///< "png;jpg", or "*" for every file
    };

    /// The system's own dialog for picking a file. The application keeps running while it is open.
    class NativeFileDialog final : NonCopyable, NonMovable
    {
      public:
        /// Copies the title and filter strings into internal state, so callers do not need to keep them alive.
        void open( SDL_Window* parent, const char* title, const ResourcePath& startLocation, std::span<const FileDialogFilter> filters = {} );

        [[nodiscard]] bool isOpen() const noexcept;
        /// Returns the picked file once. Empty while the dialog is open and after a cancel.
        [[nodiscard]] ResourcePath takeSelection();
        /// Returns true once if the system couldn't show the dialog.
        [[nodiscard]] bool takeFailure();

      private:
        struct State;
        std::shared_ptr<State> _state;
    };
} //namespace Divide

#endif //DVD_NATIVE_FILE_DIALOG_H_
