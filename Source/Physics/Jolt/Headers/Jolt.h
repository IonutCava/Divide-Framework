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
#ifndef DVD_PHYSICS_JOLT_H_
#define DVD_PHYSICS_JOLT_H_

#ifndef DVD_PHYSICS_API_FOUND_
#define DVD_PHYSICS_API_FOUND_
#endif

#include "Physics/Headers/PhysicsAPIWrapper.h"
#include "Physics/Jolt/Headers/JoltFluidVolumes.h"

#include <Jolt/Core/Factory.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>

namespace Divide
{

class PhysicsAsset;
class SceneGraphNode;
class JoltDebugRenderer;
class JoltRagdoll;
class JoltShapeCache;
class PhysicsCharacterJolt;
class PhysicsJolt final : public PhysicsAPIWrapper
{
#if defined(ENABLE_UNIT_TESTING)
    friend class PhysicsJoltRayTestAccess;
    friend class JoltTestBodies;
#endif
    friend class PhysicsCharacterJolt;

public:
    explicit PhysicsJolt( PlatformContext& context );
    ~PhysicsJolt() override;

    [[nodiscard]] ErrorCode initPhysicsAPI(F32 simSpeed) override;
    [[nodiscard]] bool closePhysicsAPI() override;
    void frameStartedInternal(U64 deltaTimeGameUS ) override;
    void frameEndedInternal(U64 deltaTimeGameUS ) override;
    void idle() override;


    [[nodiscard]] bool initPhysicsScene(Scene& scene) override;
    [[nodiscard]] bool destroyPhysicsScene(const Scene& scene) override;
    void applySceneSettings(const PhysicsSceneSettings& settings) override;
    void               resetSimulationState() override;

    [[nodiscard]] PhysicsQueryStatus intersect( const Ray& intersectionRay,
                                                float2 range,
                                                vector<SGNRayResult>& intersectionsOut,
                                                PhysicsRayQueryScratch& scratch,
                                                PhysicsQueryScope scope = PhysicsQueryScope::DEFAULT ) const override;

    [[nodiscard]] PhysicsAsset* createRigidActor(SceneGraphNode* node, RigidBodyComponent& parentComp) override;
    [[nodiscard]] bool supportsRigidActor(const SceneGraphNode* node) const override;
    [[nodiscard]] PhysicsCharacter* createCharacter(SceneGraphNode* node, CharacterControllerComponent& parentComp) override;
    [[nodiscard]] PhysicsRagdoll_uptr createRagdoll( const PhysicsRagdollDescription& description ) override;

    [[nodiscard]] PhysicsBodyCounts bodyCounts() const override;
    void debugDraw( const float3& cameraPosition, bool allColliders, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut ) override;

    [[nodiscard]] bool applyImpulse(const SceneGraphNode& node, const float3& impulse, const float3& worldPoint) override;
    U32 applyRadialImpulse(const float3& centre, F32 radius, F32 peakImpulse, F32 maxSpeedChange) override;
    [[nodiscard]] bool setLinearVelocity(const SceneGraphNode& node, const float3& velocity) override;
    [[nodiscard]] bool beginDrag(U8 slot, const SceneGraphNode& node, const float3& worldPoint) override;
    void dragTarget(U8 slot, const float3& target, PhysicsDragMode mode) override;
    void endDrag(U8 slot) override;
    [[nodiscard]] bool dragGrabPoint(U8 slot, float3& pointOut) const override;
    [[nodiscard]] PhysicsCastResult castClosest( const PhysicsCast& query ) const override;

private:
    /// False, logging once until there is room again, when the world cannot hold that many more bodies
    [[nodiscard]] bool hasBodyCapacity( const char* ownerName, U32 bodyCount = 1u );
    /// Each counts every call and logs the first
    void reportContactOverflow(const char* nodeName);
    void reportContactReject(const char* nodeName);
    [[nodiscard]] bool beginDrag(U8 slot, JPH::BodyID bodyID, const float3& worldPoint);
    [[nodiscard]] bool applyImpulse(JPH::BodyID bodyID, const float3& impulse, const float3& worldPoint);
    /// Applies every active drag for one tick, before the world steps
    void applyDrags(F32 deltaTimeSec, JPH::Vec3Arg gravity);

    struct DragSlot
    {
        JPH::Vec3 _localPoint = JPH::Vec3::sZero();
        JPH::RVec3 _target = JPH::RVec3::sZero();
        JPH::BodyID _bodyID;
        PhysicsDragMode _mode = PhysicsDragMode::SPRING;
        bool _hasTarget = false;
    };
    std::array<DragSlot, Config::Physics::PLAY_TOOL_MAX_DRAGS> _drags{};

    struct WriteBackEntry
    {
        PhysicsAsset* _asset = nullptr;
        JPH::BodyID _bodyID;
        /// Scene-graph depth; write-back runs parents first
        U32 _depth = 0u;
    };

    vector<WriteBackEntry> _writeBackOrder;

    struct CharacterWriteBackEntry
    {
        PhysicsCharacterJolt* _character = nullptr;
        /// Scene-graph depth; write-back runs parents first
        U32 _depth = 0u;
        /// Position in _characters, so equal depths keep a deterministic order
        U32 _index = 0u;
    };

    vector<CharacterWriteBackEntry> _characterWriteBackOrder;
    JPH::BodyIDVector _activeBodies;
    JPH::BodyIDVector _previousActiveBodies;
    JPH::BodyIDVector _writeBackBodies;
    /// Reused by bodies waking their neighbours, so wake queries do not allocate
    JPH::BodyIDVector _wakeScratch;
    JoltFluidVolumes _fluidVolumes;
    /// Live characters in creation order, which is also their update order
    vector<PhysicsCharacterJolt*> _characters;
    vector<JoltRagdoll*> _ragdolls; ///< All whose bodies are in _physicsSystem, parked ones included
    /// Advances once per write-back pass; bodies record when the simulation last moved them against it
    U64 _writeBackGeneration = 0u;
    std::unique_ptr<JPH::Factory> _factory;
    std::unique_ptr<JoltShapeCache> _shapeCache;
    std::unique_ptr<JPH::JobSystemThreadPool> _threadPool;
    std::unique_ptr<JPH::PhysicsSystem> _physicsSystem;
    std::unique_ptr<JPH::TempAllocatorImplWithMallocFallback> _allocator;
    std::unique_ptr<JoltDebugRenderer> _debugRenderer;
    U32 _maxBodies = 0u;
    U32 _maxBodyPairs = 0u;
    U32 _maxContactConstraints = 0u;
    U32 _tempAllocatorMiB = 0u;
    PhysicsSceneSettings _sceneSettings;
    /// Tells this physics world from every other, in this process or another
    U64 _worldID = 0u;
    bool _broadPhaseDirty = false;
    bool _capacityWarned = false;
    bool _contactOverflowWarned = false;
    bool _contactRejectWarned = false;
    bool _shapeCacheReleasePending = false;
};

};  // namespace Divide

#endif //DVD_PHYSICS_JOLT_H_
