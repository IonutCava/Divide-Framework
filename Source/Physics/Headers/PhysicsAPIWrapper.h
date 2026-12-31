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

#include "PhysicsRagdoll.h"
#include "PhysicsRayQueryScratch.h"
#include "PhysicsSceneSettings.h"
#include "Core/Headers/PlatformContextComponent.h"
#include "Core/Math/BoundingVolumes/Headers/BoundingBox.h"
#include "Core/Math/Headers/Ray.h"

#include <concepts>

namespace Divide
{

struct SGNRayResult;
struct TransformValues;
class TransformComponent;

enum class PhysicsQueryStatus : U8
{
    UNAVAILABLE,
    EXECUTED
};

class Scene;
class PhysicsAsset;
class PhysicsCharacter;
class CharacterControllerComponent;
namespace GFX
{
    class CommandBuffer;
    struct MemoryBarrierCommand;
}

FWD_DECLARE_MANAGED_CLASS(SceneGraphNode);

enum class ErrorCode : I8;
enum class PhysicsGroup : U8;
class RigidBodyComponent;

/// Which bodies a query can hit
enum class PhysicsQueryScope : U8
{
    /// Everything except non-blocking bodies
    DEFAULT = 0,
    WITH_NON_BLOCKING
};

/// Distances are in lengths of the ray's direction, which are metres when it is a unit vector
struct PhysicsCast
{
    Ray                  _ray{};
    std::span<const I64> _ignoredNodes{}; ///< Scene node GUIDs, borrowed for the call
    float2               _range{ 0.f, 0.f };
    F32                  _radius            = 0.f; ///< 0 casts a ray, more sweeps a sphere
    PhysicsQueryScope    _scope             = PhysicsQueryScope::DEFAULT;
    bool                 _includeStatic     = true;
    bool                 _includeKinematic  = true;
    bool                 _includeDynamic    = true;
    bool                 _includeCharacters = true;  ///< Characters count as no other type
    bool                 _skipAroundOrigin  = false; ///< Skip hits at the start of the range on a body around the ray's origin
};

struct PhysicsCastHit
{
    I64    _nodeGUID = -1;
    float3 _position{};     ///< World-space contact point; the start of the range for a ray that starts in the body
    float3 _normal{};       ///< Outward surface normal; zero for a ray, approximate for a sphere, when the range starts in the body
    F32    _distance = 0.f; ///< Travel of the ray or the sphere's centre from the ray's origin
};

struct PhysicsCastResult
{
    std::optional<PhysicsCastHit> _hit{};
    PhysicsQueryStatus            _status = PhysicsQueryStatus::UNAVAILABLE;
};

/// How a play-mode drag moves its body toward the target
enum class PhysicsDragMode : U8
{
    SPRING = 0,
    CARRY,
    COUNT
};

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

/// Collider shape offset from the body origin: the local bounds centre scaled by the (possibly mirrored) world scale,
/// so mirrored offsets stay mirrored. Returns false when the scaled offset is within minOffset on every axis. The test
/// runs after scaling because a large scale turns a negligible local offset into a visible one.
[[nodiscard]] inline bool ScaledShapeOffset(const float3& localCenter, const float3& worldScale, const F32 minOffset, float3& offsetOut) noexcept
{
    offsetOut = float3{ localCenter.x * worldScale.x, localCenter.y * worldScale.y, localCenter.z * worldScale.z };
    return std::abs(offsetOut.x) > minOffset || std::abs(offsetOut.y) > minOffset || std::abs(offsetOut.z) > minOffset;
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

/// Simulated seconds for one game tick at the given speed. Zero (no step) when the tick or speed is zero.
[[nodiscard]] inline F32 SimulatedTickSeconds(const U64 gameTickUS, const F32 simSpeed) noexcept
{
    if (gameTickUS == 0u || simSpeed <= 0.f)
    {
        return 0.f;
    }
    return Time::MicrosecondsToSeconds<F32>(gameTickUS) * simSpeed;
}

[[nodiscard]] inline U64 SimulatedTickMicroseconds(const U64 gameTickUS, const F32 simSpeed) noexcept
{
    return Time::SecondsToMicroseconds<U64>(SimulatedTickSeconds(gameTickUS, simSpeed));
}

/// Collision sub-steps for a simulated step: enough that none is longer than 1 / collisionStepsPerSecond
[[nodiscard]] inline I32 CollisionStepsFor(const F32 simulatedStepSec, const U32 collisionStepsPerSecond = Config::Physics::DEFAULT_COLLISION_STEPS_PER_SECOND) noexcept
{
    return std::max(to_I32(std::ceil(simulatedStepSec * to_F32(collisionStepsPerSecond))), 1);
}

/// Per-present CPU time of one physics phase. Ticks inside a present are summed; the max is over whole presents.
struct PhysicsPhaseTimer
{
    U64 _totalUS = 0u;
    U64 _maxPresentUS = 0u;
    U64 _currentPresentUS = 0u;

    void addTick(const U64 tickUS) noexcept
    {
        _currentPresentUS += tickUS;
    }

    void endPresent() noexcept
    {
        _totalUS += _currentPresentUS;
        _maxPresentUS = std::max(_maxPresentUS, _currentPresentUS);
        _currentPresentUS = 0u;
    }

    void resetWindow() noexcept
    {
        _totalUS = 0u;
        _maxPresentUS = 0u;
    }
};

struct PhysicsBodyCounts
{
    U32 _bodies = 0u;
    U32 _activeBodies = 0u;
    U32 _bodyCap = 0u;
    U32 _pairCap = 0u;
    U32 _contactCap = 0u;
    U32 _tempAllocatorMiB = 0u;
    /// Buoyancy volumes that are active and have a valid box
    U32 _fluidVolumes = 0u;
    /// Character controllers in the world, and how many of them stand on ground or steep ground
    U32 _characters = 0u;
    U32 _groundedCharacters = 0u;
};

NOINITVTABLE_CLASS(PhysicsAPIWrapper) : public PlatformContextComponent
{
   public:
    explicit PhysicsAPIWrapper( PlatformContext& context );

    [[nodiscard]] virtual PhysicsBodyCounts bodyCounts() const = 0;
    /// Draws every collider, or only those of the components that ask for it
    virtual void debugDraw( const float3&, [[maybe_unused]] bool allColliders, GFX::CommandBuffer&, GFX::MemoryBarrierCommand& ) {}

    /// Impulse (N*s) at a world point on the node's dynamic body. False when the node has no dynamic body in the world.
    [[nodiscard]] virtual bool applyImpulse(const SceneGraphNode& node, const float3& impulse, const float3& worldPoint);
    /// Pushes every dynamic body and character within radius of centre away from it, with peakImpulse (N*s) at the
    /// centre falling off linearly to 0 at the radius, and at most maxSpeedChange (m/s) per body. Leaves non-blocking bodies alone.
    /// Returns how many it pushed.
    virtual U32 applyRadialImpulse(const float3& centre, F32 radius, F32 peakImpulse, F32 maxSpeedChange);
    /// False when the node has no dynamic body in the world
    [[nodiscard]] virtual bool setLinearVelocity(const SceneGraphNode& node, const float3& velocity);
    /// Starts dragging the node's dynamic body by worldPoint in a slot below Config::Physics::PLAY_TOOL_MAX_DRAGS,
    /// replacing that slot's drag. False, with the slot empty, when the node has no dynamic body in the world.
    [[nodiscard]] virtual bool beginDrag(U8 slot, const SceneGraphNode& node, const float3& worldPoint);
    /// The target the grab point is pulled toward from the next tick on
    virtual void dragTarget(U8 slot, const float3& target, PhysicsDragMode mode);
    virtual void endDrag(U8 slot);
    /// Null when the backend has no ragdolls, the description has an error or the world has no room for its parts.
    /// A parked ragdoll still holds one body per part. One that outlives the physics world does nothing any more.
    [[nodiscard]] virtual PhysicsRagdoll_uptr createRagdoll( const PhysicsRagdollDescription& description );
    /// World position of the slot's grab point. False when the slot has no drag, including after its body left the world.
    [[nodiscard]] virtual bool dragGrabPoint(U8 slot, float3& pointOut) const;
    /// Nearest body with a scene node. An empty range, a zero direction or a negative radius hits nothing.
    /// Triangle meshes and terrain are hollow: a sphere hits back faces only at the start of the range, a ray never.
    [[nodiscard]] virtual PhysicsCastResult castClosest( const PhysicsCast& query ) const;

    void noteSyncMatched() noexcept { ++_perfSyncMatched; }
    void noteSyncTeleported() noexcept { ++_perfSyncTeleported; }
    void noteSyncRebased() noexcept { ++_perfSyncRebased; }
    void noteWriteBackApplied() noexcept { ++_perfWriteBackApplied; }
    void noteWriteBackSkippedEdit() noexcept { ++_perfWriteBackSkippedEdit; }
    void noteWriteBackSkippedLocal() noexcept { ++_perfWriteBackSkippedLocal; }
    void noteWriteBackSkippedParent() noexcept { ++_perfWriteBackSkippedParent; }
    void noteWriteBackReparentFail() noexcept { ++_perfWriteBackReparentFail; }
    void noteBuoyantBodies(const U32 count) noexcept { _perfBuoyantBodies += count; }
    void noteSyncUS(const U64 syncUS) noexcept;
    /// Simulation work done outside fixedUpdate, counted into the same step time
    void noteStepUS(U64 stepUS) noexcept;
    void noteCharacterContactOverflow() noexcept { ++_perfCharacterContactOverflow; }
    void noteCharacterContactReject() noexcept { ++_perfCharacterContactReject; }
    /// True from the start of a physics step until its results are written back. Read it on the game thread.
    [[nodiscard]] bool isStepping() const noexcept { return _isStepping; }

   protected:
    friend class PXDevice;
    virtual ErrorCode initPhysicsAPI(F32 simSpeed) = 0;
    virtual bool closePhysicsAPI() = 0;
    virtual void idle() = 0;
    virtual bool initPhysicsScene(Scene& scene) = 0;
    virtual bool destroyPhysicsScene(const Scene& scene) = 0;
    /// Applies the active scene's settings to the shared world. Backends sanitize before use.
    virtual void applySceneSettings(const PhysicsSceneSettings& settings) = 0;
    virtual void resetSimulationState()
    {
    }

    virtual void frameStartedInternal( const U64 deltaTimeGameUS ) = 0;
    virtual void frameEndedInternal( const U64 deltaTimeGameUS ) = 0;

    virtual PhysicsAsset* createRigidActor(SceneGraphNode* node, RigidBodyComponent& parentComp) = 0;
    [[nodiscard]] virtual bool supportsRigidActor(const SceneGraphNode* node) const = 0;
    /// Null when the backend has no character support or no room for one; the caller retries at a later frame start
    [[nodiscard]] virtual PhysicsCharacter* createCharacter(SceneGraphNode* node, CharacterControllerComponent& parentComp);

    /// Replaces intersectionsOut, including when the query is unavailable or has no hits.
    /// scratch is caller-owned temporary storage: cleared by every query, capacity retained, one per concurrent query.
    virtual PhysicsQueryStatus intersect( const Ray& intersectionRay,
                                          float2 range,
                                          vector<SGNRayResult>& intersectionsOut,
                                          PhysicsRayQueryScratch& scratch,
                                          PhysicsQueryScope scope = PhysicsQueryScope::DEFAULT ) const = 0;

    /// Returns the scratch's storage as StorageType, creating it when empty or created by another storage type.
    template<typename StorageType>
    requires std::derived_from<StorageType, PhysicsRayQueryStorage>
    [[nodiscard]] static StorageType& RayQueryStorage(PhysicsRayQueryScratch& scratch)
    {
        // Address-only identity token for this StorageType; never written
        static char s_typeToken;
        if (scratch._storage == nullptr || scratch._storageType != &s_typeToken)
        {
            scratch._storage = std::make_unique<StorageType>();
            scratch._storageType = &s_typeToken;
        }
        return static_cast<StorageType&>(*scratch._storage);
    }

    /// Step and write back using already-scaled simulated time.
    void fixedUpdate(U64 simulatedStepUS);
    /// Present end: emit [PerfMetrics] physics when smoke perf mode is on
    void presentEnded();

    /// World transform composed from pending local values, valid before TransformSystem resolves the frame
    [[nodiscard]] static TransformValues PendingWorldTransform(const TransformComponent& transform);
    /// Local transform including edits not yet picked up by TransformSystem
    [[nodiscard]] static TransformValues PendingLocalTransform(const TransformComponent& transform);

   private:
       void recordPerfMetrics();

   protected:
       /// Smoke perf mode only: timings and counts since the last [PerfMetrics] physics line
       PhysicsPhaseTimer _perfStep;
       PhysicsPhaseTimer _perfSync;
       PhysicsPhaseTimer _perfWriteBack;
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
       /// Bodies that received a buoyancy impulse, summed over ticks
       U32 _perfBuoyantBodies = 0u;
       /// Character states saved without contacts because they did not fit
       U32 _perfCharacterContactOverflow = 0u;
       /// Character states restored without their contacts because those were damaged or from another physics world
       U32 _perfCharacterContactReject = 0u;
       bool _isStepping = false;
};

FWD_DECLARE_MANAGED_CLASS(PhysicsAPIWrapper);

};  // namespace Divide

#endif //DVD_PHYSICS_API_WRAPPER_H_
