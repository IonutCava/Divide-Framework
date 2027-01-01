/*
Copyright (c) 2018 DIVIDE-Studio
Copyright (c) 2009 Ionut Cava

This file is part of DIVIDE Framework.

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software
and associated documentation files (the "Software"), to deal in the Software
without restriction,
including without limitation the rights to use, copy, modify, merge, publish,
distribute, sublicense,
and/or sell copies of the Software, and to permit persons to whom the Software
is furnished to do so,
subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED,
INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
DAMAGES OR OTHER LIABILITY,
WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
CONNECTION WITH THE SOFTWARE
OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

*/

#pragma once
#ifndef DVD_RIGID_BODY_COMPONENT_H_
#define DVD_RIGID_BODY_COMPONENT_H_

#include "SGNComponent.h"
#include "Physics/Headers/ManualCollider.h"
#include "Physics/Headers/PhysicsAsset.h"

namespace Divide {
class SceneGraph;

    enum class PhysicsGroup : U8 {
        GROUP_STATIC = 0,
        GROUP_DYNAMIC,
        GROUP_KINEMATIC,
        GROUP_RAGDOL,
        GROUP_VEHICLE,
        GROUP_IGNORE,
        /// Simulated like GROUP_DYNAMIC, but only static bodies and fluid volumes affect it. No other body, character, collision
        /// callback or default query notices it, so nothing that matters to a simulation may depend on it.
        GROUP_NON_BLOCKING,
        GROUP_COUNT
    };

    /// Packed pending world pose (orientation, translation, scale) a terrain collider was last rejected at
    using TerrainPoseKey = std::array<F32, 10>;

    struct TerrainPoseRejection
    {
        TerrainPoseKey _pose{};
        U64 _heightRevision = 0u;
    };

    enum class StaticSubmeshCollider : U32
    {
        NONE = 0,
        TRIANGLE_MESH,
        CONVEX_HULL,
        COUNT
    };

    BEGIN_COMPONENT(RigidBody, ComponentType::RIGID_BODY)
      public:
        RigidBodyComponent(SceneGraphNode* parentSGN, PlatformContext& context);
        ~RigidBodyComponent() override;

        void physicsCollisionGroup(PhysicsGroup group);

        /// Replaces the node's own shape. The body becomes static and ignores the node's transform.
        /// Call it on the main thread, outside a physics step. The old body stays until the next frame start.
        void manualColliders( vector<ManualCollider> colliders );
        [[nodiscard]] std::span<const ManualCollider> manualColliders() const noexcept { return _manualColliders; }

        void loadFromXML(const XML::Node& pt) override;

        /// Write-back generation in which the simulation last moved this node's body; 0 without a body
        [[nodiscard]] U64 simulationMoveGeneration() const noexcept;
        /// Whether a scene ray should test this node's bounds. Active colliders answer through the physics query instead
        /// unless includeActiveColliders is set, and non-blocking bodies are never picked.
        [[nodiscard]] bool isPickedByBounds( bool includeActiveColliders ) const noexcept;
        [[nodiscard]] bool hasActiveCollider() const noexcept { return _rigidBody != nullptr && _rigidBody->isInWorld(); }
        /// Backend handle of the node's dynamic body while it is in the world, or U32_MAX
        [[nodiscard]] U32 dynamicBodyHandle() const noexcept { return hasActiveCollider() ? _rigidBody->dynamicBodyHandle() : U32_MAX; }

        void onCollision(const RigidBodyComponent& collider);

        /// The scene graph only searches for collisions that involve a node with a callback. Pass an empty delegate to stop listening.
        /// Call it between scene updates, not from a task or from inside a collision callback.
        void onCollisionCbk( const DELEGATE<void, const RigidBodyComponent&>& cbk );
        [[nodiscard]] bool hasCollisionCbk() const noexcept { return static_cast<bool>(_collisionCbk); }

        PROPERTY_R(PhysicsGroup, physicsCollisionGroup, PhysicsGroup::GROUP_COUNT);
        PROPERTY_R(bool, isKinematic, false);
        PROPERTY_RW(bool, showCollider, false);
        PROPERTY_RW(StaticSubmeshCollider, staticSubmeshCollider, StaticSubmeshCollider::NONE);

