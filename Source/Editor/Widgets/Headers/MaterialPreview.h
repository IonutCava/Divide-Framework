// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_EDITOR_MATERIAL_PREVIEW_H_
#define DVD_EDITOR_MATERIAL_PREVIEW_H_

#include "Core/Math/BoundingVolumes/Headers/BoundingBox.h"
#include "Editor/Headers/PreviewView.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Platform/Video/Buffers/RenderTarget/Headers/RenderTarget.h"

namespace Divide
{
    class Editor;
    class Material;
    class MaterialAppearance;
    class SceneGraph;
    class ShaderProgram;

    /// A simple shape or the object itself, shown with a material in studio light, apart from the scene
    class MaterialPreview final : NonCopyable, NonMovable
    {
    public:
        enum class Shape : U8
        {
            SPHERE = 0u,
            CUBE,
            PLANE,
            OWN_MESH,
            COUNT
        };

        enum class Background : U8
        {
            GREY = 0u,
            BLACK,
            WHITE,
            CHECKER,
            COUNT
        };

        enum class Lighting : U8
        {
            STUDIO = 0u,
            SCENE,
            COUNT
        };

        explicit MaterialPreview( Editor& editor );
        ~MaterialPreview();

        /// Fills the rest of the ImGui window. Shows the saved look while Compare is held
        void draw( SceneGraphNode& owner, const Material& material, const MaterialAppearance& saved );
        /// Creates and replaces what draw() asked for. Nodes can't change at any other time
        void frameEnded();
        /// Call before the scene unloads
        void release();
        void redraw() noexcept;

        [[nodiscard]] bool needsRender() const noexcept;
        /// Call only when the picture is rendered in this frame
        [[nodiscard]] PreviewView nextView();

    private:
        /// These two return true while the saved look should be shown
        [[nodiscard]] bool drawToolbar();
        [[nodiscard]] bool drawPicture();
        void dress( const MaterialAppearance& look );
        void resetCamera();
        /// The chosen one, or a sphere for an object without a mesh of its own
        [[nodiscard]] Shape shownShape() const noexcept;
        void updateNode();
        void createNode( SceneGraphNodeDescriptor& descriptor );
        void showOwnMesh( const SceneGraphNode& owner );
        /// Copies how the object is turned, scaled and animated now
        void followOwner( const SceneGraphNode& owner );
        void followSceneLight();
        void destroyNode();
        /// Null if its shader failed to load
        [[nodiscard]] const Pipeline* checkerPipeline();

    private:
        Editor& _editor;
        Camera* _camera{ nullptr };
        SceneGraph* _sceneGraph{ nullptr };
        SceneGraphNode* _node{ nullptr };
        const Pipeline* _checkerPipeline{ nullptr };
        std::unique_ptr<const MaterialAppearance> _look;
        SceneNodeHandle _heldMesh{}; ///< The submesh on show needs its mesh, even if the object is gone
        BoundingBox _meshBounds{};
        float4 _sceneLight{ VECTOR4_ZERO }; ///< See SceneShaderData::previewLight
        float3 _sunDirection{ VECTOR3_ZERO };
        I64 _ownerGUID{ -1 }; ///< The object that the material is on
        I64 _shownOwnerGUID{ -1 };
        std::array<RenderTargetHandle, 2u> _targets{};
        size_t _shown{ 0u }; ///< Target of the last complete picture. The next one goes into the other
        Handle<ShaderProgram> _checkerShader{ INVALID_HANDLE<ShaderProgram> };
        F32 _radius{ Config::EditorPreview::MATERIAL_SHAPE_RADIUS };
        F32 _checkerCell{ 1.f };
        U32 _skyLightRevision{ 0u };
        vec2<U16> _size{};
        Shape _shape{ Shape::SPHERE };
        Shape _nodeShape{ Shape::COUNT };
        Background _background{ Background::GREY };
        Lighting _lighting{ Lighting::STUDIO };
        U8 _rendersLeft{ 0u };
        U8 _framesHidden{ 0u };
        bool _drawn{ false };
        bool _resizable{ false };
        bool _hasPicture{ false };
        bool _nextRendered{ false };
        bool _frameShape{ true };
        bool _hasOwnMesh{ false };
        bool _shaderPending{ false }; ///< Set by the render pass
    };
} //namespace Divide

#endif //DVD_EDITOR_MATERIAL_PREVIEW_H_
