/*
   Copyright (c) 2026 DIVIDE-Studio
   This file is part of DIVIDE Framework.
   SPDX-License-Identifier: MIT
*/

#pragma once
#ifndef DVD_HEAT_HAZE_PRE_RENDER_OPERATOR_H_
#define DVD_HEAT_HAZE_PRE_RENDER_OPERATOR_H_

#include "Rendering/PostFX/Headers/PreRenderOperator.h"
#include "Rendering/HeatHaze/Headers/HeatHaze.h"
#include "Platform/Video/Headers/UniformDataSnapshots.h"

namespace Divide {

class Scene;
class ShaderProgram;

/// Bends the finished scene colour behind the active scene's heat haze volumes. Costs nothing while none is in view.
class HeatHazePreRenderOperator final : public PreRenderOperator {
   public:
    HeatHazePreRenderOperator(GFXDevice& context, PreRenderBatch& parent, std::atomic_uint& taskCounter);
    ~HeatHazePreRenderOperator() override;

    [[nodiscard]] bool execute(PlayerIndex idx, const CameraSnapshot& cameraSnapshot, const RenderTargetHandle& input, const RenderTargetHandle& output, GFX::CommandBuffer& bufferInOut) override;
    [[nodiscard]] bool ready() const noexcept override;

   private:
    [[nodiscard]] const Scene* activeScene() const;

   private:
    /// All views are recorded before the first one is submitted, so each view's commands read their own copy
    UniformDataSnapshots _viewUniforms{ Config::MAX_LOCAL_PLAYER_COUNT };
    SamplerDescriptor _linearSampler{};
    SamplerDescriptor _nearestSampler{};
    Handle<ShaderProgram> _shader{ INVALID_HANDLE<ShaderProgram> };
    Pipeline* _pipeline{ nullptr };
};

}  // namespace Divide

#endif //DVD_HEAT_HAZE_PRE_RENDER_OPERATOR_H_
