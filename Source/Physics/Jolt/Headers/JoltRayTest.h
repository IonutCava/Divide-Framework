// Copyright (c) 2026 DIVIDE-Studio
#pragma once
#ifndef DIVIDE_PHYSICS_JOLT_RAY_TEST_H_
#define DIVIDE_PHYSICS_JOLT_RAY_TEST_H_

#if defined(ENABLE_UNIT_TESTING)
#include "Physics/Headers/PhysicsRayQueryScratch.h"
#include "Physics/Headers/PhysicsSceneSettings.h"
#include "Physics/Headers/PhysicsFluidSettings.h"
#include "Physics/Headers/PhysicsCharacterState.h"

namespace Divide
{
    class PhysicsJolt;
    class BoundingBox;
    class CharacterControllerComponent;
    struct Ray;
    struct RayResult;
    struct SGNRayResult;
    struct TrunkCollider;

    class PhysicsJoltRayTestAccess
    {
    public:
        [[nodiscard]] static bool intersectTrunks( PhysicsJolt& backend,
                                                   std::span<const TrunkCollider> trunks,
                                                   const Ray& ray,
                                                   RayResult& resultOut );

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

        [[nodiscard]] static bool queryPartitionedConvexHull(PhysicsJolt& backend, const Ray& gapRay, const Ray& otherPartitionRay,
                                                             RayResult& hullGap, RayResult& hullOtherPartition, RayResult& meshGap);

        struct TerrainProbe
        {
            bool _valid = false;
            bool _outsideHit = false;
            float2 _hitHeights{};
            size_t _cookedBytes = 0u;
        };

        struct RampProbe
        {
            U32 _rampContactTick = 0u;
            U32 _rampExitTick = 0u;
            U32 _terrainContactTick = 0u;
            F32 _restingHeight = 0.f;
            F32 _restingSpeed = 0.f;
        };

        [[nodiscard]] static TerrainProbe probeTerrain(PhysicsJolt& backend, vec2<U16> dimensions, F32 heightOffset,
                                                       bool invalidGrid = false);
        /// Cooks a heightfield and wraps it at the given scale. False when ScaleStaticShape rejects the scale.
        [[nodiscard]] static bool scalesTerrainHeightfield(PhysicsJolt& backend, vec2<U16> dimensions, const float3& scale);
        /// True when the pose keeps every local-bounds corner finite in world space for a terrain collider.
        [[nodiscard]] static bool acceptsTerrainPose(const float3& translation, const float3& scale, const BoundingBox& localBounds);
        /// True when the pose keeps the cooked heightfield's padded world bounds finite.
        [[nodiscard]] static bool acceptsCookedTerrainPose(PhysicsJolt& backend, vec2<U16> dimensions,
                                                           const float3& translation, const float3& scale);
        /// 0 = shape then pose, 1 = pose then shape, 2 = detach then update. Mirrors ChooseTerrainSyncOrder.
        [[nodiscard]] static U8 terrainSyncOrder(const float3& currentTranslation, const float3& currentScale,
                                                 const float3& targetTranslation, const float3& targetScale,
                                                 const BoundingBox& localBounds);
        /// Builds a terrain PhysicsAssetJolt at appliedScale, moves the node toward pendingTranslation with pendingScale,
        /// then runs syncPoseFromSceneNode. True when the tick suspends the collider.
        [[nodiscard]] static bool tickPoseSuspendsTerrainOverflow(PhysicsJolt& backend,
                                                                  const float3& appliedScale,
                                                                  const float3& pendingTranslation,
                                                                  const float3& pendingScale,
                                                                  const BoundingBox& localBounds);
        /// Same harness with a nearby valid pending pose; true when the collider stays in the world.
        [[nodiscard]] static bool tickPoseKeepsTerrainInWorld(PhysicsJolt& backend,
                                                              const float3& appliedScale,
                                                              const float3& pendingTranslation,
                                                              const float3& pendingScale,
                                                              const BoundingBox& localBounds);
        /// Clears cooked height data on a live terrain asset and runs frame-start sync; true when the body suspends.
        [[nodiscard]] static bool suspendsTerrainWhenHeightDataCleared(PhysicsJolt& backend);
        /// Reloads height data at a new revision on a live terrain asset; true when the cooked shape is replaced and the body stays in the world.
        [[nodiscard]] static bool rebuildsTerrainShapeWhenHeightDataReloaded(PhysicsJolt& backend);
        /// Reloads 32x32 to 32x64 while translating to a pose that only the smaller field accepts; true when frame-start sync suspends.
        [[nodiscard]] static bool suspendsTerrainWhenReloadExpandsBoundsDuringPoseChange(PhysicsJolt& backend);
        /// Reloads 32x64 to 32x32 at that same pose; true when the smaller replacement keeps the collider in the world.
        [[nodiscard]] static bool keepsTerrainWhenReloadShrinksBoundsDuringPoseChange(PhysicsJolt& backend);
        /// One terrain-creation gate attempt: the result (0 ready, 1 skipped, 2 pose rejected, 3 pose still rejected,
        /// 4 geometry rejected) and how many heightfield acquisitions had run after it.
        struct TerrainCreateGateStep
        {
            U32 _acquireCount = 0u;
            U8 _result = U8_MAX;
        };
        /// Runs the creation gate through zero scale, a repeat, a valid pose, an overflowing pose, a repeat, and a new height revision.
        [[nodiscard]] static std::array<TerrainCreateGateStep, 6> probeTerrainCreateGate(PhysicsJolt& backend);
        /// Mirrors the scene-reactivation rejoin guard for suspended terrain colliders.
        [[nodiscard]] static bool terrainMayRejoinBeforeFrameStart(bool terrainPoseSuspended, bool poseValid) noexcept;
        [[nodiscard]] static RampProbe dropSphereFromRamp(PhysicsJolt& backend);

