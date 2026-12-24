// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_EDITOR_IMAGE_FIELD_H_
#define DVD_EDITOR_IMAGE_FIELD_H_

#include <ImGuiMisc/imguifilesystem/imguifilesystem.h>

namespace Divide
{
    /// Returns true when the text changed
    bool DrawTextField( const char* label, const char* hint, string& text );

    /// Paths to images, typed or browsed for. One object serves every field of a form, because only one can browse at a time
    class ImageFields final : NonCopyable, NonMovable
    {
    public:
        /// Fields next to each other need their own ImGui ID. extensions looks like ".png;.jpg"
        void draw( const char* hint, const char* extensions, const char* dialogTitle, string& path );
        void closeDialog() { _dialog.reset(); }

    private:
        string                         _folder;     ///< The last one an image came from
        std::optional<ImGuiFs::Dialog> _dialog;     ///< Only while the user browses
        ImGuiID                        _owner = 0u; ///< The field that browses
    };
}

#endif //DVD_EDITOR_IMAGE_FIELD_H_
