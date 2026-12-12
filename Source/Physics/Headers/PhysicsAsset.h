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
#ifndef DVD_PHYSICS_ASSET_H_
#define DVD_PHYSICS_ASSET_H_

namespace Divide {
enum class PhysicsGroup : U8;
class RigidBodyComponent;
class TransformComponent;
struct TransformValues;

class PhysicsAsset
{
public:
    explicit PhysicsAsset(RigidBodyComponent& parent) noexcept;
    virtual ~PhysicsAsset() = default;

    virtual void physicsCollisionGroup(PhysicsGroup group);
    /// Applies node scale and primitive bounds edits to the collider and adds or removes the body from the world.
    /// Structural, so it runs at frame start only.
    virtual void syncShapeFromSceneNode();
    /// Applies node pose edits to a body that is in the world; runs before every physics tick
    virtual void syncPoseFromSceneNode(U64 simulatedStepUS);
    /// Shape, then pose
    void syncFromSceneNode();

    /// Backend write-back generation in which the simulation last moved this node; 0 if it never has
    [[nodiscard]] virtual U64 simulationMoveGeneration() const noexcept;
    [[nodiscard]] virtual bool isInWorld() const noexcept { return false; }
    /// Backend handle of a dynamic body, or U32_MAX for anything else (static, kinematic, trigger volumes, no body)
    [[nodiscard]] virtual U32 dynamicBodyHandle() const noexcept { return U32_MAX; }
    /// Bodies of an inactive (retained) scene leave the world until the scene is active again
    virtual void sceneActive(bool state);
    /// The scene restored its nodes' default transforms. Puts the body on its node's pending pose with zero velocity,
    /// awake when dynamic, and with the same sync bookkeeping as a body created there.
    virtual void resetSimulationState();

    [[nodiscard]] RigidBodyComponent& getParent() const noexcept { return _parentComponent; }

protected:
    /// World transform composed from pending local values, valid before TransformSystem resolves the frame
    [[nodiscard]] static TransformValues PendingWorldTransform(const TransformComponent& transform);
    /// Local transform including edits not yet picked up by TransformSystem
    [[nodiscard]] static TransformValues PendingLocalTransform(const TransformComponent& transform);

protected:
    RigidBodyComponent & _parentComponent;
};

FWD_DECLARE_MANAGED_CLASS(PhysicsAsset);

};

#endif //DVD_PHYSICS_ASSET_H_
