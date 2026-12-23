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
#ifndef DVD_PHYSICS_DEVICE_H_
#define DVD_PHYSICS_DEVICE_H_

#include "Core/Headers/Application.h"
#include "Core/Headers/KernelComponent.h"
#include "Physics/Headers/PhysicsAPIWrapper.h"

namespace Divide {

class PhysicsAsset;
class PXDevice final : public PhysicsAPIWrapper, public FrameListener
{
public:
    enum class PhysicsAPI : U8
    {
        Jolt = 0,
        None,
        COUNT
    };

    explicit PXDevice( PlatformContext& context ) noexcept;
    ~PXDevice() override;

    ErrorCode initPhysicsAPI(F32 simSpeed) override;
    bool closePhysicsAPI() override;

    void updateTimeStep(F32 simSpeed);
    [[nodiscard]] F32 simulationSpeed() const noexcept { return _simulationSpeed; }

    [[nodiscard]] U64 simulatedTickUS(U64 gameTickUS) const noexcept;
    /// One already-scaled tick: step + write-back. Caller runs sync-before-step.
    void fixedUpdate(U64 simulatedStepUS);

    void idle() override;

    bool initPhysicsScene(Scene& scene) override;
    bool destroyPhysicsScene(const Scene& scene) override;
    void applySceneSettings(const PhysicsSceneSettings& settings) override;

    PhysicsAsset* createRigidActor(SceneGraphNode* node, RigidBodyComponent& parentComp) override;
    [[nodiscard]] bool supportsRigidActor(const SceneGraphNode* node) const override;
    [[nodiscard]] PhysicsCharacter* createCharacter(SceneGraphNode* node, CharacterControllerComponent& parentComp) override;
    [[nodiscard]] PhysicsRagdoll_uptr createRagdoll( const PhysicsRagdollDescription& description ) override;
    [[nodiscard]] PhysicsBodyCounts bodyCounts() const override;
    [[nodiscard]] bool applyImpulse(const SceneGraphNode& node, const float3& impulse, const float3& worldPoint) override;
    U32 applyRadialImpulse(const float3& centre, F32 radius, F32 peakImpulse, F32 maxSpeedChange) override;
    [[nodiscard]] bool setLinearVelocity(const SceneGraphNode& node, const float3& velocity) override;
    [[nodiscard]] bool beginDrag(U8 slot, const SceneGraphNode& node, const float3& worldPoint) override;
    void dragTarget(U8 slot, const float3& target, PhysicsDragMode mode) override;
    void endDrag(U8 slot) override;
    [[nodiscard]] bool dragGrabPoint(U8 slot, float3& pointOut) const override;
    void debugDraw(const float3& cameraPosition, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut) override;
    [[nodiscard]] bool debugDrawEnabled() const noexcept { return _debugDrawEnabled.load(std::memory_order_relaxed); }
    void debugDrawEnabled(bool enabled) noexcept { _debugDrawEnabled.store(enabled, std::memory_order_relaxed); }

    [[nodiscard]] PhysicsAPIWrapper& getImpl() { DIVIDE_ASSERT(_api != nullptr); return *_api; }
    [[nodiscard]] const PhysicsAPIWrapper& getImpl() const { DIVIDE_ASSERT(_api != nullptr); return *_api; }

    PhysicsQueryStatus intersect( const Ray& intersectionRay,
                                  float2 range,
                                  vector<SGNRayResult>& intersectionsOut,
                                  PhysicsRayQueryScratch& scratch,
                                  PhysicsQueryScope scope = PhysicsQueryScope::DEFAULT ) const override;

    [[nodiscard]] bool frameStarted( const FrameEvent& evt ) override;
    [[nodiscard]] bool frameEnded( const FrameEvent& evt ) noexcept override;

    PROPERTY_RW(PhysicsAPI, apiID, PhysicsAPI::COUNT);

protected:
    void frameStartedInternal( U64 deltaTimeGameUS ) override;
    void frameEndedInternal( U64 deltaTimeGameUS ) noexcept override;

private:
    PhysicsAPIWrapper_uptr _api = nullptr;
    std::atomic_bool _debugDrawEnabled{ false };
    F32 _simulationSpeed = 1.f;

};

};  // namespace Divide

#endif //DVD_PHYSICS_DEVICE_H_

