/*
   Copyright (c) 2018 DIVIDE-Studio
   Copyright (c) 2009 Ionut Cava

   This file is part of DIVIDE Framework.

   Permission is hereby granted, free of charge, to any person obtaining a copy
   of this software
   and associated documentation files (the "Software"), to deal in the Software
   without restriction,
   including without limitation the rights to use, copy, modify, merge, publish,
   distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so,
   subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED,
   INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
   PARTICULAR PURPOSE AND NONINFRINGEMENT.
   IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
   DAMAGES OR OTHER LIABILITY,
   WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
   IN CONNECTION WITH THE SOFTWARE
   OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

 */

#pragma once
#ifndef DVD_DOF_PRE_RENDER_OPERATOR_H_
#define DVD_DOF_PRE_RENDER_OPERATOR_H_

#include "Rendering/Camera/Headers/Camera.h"
#include "Rendering/PostFX/Headers/PreRenderOperator.h"
#include "Platform/Video/Headers/PushConstants.h"

#include <optional>

namespace Divide {

class DoFPreRenderOperator final : public PreRenderOperator {
   public:
    explicit DoFPreRenderOperator(GFXDevice& context, PreRenderBatch& parent, std::atomic_uint& taskCounter);
    ~DoFPreRenderOperator();

    [[nodiscard]] bool execute(PlayerIndex idx, const CameraSnapshot& cameraSnapshot, const RenderTargetHandle& input, const RenderTargetHandle& output, GFX::CommandBuffer& bufferInOut) override;
    void reshape(U16 width, U16 height) override;

    void parametersChanged() noexcept;
    /// Focal depth (x, metres) and aperture (y, f-number) from a camera track. Forces the physical model and turns autofocus off.
    void cameraOverride( float2 focalDepthAndAperture ) noexcept;
    void clearCameraOverride() noexcept;

    [[nodiscard]] bool ready() const noexcept override;

   private:
     Handle<ShaderProgram> _dofShader = INVALID_HANDLE<ShaderProgram>;
     Pipeline* _pipeline = nullptr;
     PushConstantsStruct _constants{};
     std::optional<float2> _cameraOverride;
};

}  // namespace Divide

#endif //DVD_DOF_PRE_RENDER_OPERATOR_H_

