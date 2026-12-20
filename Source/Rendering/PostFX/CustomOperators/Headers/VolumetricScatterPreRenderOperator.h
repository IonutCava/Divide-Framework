/*
   Copyright (c) 2026 DIVIDE-Studio
   Copyright (c) 2009-2026 Ionut Cava

   This file is part of DIVIDE Framework.
   SPDX-License-Identifier: MIT
*/

#pragma once
#ifndef DVD_VOLUMETRIC_SCATTER_PRE_RENDER_OPERATOR_H_
#define DVD_VOLUMETRIC_SCATTER_PRE_RENDER_OPERATOR_H_

#include "Rendering/PostFX/Headers/PreRenderOperator.h"
#include "Rendering/Lighting/Headers/VolumetricScattering.h"
#include "Platform/Video/Headers/PushConstants.h"

namespace Divide {

class ShaderProgram;
struct DebugView;

/// Shadowed in-scattering from directional lights and spotlights. Marches the view ray at reduced
/// resolution, optionally accumulates the result over time, then adds it to the HDR target with a depth-aware upsample.
class VolumetricScatterPreRenderOperator final : public PreRenderOperator {
   public:
    VolumetricScatterPreRenderOperator(GFXDevice& context, PreRenderBatch& parent, std::atomic_uint& taskCounter);
    ~VolumetricScatterPreRenderOperator() override;

    [[nodiscard]] bool execute(PlayerIndex idx, const CameraSnapshot& cameraSnapshot, const RenderTargetHandle& input, const RenderTargetHandle& output, GFX::CommandBuffer& bufferInOut) override;
    void reshape(U16 width, U16 height) override;
    void onToggle(bool state) override;

    /// Re-reads rendering.postFX.volumetricScattering from the configuration.
    void parametersChanged();

    [[nodiscard]] bool ready() const noexcept override;

   private:
    void resizeTargets();
    /// Registers (or re-registers after a resize) the raw march target in the GFXDevice debug view grid.
    void refreshDebugView();
    /// The scene fog's density and scatter while it is the medium, else zero. usesSceneFogOut: whether it is the medium,
    /// set by the global setting or by a scene whose fog scatters light.
    [[nodiscard]] float2 sceneFogParameters( bool& usesSceneFogOut ) const;

   private:
    std::array<RenderTargetHandle, 2> _history{};
    std::shared_ptr<DebugView> _marchDebugView;
    RenderTargetHandle _march{};
    SamplerDescriptor _linearSampler{};
    SamplerDescriptor _nearestSampler{};

    UniformData _marchUniforms;
    UniformData _temporalUniforms;
    UniformData _compositeUniforms;

    Handle<ShaderProgram> _marchShader{ INVALID_HANDLE<ShaderProgram> };
    Handle<ShaderProgram> _temporalShader{ INVALID_HANDLE<ShaderProgram> };
    Handle<ShaderProgram> _compositeShader{ INVALID_HANDLE<ShaderProgram> };

    Pipeline* _marchPipeline{ nullptr };
    Pipeline* _temporalPipeline{ nullptr };
    Pipeline* _compositePipeline{ nullptr };
    U64 _lastExecutedFrame{ 0u };

    VolumetricScattering::Settings _settings{};
    vec2<U16> _fullResolution{ 1u, 1u };
    PlayerIndex _historyPlayer{ 0u };
    U8 _historyIndex{ 0u };
    bool _historyValid{ false };
};

}  // namespace Divide

#endif //DVD_VOLUMETRIC_SCATTER_PRE_RENDER_OPERATOR_H_