        /// Play-mode tool drags and impulses on a free-floating 1 m box (1000 kg), stepped at 60 Hz
        struct DragProbe
        {
            float3 _impulseVelocity{ 0.f, 0.f, 0.f };
            /// Distance from the grab point to the target after 3 s of spring drag
            F32 _springError = F32_MAX;
            /// Furthest the grab point went past the target along the pull
            F32 _springOvershoot = F32_MAX;
            /// Distance from the grab point to the target after one carry tick
            F32 _carryError = F32_MAX;
            /// Speed one tick after a carry drag ended
            F32 _carryReleaseSpeed = 0.f;
            bool _refusesStatic = false;
            bool _refusesKinematic = false;
            bool _endsWhenRemoved = false;
            bool _valid = false;
        };
        [[nodiscard]] static DragProbe probePlayToolDrags(PhysicsJolt& backend);

        struct RadialImpulseProbe
        {
            /// Speeds after one 8 m blast of 20000 N*s at 2 m, 6 m and 12 m from 1000 kg boxes
            F32 _nearSpeed = 0.f;
            F32 _farSpeed = 0.f;
            F32 _outsideSpeed = F32_MAX;
            /// Speed of the near box after a second blast capped at 1 m/s
            F32 _cappedSpeed = F32_MAX;
            /// Bodies the first blast pushed; the static box in range is not one
            U32 _bodiesPushed = 0u;
            bool _pushesOutward = false;
            bool _valid = false;
        };
        [[nodiscard]] static RadialImpulseProbe probeRadialImpulse(PhysicsJolt& backend);

        static constexpr size_t SHAPE_CACHE_HEADER_SIZE = 48u;
        static constexpr size_t SHAPE_CACHE_VERSION_OFFSET = 4u;
        static constexpr size_t SHAPE_CACHE_CHECKSUM_OFFSET = 40u;

        struct ShapeCacheCounters
        {
            U32 _cooks = 0u;
            U32 _memoryHits = 0u;
            U32 _diskHits = 0u;
            U32 _diskWrites = 0u;
            U32 _diskRejects = 0u;
            size_t _memoryEntries = 0u;
        };

        struct ShapeCacheProbe
        {
            bool _valid = false;
            const void* _shape = nullptr;
            /// Local bounds extents of the cached shape wrapped in a scaled shape
            float3 _scaledExtents{};
        };

