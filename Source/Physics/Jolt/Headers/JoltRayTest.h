// Copyright (c) 2026 DIVIDE-Studio
#pragma once

#if defined(ENABLE_UNIT_TESTING)
namespace Divide
{
    class PhysicsJolt;
    struct Ray;
    struct RayResult;

    class PhysicsJoltRayTestAccess
    {
    public:
        [[nodiscard]] static bool intersectSphere(PhysicsJolt& backend, const float3& center, F32 radius,
                                                  const Ray& ray, float2 range, RayResult& result);
    };
}
#endif
