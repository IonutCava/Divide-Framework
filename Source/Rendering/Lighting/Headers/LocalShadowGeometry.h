// Copyright (c) 2026 DIVIDE-Studio

#pragma once

#include "Core/Math/Headers/MathVectors.h"

namespace Divide
{
    class Camera;
    void ConfigureSpotShadowCamera(Camera& camera, const float3& position, const quatf& orientation, F32 farPlane);
}
