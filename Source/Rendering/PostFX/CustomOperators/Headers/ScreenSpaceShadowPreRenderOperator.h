// Copyright (c) 2026 DIVIDE-Studio
#pragma once
#ifndef DVD_SCREEN_SPACE_SHADOW_PRE_RENDER_OPERATOR_H_
#define DVD_SCREEN_SPACE_SHADOW_PRE_RENDER_OPERATOR_H_

#include "Rendering/PostFX/Headers/PreRenderOperator.h"

namespace Divide
{
    /// Short shadow rays towards the sun through the completed depth buffer, for contact shadows finer than a cascade texel.
    /// Writes the sun's visibility to the green channel of the SSAO result. See decision XXXX.
    class ScreenSpaceShadowPreRenderOperator final : public PreRenderOperator
    {
      public:
        ScreenSpaceShadowPreRenderOperator( GFXDevice& context, PreRenderBatch& parent, std::atomic_uint& taskCounter );
        ~ScreenSpaceShadowPreRenderOperator() override;

        [[nodiscard]] bool execute( PlayerIndex idx, const CameraSnapshot& cameraSnapshot, const RenderTargetHandle& input, const RenderTargetHandle& output, GFX::CommandBuffer& bufferInOut ) override;
        [[nodiscard]] bool ready() const noexcept override;
        void reshape( U16 width, U16 height ) override;

      private:
        /// The march's jittered result, before the filter spreads it over neighbouring pixels
        RenderTargetHandle _marchTarget;
        Handle<ShaderProgram> _marchShader = INVALID_HANDLE<ShaderProgram>;
        Handle<ShaderProgram> _filterShader = INVALID_HANDLE<ShaderProgram>;
        Pipeline* _marchPipeline = nullptr;
        Pipeline* _filterPipeline = nullptr;
    };
} // namespace Divide

#endif // DVD_SCREEN_SPACE_SHADOW_PRE_RENDER_OPERATOR_H_
