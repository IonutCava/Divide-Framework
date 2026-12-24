// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_EDITOR_GROUND_MATERIAL_WIDGET_H_
#define DVD_EDITOR_GROUND_MATERIAL_WIDGET_H_

#include "ImageField.h"
#include "Environment/Terrain/Headers/GroundMaterial.h"

namespace Divide
{
    class TaskPool;

    /// The dialog that makes a ground material from the user's images
    class GroundMaterialWidget final : NonCopyable, NonMovable
    {
    public:
        explicit GroundMaterialWidget( TaskPool& taskPool ) noexcept;

        void openDialog();
        /// Call every frame, always with the same ImGui ID stack. Returns the name of a material once, when it is ready
        [[nodiscard]] std::optional<string> drawDialog();

    private:
        struct Job;

        void drawSettings();
        void drawImage( const char* label, const char* hint, string& path );

    private:
        TaskPool&              _taskPool;
        GroundMaterialSettings _settings;
        ImageFields            _images;
        std::shared_ptr<Job>   _job; ///< The last one, until it succeeds
        const char*            _nameProblem     = nullptr;
        bool                   _dialogRequested = false;
    };
}

#endif //DVD_EDITOR_GROUND_MATERIAL_WIDGET_H_
