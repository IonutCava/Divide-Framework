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
#include "Platform/Video/Headers/UniformDataSnapshots.h"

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
    void onCameraCut(PlayerIndex idx) override;

    /// Re-reads rendering.postFX.volumetricScattering from the configuration.
    void parametersChanged();

    [[nodiscard]] bool ready() const noexcept override;

   private:
    struct ViewState
    {
        RenderTargetHandle _target{};
        VolumetricScattering::ViewHistory _history{};
    };

    [[nodiscard]] RenderTargetHandle allocateTarget( const char* name );
    void resizeTargets();
    void resetHistory() noexcept;
    /// Registers (or re-registers after a resize) the raw march target in the GFXDevice debug view grid.
    void refreshDebugView();
    /// The medium: the active scene's fog (x = falloff, y = scatter), or zero with fog disabled or no scene.
    [[nodiscard]] float2 sceneFog() const;

   private:
    /// Indexed by view. Views after the first one get their target when they need it.
    std::array<ViewState, Config::MAX_LOCAL_PLAYER_COUNT> _views{};
    std::shared_ptr<DebugView> _marchDebugView;
    RenderTargetHandle _march{};
    /// Shared by the views: each resolves into it and then swaps it with its own target
    RenderTargetHandle _resolve{};
    SamplerDescriptor _linearSampler{};
    SamplerDescriptor _nearestSampler{};

    /// All views are recorded before the first one is submitted, so each view's commands read their own copy
    UniformDataSnapshots _viewUniforms{ 3u * Config::MAX_LOCAL_PLAYER_COUNT };

    Handle<ShaderProgram> _marchShader{ INVALID_HANDLE<ShaderProgram> };
    Handle<ShaderProgram> _temporalShader{ INVALID_HANDLE<ShaderProgram> };
    Handle<ShaderProgram> _compositeShader{ INVALID_HANDLE<ShaderProgram> };

    Pipeline* _marchPipeline{ nullptr };
    Pipeline* _temporalPipeline{ nullptr };
    Pipeline* _compositePipeline{ nullptr };

    VolumetricScattering::Settings _settings{};
    vec2<U16> _fullResolution{ 1u, 1u };
};

}  // namespace Divide

#endif //DVD_VOLUMETRIC_SCATTER_PRE_RENDER_OPERATOR_H_
