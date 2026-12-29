// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_EDITOR_MATERIAL_PREVIEW_H_
#define DVD_EDITOR_MATERIAL_PREVIEW_H_

#include "Editor/Headers/PreviewView.h"
#include "Platform/Video/Buffers/RenderTarget/Headers/RenderTarget.h"

namespace Divide
{
    class Editor;
    class Material;
    class MaterialAppearance;
    class SceneGraph;

    /// A sphere, cube or plane that shows a material in studio light, apart from the scene
    class MaterialPreview final : NonCopyable, NonMovable
    {
    public:
        enum class Shape : U8
        {
            SPHERE = 0u,
            CUBE,
            PLANE,
            COUNT
        };

        explicit MaterialPreview( Editor& editor );
        ~MaterialPreview();

        /// Fills the rest of the ImGui window. Shows the saved look while Compare is held
        void draw( SceneGraph& sceneGraph, const Material& material, const MaterialAppearance& saved );
        /// Creates and replaces what draw() asked for. Nodes can't change at any other time
        void frameEnded();
        /// Call before the scene unloads
        void release();

        /// The picture is out of date
        [[nodiscard]] bool needsRender() const noexcept;
        /// Call only when the picture is rendered in this frame
        [[nodiscard]] PreviewView nextView();

    private:
        /// These two return true while the saved look should be shown
        [[nodiscard]] bool drawToolbar();
        [[nodiscard]] bool drawPicture();
        void dress( const MaterialAppearance& look );
        void redraw() noexcept;
        void resetCamera();
        void destroyNode();

    private:
        Editor& _editor;
        Camera* _camera{ nullptr };
        SceneGraph* _sceneGraph{ nullptr }; ///< Owns the node
        SceneGraphNode* _node{ nullptr };
        std::unique_ptr<const MaterialAppearance> _look;
        std::array<RenderTargetHandle, 2u> _targets{};
        size_t _shown{ 0u }; ///< Target of the last complete picture. The next one goes into the other
        vec2<U16> _size{};
        Shape _shape{ Shape::SPHERE };
        Shape _nodeShape{ Shape::COUNT };
        U8 _rendersLeft{ 0u };
        U8 _framesHidden{ 0u };
        bool _drawn{ false };
        bool _resizable{ false };
        bool _hasPicture{ false };
        bool _nextRendered{ false };
        bool _frameShape{ true };
        bool _shaderPending{ false }; ///< Set by the render pass
    };
} //namespace Divide

#endif //DVD_EDITOR_MATERIAL_PREVIEW_H_
