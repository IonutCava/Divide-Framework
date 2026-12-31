// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_EDITOR_IMAGE_FIELD_H_
#define DVD_EDITOR_IMAGE_FIELD_H_

#include "Platform/Headers/NativeFileDialog.h"

namespace Divide
{
    class PlatformContext;

    /// Returns true when the text changed
    bool DrawTextField( const char* label, const char* hint, string& text );
    /// The next field takes the rest of the line
    void DrawFieldLabel( const char* label );
    /// Shown to the user. nullptr if there is none
    void DrawProblem( const char* problem );

    /// Paths to images, typed or browsed for. One object serves every field of a form, because only one can browse at a time
    class ImageFields final : NonCopyable, NonMovable
    {
    public:
        explicit ImageFields( PlatformContext& context ) noexcept;

        /// Fields next to each other need their own ImGui ID. The title and the filter's strings must outlive the dialog
        void draw( const char* hint, const FileDialogFilter& filter, const char* dialogTitle, const ResourcePath& startFolder, string& path );
        /// What the user picks in an open dialog goes to no field
        void forgetDialog() noexcept { _owner = 0u; }
        [[nodiscard]] bool isDialogOpen() const noexcept { return _dialog.isOpen(); }

    private:
        PlatformContext& _context;
        ResourcePath     _folder; ///< The last one an image came from
        NativeFileDialog _dialog;
        U32              _owner        = 0u; ///< ImGui ID of the field that browsed last
        bool             _dialogFailed = false;
    };
}

#endif //DVD_EDITOR_IMAGE_FIELD_H_
