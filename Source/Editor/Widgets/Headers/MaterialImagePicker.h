// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_EDITOR_MATERIAL_IMAGE_PICKER_H_
#define DVD_EDITOR_MATERIAL_IMAGE_PICKER_H_

#include "Geometry/Material/Headers/Material.h"
#include "Platform/Headers/NativeFileDialog.h"

namespace Divide
{
    /// Finds image files for materials and loads them in the background, so that a material keeps its old image until the new one is ready
    class MaterialImagePicker final : NonCopyable, NonMovable
    {
    public:
        struct Image
        {
            I64 _nodeGUID{ -1 };
            Handle<Material> _material{ INVALID_HANDLE<Material> };
            Handle<Texture> _texture{ INVALID_HANDLE<Texture> };
            TextureSlot _slot{ TextureSlot::COUNT };
        };

        /// Asks for the file. The image's texture is not used
        void browse( SDL_Window* parent, const Image& target );
        /// Copies the file to the project's textures first if it lies elsewhere
        void load( const ResourcePath& file, const Image& target );
        /// Returns the next loaded image, whose texture then belongs to the caller. Call it every frame until it returns nothing
        [[nodiscard]] std::optional<Image> takeLoaded();
        /// What went wrong since the last call, or nullptr
        [[nodiscard]] const char* takeProblem() noexcept;

        [[nodiscard]] bool isDialogOpen() const noexcept;
        [[nodiscard]] bool isLoading( I64 nodeGUID, TextureSlot slot ) const noexcept;
        /// Waits for the loading images and lets go of them
        void clear();

    private:
        NativeFileDialog _dialog;
        Image _dialogTarget;
        vector<Image> _loading;
        const char* _problem{ nullptr };
    };
} //namespace Divide

#endif //DVD_EDITOR_MATERIAL_IMAGE_PICKER_H_
