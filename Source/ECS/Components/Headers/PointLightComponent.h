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
#ifndef DVD_POINT_LIGHT_COMPONENT_H_
#define DVD_POINT_LIGHT_COMPONENT_H_

#include "Rendering/Lighting/Headers/Light.h"

namespace Divide {

class TransformComponent;

struct RectangleEmitter
{
    float2 _size{ 1.f };
    F32 _radiance = 1.f;
    bool _enabled = false;

    void registerFields(EditorComponent& component);

    [[nodiscard]] bool active() const noexcept
    {
        return _enabled && _size.x > 0.f && _size.y > 0.f;
    }

    [[nodiscard]] F32 shadowRadius() const noexcept
    {
        return 0.5f * std::max(_size.x, _size.y);
    }
};

BEGIN_COMPONENT_EXT1(PointLight, ComponentType::POINT_LIGHT, Light)
   public:
    explicit PointLightComponent(SceneGraphNode* sgn, PlatformContext& context);

    PROPERTY_RW(RectangleEmitter, rectangle);
    PROPERTY_R(float3, emitterRight);
    PROPERTY_R(float3, emitterNormal);

   protected:
    void updateEmitterAxes(const TransformComponent& transform);
    void OnData(const ECS::CustomEvent& data) override;

END_COMPONENT(PointLight);

}  // namespace Divide

#endif //DVD_POINT_LIGHT_COMPONENT_H_