        /// Points the cache at a directory and enables or disables it, as createRigidActor does from the configuration
        static void configureShapeCache(PhysicsJolt& backend, const ResourcePath& directory, bool enabled);
        [[nodiscard]] static ShapeCacheCounters shapeCacheCounters(PhysicsJolt& backend);
        /// Acquires a unit cube (half extent halfSize) cooked as a triangle mesh or convex hull through the cache
        [[nodiscard]] static ShapeCacheProbe acquireCachedCube(PhysicsJolt& backend, bool convexHull, F32 halfSize, const float3& scale);
        /// Drops cache entries that no body references
        static void releaseUnusedCachedShapes(PhysicsJolt& backend);

        [[nodiscard]] static bool rejectsDegenerateConvexHull(PhysicsJolt& backend);
        [[nodiscard]] static bool rejectsMalformedConvexHullIndices(PhysicsJolt& backend);

        [[nodiscard]] static ScratchStats scratchStats(PhysicsJolt& backend, PhysicsRayQueryScratch& scratch);

        /// Settings as held by the Jolt world itself, not the cached copy
        [[nodiscard]] static PhysicsSceneSettings worldSettings(PhysicsJolt& backend);

        /// Drops a temporary dynamic sphere through one simulated step and returns its vertical velocity
        [[nodiscard]] static F32 stepFallingSphereVelocityY(PhysicsJolt& backend, U64 simulatedStepUS);

        struct WaterProbeSetup
        {
            PhysicsFluidSettings _fluid{};
            float3 _volumeMin{ -5.f, -10.f, -5.f };
            float3 _volumeMax{ 5.f, 0.f, 5.f };
            float3 _bodyStart{ 0.f, -2.f, 0.f };
            float3 _bodyVelocity{};
            U64 _tickUS = 16'666u;
            /// After _ticks, the surface rises by this much and _ticksAfterRaise more ticks run; 0 skips the phase
            F32 _raiseSurfaceBy = 0.f;
            U32 _ticks = 600u;
            U32 _ticksAfterRaise = 0u;
            bool _kinematic = false;
            bool _volumeActive = true;
        };

        struct WaterProbe
        {
            float3 _finalPosition{};
            float3 _finalVelocity{};
            /// Sum of the per-tick buoyant body counts the backend reported to the perf counters
            U32 _buoyantImpulses = 0u;
            U32 _activeVolumes = 0u;
            /// Whether the body slept at the end of _ticks, before any surface raise
            bool _asleepBeforeRaise = false;
            bool _asleep = false;
            bool _valid = false;
        };

        /// Adds one water volume and one 1 m dynamic (or kinematic) box at _bodyStart, runs _ticks backend steps (and the optional
        /// surface-raise phase), then removes both
        [[nodiscard]] static WaterProbe probeWaterVolume(PhysicsJolt& backend, const WaterProbeSetup& setup);

        struct CharacterProbeBox
        {
            float3 _center{};
            float3 _halfExtents{ 0.5f, 0.5f, 0.5f };
            /// A non-dynamic box with a velocity is kinematic and moved by it every tick
            float3 _velocity{};
            /// Slope rising towards +Z, in degrees (a rotation about the world X axis)
            F32 _pitchDegrees = 0.f;
            bool _dynamic = false;
            bool _debris = false; ///< Puts a dynamic box on the debris layer
        };