        class Attorney
        {
            friend class Divide::SceneGraph;
            static void SetSimulationActive( RigidBodyComponent& body, const bool active )
            {
                if ( body._rigidBody != nullptr )
                {
                    body._rigidBody->sceneActive( active );
                }
            }
            friend class PhysicsJolt;
            friend class JoltTerrainColliderGate;
            friend class Terrain;
            static bool geometryRejected( const RigidBodyComponent& body ) noexcept { return body._geometryRejected; }
            static void rejectGeometry( RigidBodyComponent& body, const bool rejected = true ) noexcept { body._geometryRejected = rejected; }
            /// Returns whether the body was already rejected. Only a rejected terrain allocates the record.
            static bool setTerrainTransformRejected(RigidBodyComponent& body, const bool rejected, const TerrainPoseKey& pose = {}, const U64 heightRevision = 0u)
            {
                const bool wasRejected = body._terrainPoseRejection != nullptr;
                if (!rejected)
                {
                    body._terrainPoseRejection.reset();
                    return wasRejected;
                }
                if (!wasRejected)
                {
                    body._terrainPoseRejection = std::make_unique<TerrainPoseRejection>();
                }
                body._terrainPoseRejection->_pose = pose;
                body._terrainPoseRejection->_heightRevision = heightRevision;
                return wasRejected;
            }
            /// True while the terrain stays rejected at the same pose and height revision, so creation is not retried
            [[nodiscard]] static bool terrainTransformStillRejected(const RigidBodyComponent& body, const TerrainPoseKey& pose, const U64 heightRevision) noexcept
            {
                const TerrainPoseRejection* rejection = body._terrainPoseRejection.get();
                return rejection != nullptr && rejection->_heightRevision == heightRevision &&
                       std::memcmp(rejection->_pose.data(), pose.data(), sizeof(F32) * pose.size()) == 0;
            }
            static bool submeshColliderGeometryRejected(const RigidBodyComponent& body, const StaticSubmeshCollider mode) noexcept
            {
                const U32 modeValue = to_U32(mode);
                return modeValue > to_U32(StaticSubmeshCollider::NONE) &&
                       modeValue < to_U32(StaticSubmeshCollider::COUNT) &&
                       (body._rejectedSubmeshColliderModes & (1u << (modeValue - 1u))) != 0u;
            }
            static void rejectSubmeshColliderGeometry(RigidBodyComponent& body, const StaticSubmeshCollider mode) noexcept
            {
                const U32 modeValue = to_U32(mode);
                if (modeValue > to_U32(StaticSubmeshCollider::NONE) && modeValue < to_U32(StaticSubmeshCollider::COUNT))
                {
                    body._rejectedSubmeshColliderModes |= to_U8(1u << (modeValue - 1u));
                }
            }
        };

      private:
        bool filterCollision(const RigidBodyComponent& collider);
        [[nodiscard]] bool isAlwaysStatic() const;

      private:
        DELEGATE<void, const RigidBodyComponent&> _collisionCbk;
        vector<ManualCollider> _manualColliders;
        PhysicsAsset_uptr _rigidBody;
        /// Set only while a terrain collider is rejected for its transform, so other bodies pay one pointer
        std::unique_ptr<TerrainPoseRejection> _terrainPoseRejection;
        StaticSubmeshCollider _appliedSubmeshCollider = StaticSubmeshCollider::COUNT;
        /// Group last applied to _rigidBody; RigidBodySystem applies changes at frame start
        PhysicsGroup _appliedCollisionGroup = PhysicsGroup::GROUP_COUNT;
        U8 _rejectedSubmeshColliderModes = 0u;
        bool _geometryRejected = false;
        bool _rebuildBody = false;
        bool _nonStaticTerrainGroupLogged = false;
    END_COMPONENT(RigidBody)

    

} //namespace Divide

#endif //DVD_RIGID_BODY_COMPONENT_H_
