// Copyright (c) 2026 DIVIDE-Studio
#pragma once

#if defined(ENABLE_UNIT_TESTING)
#include "Physics/Headers/PhysicsRayQueryScratch.h"
#include "Physics/Headers/PhysicsSceneSettings.h"

namespace Divide
{
    class PhysicsJolt;
    struct Ray;
    struct RayResult;
    struct SGNRayResult;

    class PhysicsJoltRayTestAccess
    {
    public:
        struct ScratchStats
        {
            const void* _rayHitData = nullptr;
            size_t _rayHitCount = 0u;
            size_t _rayHitCapacity = 0u;
            const void* _originBodyData = nullptr;
            size_t _originBodyCount = 0u;
            size_t _originBodyCapacity = 0u;
        };

        [[nodiscard]] static bool intersectSphere(PhysicsJolt& backend, const float3& center, F32 radius,
                                                  const Ray& ray, float2 range, PhysicsRayQueryScratch& scratch,
                                                  RayResult& result);

        /// Adds temporary static spheres and casts the ray. hitsOut holds the sphere index in sgnGUID, in Jolt report order.
        [[nodiscard]] static bool intersectSpheres(PhysicsJolt& backend, const vector<float3>& centers, F32 radius,
                                                   const Ray& ray, float2 range, PhysicsRayQueryScratch& scratch,
                                                   vector<SGNRayResult>& hitsOut);

        [[nodiscard]] static bool intersectPartitionedMesh(PhysicsJolt& backend, const Ray& ray, RayResult& result, F32& restingHeight);

        [[nodiscard]] static ScratchStats scratchStats(PhysicsJolt& backend, PhysicsRayQueryScratch& scratch);

        /// Settings as held by the Jolt world itself, not the cached copy
        [[nodiscard]] static PhysicsSceneSettings worldSettings(PhysicsJolt& backend);

        /// Drops a temporary dynamic sphere through one simulated step and returns its vertical velocity
        [[nodiscard]] static F32 stepFallingSphereVelocityY(PhysicsJolt& backend, U64 simulatedStepUS);
    };
}
#endif
