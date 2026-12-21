/*
   Copyright (c) 2018-2026 DIVIDE-Studio
   Copyright (c) 2009-2026 Ionut Cava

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
#ifndef DVD_CUBE_SHADOW_MAP_GENERATOR_H_
#define DVD_CUBE_SHADOW_MAP_GENERATOR_H_

#include "ShadowMap.h"

namespace Divide {

class CubeShadowMapGenerator final : public ShadowMapGenerator {
   public:
    explicit CubeShadowMapGenerator(GFXDevice& context);

    [[nodiscard]] U32 render( const Camera& playerCamera,
                              Light& light,
                              U16 lightIndex,
                              PendingShadowCasters& pendingCastersOut,
                              GFX::CommandBuffer& bufferInOut,
                              GFX::MemoryBarrierCommand& memCmdInOut,
                              const ShadowRefreshPlan& refreshPlan ) override;

    void updateMSAASampleCount(U8 sampleCount) noexcept override;
};

}  // namespace Divide

#endif //DVD_CUBE_SHADOW_MAP_GENERATOR_H_
