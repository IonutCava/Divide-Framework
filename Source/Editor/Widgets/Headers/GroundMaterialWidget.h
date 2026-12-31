// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_EDITOR_GROUND_MATERIAL_WIDGET_H_
#define DVD_EDITOR_GROUND_MATERIAL_WIDGET_H_

#include "ImageField.h"
#include "Environment/Terrain/Headers/GroundMaterial.h"

namespace Divide
{
    /// The dialog that makes a ground material from the user's images
    class GroundMaterialWidget final : NonCopyable, NonMovable
    {
    public:
        explicit GroundMaterialWidget( PlatformContext& context ) noexcept;

        void openDialog();
        /// Call every frame while it is open, always with the same ImGui ID stack. Returns the name of a material once, when it is ready
        [[nodiscard]] std::optional<string> drawDialog();
        /// True from openDialog until the dialog closes
        [[nodiscard]] bool isOpen() const noexcept { return _isOpen; }

    private:
        struct Job;

        void drawSettings();
        void drawImage( const char* label, const char* hint, string& path );

    private:
        PlatformContext&       _context;
        GroundMaterialSettings _settings;
        ImageFields            _images;
        std::shared_ptr<Job>   _job; ///< The last one, until it succeeds
        const char*            _nameProblem     = nullptr;
        bool                   _dialogRequested = false;
        bool                   _isOpen          = false;
    };
}

#endif //DVD_EDITOR_GROUND_MATERIAL_WIDGET_H_
