// Copyright (c) 2026 DIVIDE-Studio

#pragma once

#include "Core/Math/Headers/MathVectors.h"

namespace Divide
{
    // A cube sampler's T axis points down on all four side faces. The polar faces
    // point along +/-Z so their edge texels meet the corresponding side faces.
    [[nodiscard]] inline float3 ShadowCubeUp(const float3& faceDirection) noexcept
    {
        if (faceDirection.y != 0.f)
        {
            return faceDirection.y > 0.f ? WORLD_Z_AXIS : WORLD_Z_NEG_AXIS;
        }
        return WORLD_Y_NEG_AXIS;
    }

    class Camera;
    void ConfigureSpotShadowCamera(Camera& camera, const float3& position, const quatf& orientation, F32 farPlane);
}