        struct CharacterProbeSetup
        {
            vector<CharacterProbeBox> _boxes;
            PhysicsCharacterSettings _settings{};
            /// Applied through the frame-start settings sync after _ticks when _changeSettings is set
            PhysicsCharacterSettings _changedSettings{};
            PhysicsFluidSettings _fluid{};
            float3 _start{};
            /// Horizontal velocity set every tick, as game code would; the vertical part is left to the controller
            float3 _walkVelocity{};
            float3 _waterMin{};
            float3 _waterMax{};
            /// Given to the pose sync after _ticks when _teleport is set
            float3 _teleportTo{};
            U64 _tickUS = 33'333u;
            /// Vertical velocity set before the first tick when above zero
            F32 _jumpSpeed = 0.f;
            U32 _ticks = 60u;
            /// Ticks run after a teleport or settings change
            U32 _ticksAfterChange = 0u;
            bool _changeSettings = false;
            bool _teleport = false;
            bool _water = false;
            bool _nodeBackedQuery = false;
            /// The character gets a stand-in scene node: pose sync before and write-back after every tick
            bool _sceneNode = false;
            /// With _sceneNode, the node is a child of the first kinematic box and moves with it
            bool _parentedToKinematicBox = false;
            /// Yaw of the character's node, given to the character when it is created and to the stand-in scene node
            F32 _nodeYawDegrees = 0.f;
            /// Kinematic boxes move only from this tick up to (excluding) _platformMoveUntilTick and are held still otherwise
            U32 _platformMoveFromTick = 0u;
            U32 _platformMoveUntilTick = U32_MAX;
            /// After the settings change, destroys and recreates the character as a deactivated and reactivated scene would
            bool _recreateAfterChange = false;
            /// With _recreateAfterChange, removes the last box first
            bool _removeLastBoxBeforeRecreate = false;
            /// After the settings change, removes the last box and syncs the unchanged settings before every later tick
            bool _removeLastBoxAfterChange = false;
            /// With _sceneNode, the parent is shifted by this between a step's start and its write-back on tick _parentShiftTick
            float3 _parentShift{};
            U32 _parentShiftTick = U32_MAX;
            bool _resetToStart = false; ///< Needs _sceneNode; runs after _ticks
        };

        struct CharacterProbe
        {
            /// The controller component's editor fields, in registration order
            vector<string> _editorFieldNames;
            float3 _finalPosition{};
            float3 _finalVelocity{};
            /// World position of the stand-in scene node at the end
            float3 _nodeWorldPosition{};
            /// Highest vertical velocity the controller published on any tick
            F32 _maxPublishedVerticalVelocity = 0.f;
            /// The first dynamic box
            float3 _dynamicBoxStart{};
            float3 _dynamicBoxEnd{};
            /// The first kinematic box
            float3 _kinematicBoxEnd{};
            F32 _maxHeight = 0.f;
            F32 _submergedFraction = 0.f;
            /// Height of the first hit of a ray cast straight down onto the character from 20 m above it
            F32 _rayHitHeight = 0.f;
            /// Ticks after which the character stood on nothing
            U32 _ticksUnsupported = 0u;
            /// Bodies added by the character, and bodies left after it was destroyed relative to before it existed
            I32 _bodiesAdded = 0;
            I32 _bodiesLeftBehind = 0;
            U32 _charactersCounted = 0u;
            /// Teleports caused by the stand-in scene node's pose
            U32 _nodeTeleports = 0u;
            I64 _queryNodeGUID = -1;
            I64 _queryHitGUID = -1;
            float3               _positionBeforeReset{};
            float3               _velocityBeforeReset{};
            float3               _positionAfterReset{};
            float3               _velocityAfterReset{};
            float3               _groundNormalAfterReset{};
            float3               _groundVelocityAfterReset{};
            float3               _nodeAfterReset{};
            F32                  _submergedFractionAfterReset = 0.f;
            CharacterGroundState _groundStateBeforeReset      = CharacterGroundState::COUNT;
            CharacterGroundState _groundStateAfterReset       = CharacterGroundState::COUNT;
            U32 _teleportsAfterReset = 0u;
            bool                 _writeBackMovedNodeAfterReset = false;
            CharacterGroundState _groundState = CharacterGroundState::COUNT;
            /// The downward ray's first hit resolved to the character
            bool _rayHitsCharacter = false;
            bool _publicRayQueryExecuted = false;
            bool _teleported = false;
            bool _shapeChangeRejected = false;
            bool _valid = false;
        };

        /// Adds static (or dynamic) boxes and an optional water volume, creates a character at _start through the backend's
        /// character path without a scene node, runs _ticks backend steps with the walk velocity, then removes everything
        [[nodiscard]] static CharacterProbe probeCharacter(PhysicsJolt& backend, const CharacterProbeSetup& setup);

        struct CharacterHierarchyProbe
        {
            float3 _childFeet{};
            float3 _childNodeWorld{};
            float3 _parentFeet{};
            U32 _childNodeTeleports = 0u;
            bool _valid = false;
        };

        /// Two characters on flat ground whose stand-in nodes form a parent and child; the child is created first, so it is
        /// updated first. The parent walks along +X and the child stands still under it.
        [[nodiscard]] static CharacterHierarchyProbe probeCharacterHierarchy(PhysicsJolt& backend, U32 ticks);

