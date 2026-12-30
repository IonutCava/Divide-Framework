// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_EDITOR_PREVIEW_VIEW_H_
#define DVD_EDITOR_PREVIEW_VIEW_H_

namespace Divide
{
    class Camera;
    class SceneGraphNode;

    /// What the NODE_PREVIEW stage draws in one frame. Nothing without a camera
    struct PreviewView
    {
        Camera* _camera{ nullptr };
        SceneGraphNode* _detachedRoot{ nullptr }; ///< Null for a node of the scene
        I64 _nodeGUID{ 0 };
        RenderTargetID _target{ INVALID_RENDER_TARGET_ID };
        bool* _pendingShaderOut{ nullptr }; ///< Set to true while a shader of the view is building
    };
} //namespace Divide

#endif //DVD_EDITOR_PREVIEW_VIEW_H_
