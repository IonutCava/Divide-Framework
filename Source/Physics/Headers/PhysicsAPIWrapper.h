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
#ifndef DVD_PHYSICS_API_WRAPPER_H_
#define DVD_PHYSICS_API_WRAPPER_H_

#include "Core/Headers/FrameListener.h"
#include "Core/Headers/PlatformContextComponent.h"

namespace Divide
{

struct SGNRayResult;
struct Ray;
struct TransformValues;
class TransformComponent;

enum class RigidBodyShape : U8 {
    SHAPE_SPHERE = 0,
    SHAPE_PLANE,
    SHAPE_CAPSULE,
    SHAPE_BOX,
    SHAPE_CONVEXMESH,
    SHAPE_TRIANGLEMESH,
    SHAPE_HEIGHTFIELD,
    SHAPE_COUNT
};

class Scene;
class PhysicsAsset;

FWD_DECLARE_MANAGED_CLASS(SceneGraphNode);

enum class ErrorCode : I8;
enum class PhysicsGroup : U8;
class RigidBodyComponent;

/// Removes whole fixed steps from the accumulator and returns how many to run, at most maxSteps.
/// When the cap is hit the remaining backlog is dropped (keeping only the sub-step remainder),
/// so a slow frame cannot snowball into ever more steps.
[[nodiscard]] inline U32 ConsumeFixedSteps(F32& accumulatorSec, const F32 stepSec, const U32 maxSteps) noexcept
{
    if (stepSec <= 0.f || maxSteps == 0u)
    {
        return 0u;
    }

    U32 steps = 0u;
    while (accumulatorSec >= stepSec && steps < maxSteps)
    {
        accumulatorSec -= stepSec;
        ++steps;
    }

    if (accumulatorSec >= stepSec)
    {
        accumulatorSec = std::fmod(accumulatorSec, stepSec);
    }

    return steps;
}

/// Sphere collider radius for local bounds scaled by a (possibly mirrored) world scale.
[[nodiscard]] inline F32 ScaledSphereRadius(const float3& localHalfExtent, const float3& worldScale) noexcept
{
    const F32 radius = std::max(localHalfExtent.x, std::max(localHalfExtent.y, localHalfExtent.z));
    const F32 uniformScale = std::max(std::abs(worldScale.x), std::max(std::abs(worldScale.y), std::abs(worldScale.z)));
    return radius * uniformScale;
}

/// Box collider half extents for local bounds scaled by a (possibly mirrored) world scale, clamped so thin boxes stay valid.
[[nodiscard]] inline float3 ScaledBoxHalfExtents(const float3& localHalfExtent, const float3& worldScale, const F32 minHalfExtent) noexcept
{
    return float3
    {
        std::max(std::abs(localHalfExtent.x * worldScale.x), minHalfExtent),
        std::max(std::abs(localHalfExtent.y * worldScale.y), minHalfExtent),
        std::max(std::abs(localHalfExtent.z * worldScale.z), minHalfExtent)
    };
}

/// Pose comparison tolerance at a world position: 1 mm near the origin, growing with distance because a
/// float32 world-to-local-to-world round trip loses about 1e-6 of the coordinate magnitude
[[nodiscard]] inline F32 PositionTolerance(const float3& worldPosition) noexcept
{
    constexpr F32 minTolerance = 1e-3f;
    constexpr F32 relativeTolerance = 2e-6f;
    return std::max(minTolerance, worldPosition.length() * relativeTolerance);
}

/// True when two world poses agree within the given tolerances. q and -q are the same rotation.
[[nodiscard]] inline bool IsSamePose(const float3& positionA, const quatf& orientationA,
                                     const float3& positionB, const quatf& orientationB,
                                     const F32 positionTolerance, const F32 rotationTolerance) noexcept
{
    const float3 delta = positionA - positionB;
    if (delta.x * delta.x + delta.y * delta.y + delta.z * delta.z > positionTolerance * positionTolerance)
    {
        return false;
    }

    const F32 dot = orientationA.X() * orientationB.X() + orientationA.Y() * orientationB.Y() +
                    orientationA.Z() * orientationB.Z() + orientationA.W() * orientationB.W();
    const F32 lengthProduct = std::sqrt(orientationA.magnituteSQ() * orientationB.magnituteSQ());
    return lengthProduct > 0.f && std::abs(dot) / lengthProduct >= 1.f - rotationTolerance;
}

struct PhysicsBodyCounts
{
    U32 _bodies = 0u;
    U32 _activeBodies = 0u;
};

NOINITVTABLE_CLASS(PhysicsAPIWrapper) : public PlatformContextComponent
{
   public:
    explicit PhysicsAPIWrapper( PlatformContext& context );

    [[nodiscard]] virtual PhysicsBodyCounts bodyCounts() const = 0;

    void noteSyncMatched() noexcept { ++_perfSyncMatched; }
    void noteSyncTeleported() noexcept { ++_perfSyncTeleported; }
    void noteSyncRebased() noexcept { ++_perfSyncRebased; }
    void noteWriteBackApplied() noexcept { ++_perfWriteBackApplied; }
    void noteWriteBackSkippedEdit() noexcept { ++_perfWriteBackSkippedEdit; }
    void noteWriteBackSkippedLocal() noexcept { ++_perfWriteBackSkippedLocal; }
    void noteWriteBackSkippedParent() noexcept { ++_perfWriteBackSkippedParent; }
    void noteWriteBackReparentFail() noexcept { ++_perfWriteBackReparentFail; }

   protected:
    friend class PXDevice;
    virtual ErrorCode initPhysicsAPI(U8 targetFrameRate, F32 simSpeed) = 0;
    virtual bool closePhysicsAPI() = 0;
    virtual void idle() = 0;
    virtual bool initPhysicsScene(Scene& scene) = 0;
    virtual bool destroyPhysicsScene(const Scene& scene) = 0;

   
    virtual void frameStartedInternal( const U64 deltaTimeGameUS ) = 0;
    virtual void frameEndedInternal( const U64 deltaTimeGameUS ) = 0;

    virtual PhysicsAsset* createRigidActor(SceneGraphNode* node, RigidBodyComponent& parentComp) = 0;
    [[nodiscard]] virtual bool supportsRigidActor(const SceneGraphNode* node) const = 0;

    virtual bool intersect(const Ray& intersectionRay, float2 range, vector<SGNRayResult>& intersectionsOut) const = 0;

    void frameStarted(const U64 deltaTimeGameUS);
    void frameEnded(const U64 deltaTimeGameUS);

    void updateTimeStep(U8 simulationFrameRate, F32 simSpeed);

    /// World transform composed from pending local values, valid before TransformSystem resolves the frame
    [[nodiscard]] static TransformValues PendingWorldTransform(const TransformComponent& transform);
    /// Local transform including edits not yet picked up by TransformSystem
    [[nodiscard]] static TransformValues PendingLocalTransform(const TransformComponent& transform);

   private:
       void recordPerfMetrics();

   protected:
       /// Smoke perf mode only: step CPU time and counts since the last [PerfMetrics] physics line
       U64 _perfStepUS = 0u;
       U64 _perfMaxFrameStepUS = 0u;
       U32 _perfFrames = 0u;
       U32 _perfSteps = 0u;
       /// Sync / write-back outcomes since the last [PerfMetrics] physics line (perf mode only)
       U32 _perfSyncMatched = 0u;
       U32 _perfSyncTeleported = 0u;
       U32 _perfSyncRebased = 0u;
       U32 _perfWriteBackApplied = 0u;
       U32 _perfWriteBackSkippedEdit = 0u;
       U32 _perfWriteBackSkippedLocal = 0u;
       U32 _perfWriteBackSkippedParent = 0u;
       U32 _perfWriteBackReparentFail = 0u;
       /// Real (game) time between fixed steps
       F32 _timeStepSec = 0.f;
       F32 _accumulatorSec = 0.f;
       /// Simulated time per step is _timeStepSec * _simulationSpeed
       F32 _simulationSpeed = 1.f;
       /// Fixed steps run in the current frame; frame-end write-back is skipped when none ran
       U32 _stepsThisFrame = 0u;
       U8  _simulationFrameRate = 1u;
};

FWD_DECLARE_MANAGED_CLASS(PhysicsAPIWrapper);

};  // namespace Divide

#endif //DVD_PHYSICS_API_WRAPPER_H_