        struct CharacterRigSetup
        {
            PhysicsCharacterSettings _settings{};
            float3 _start{};
            CharacterStepMode _stepMode = CharacterStepMode::ON_DEMAND;
            bool _innerBody = true;
        };

        /// Live characters among boxes, for tests that drive the components themselves. Each has a scene node for its GUID and
        /// a stand-in pose. Kinematic boxes are not supported.
        class CharacterRig
        {
        public:
            CharacterRig(PhysicsJolt& backend, const vector<CharacterProbeBox>& boxes, const vector<CharacterRigSetup>& characters);
            ~CharacterRig();
            CharacterRig(const CharacterRig&) = delete;
            CharacterRig& operator=(const CharacterRig&) = delete;

            [[nodiscard]] CharacterControllerComponent& controller(size_t index = 0u);
            [[nodiscard]] I64 nodeGUID(size_t index = 0u) const;
            [[nodiscard]] float3 nodePosition(size_t index = 0u) const;
            void nodePosition(size_t index, const float3& position);
            void removeBox(size_t index);
            [[nodiscard]] U32 bodyCount() const;
            /// Saved contacts the backend refused to restore, and states whose contacts did not fit, since it started
            [[nodiscard]] U32 contactRejects() const;
            [[nodiscard]] U32 contactOverflows() const;
            /// What CharacterControllerSystem does with existing characters at a frame start
            void frameStart();
            /// What the scene graph does for one physics tick
            void physicsTick(U64 simulatedStepUS);

        private:
            struct Impl;
            std::unique_ptr<Impl> _impl;
        };

        /// Counts Jolt's own allocations on every thread while alive. One at a time, with no physics step running elsewhere.
        class JoltAllocationCounter
        {
        public:
            JoltAllocationCounter();
            ~JoltAllocationCounter();
            JoltAllocationCounter(const JoltAllocationCounter&) = delete;
            JoltAllocationCounter& operator=(const JoltAllocationCounter&) = delete;

            [[nodiscard]] U64 count() const noexcept;
        };

        struct SimulationResetSetup
        {
            float3 _start{ 0.f, 10.f, 0.f };
            float3 _childOffset{ 0.f, 3.f, 0.f }; ///< Relative to the first body
            float3 _angularVelocity{};
            U64    _tickUS = 16'666u;
            U32 _ticksBeforeReset = 30u;
            U32  _ticksAfterReset = 10u; ///< At most _ticksBeforeReset
            bool _withChild       = false;
            bool _worldSpaceCollider = false;
        };

        struct SimulationResetBody
        {
            float3 _nodeWorld{};
            float3 _positionAfterFall{};
            float3 _positionAfterReset{};
            float3 _linearVelocityAfterFall{};
            float3 _angularVelocityAfterFall{};
            float3 _linearVelocityAfterReset{};
            float3 _angularVelocityAfterReset{};
            float3 _positionAfterSync{};
            float3 _nodeLocalAfterSync{};
            float3 _positionAfterRun{};
            float3 _referenceAfterRun{}; ///< First run, after the same number of ticks
            bool   _activeAfterReset = false;
        };

        struct SimulationResetProbe
        {
            std::array<SimulationResetBody, 2> _bodies{};
            U32 _syncRebased    = 0u;
            U32 _syncTeleported = 0u;
            U32  _writeBackDuringSync = 0u;
            U32  _bodyCount           = 0u;
            bool _valid               = false;
        };

        /// Drops the boxes, resets them, then checks the next pose sync and steps
        [[nodiscard]] static SimulationResetProbe ProbeSimulationReset( PhysicsJolt&                backend,
                                                                        const SimulationResetSetup& setup );

    private:
        [[nodiscard]] static bool driveTerrainTickPose(PhysicsJolt& backend,
                                                       const float3& appliedScale,
                                                       const float3& pendingTranslation,
                                                       const float3& pendingScale,
                                                       const BoundingBox& localBounds,
                                                       bool expectSuspended);
    };
}
#endif

#endif // DIVIDE_PHYSICS_JOLT_RAY_TEST_H_
