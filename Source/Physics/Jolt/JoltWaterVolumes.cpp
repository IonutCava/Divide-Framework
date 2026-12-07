// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/JoltWaterVolumes.h"

#include "Core/Math/BoundingVolumes/Headers/BoundingBox.h"

#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseQuery.h>
#include <Jolt/Physics/Collision/CollisionCollector.h>

namespace Divide
{
    namespace
    {
        class OverlapCollector final : public JPH::CollideShapeBodyCollector
        {
        public:
            explicit OverlapCollector(JPH::BodyIDVector& hits) noexcept
                : _hits(hits)
            {
            }

            void AddHit(const JPH::BodyID& bodyID) override
            {
                _hits.push_back(bodyID);
            }

        private:
            JPH::BodyIDVector& _hits;
        };

        [[nodiscard]] bool FiniteVec(const float3& value) noexcept
        {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        }

        [[nodiscard]] bool UsableBox(const float3& min, const float3& max) noexcept
        {
            return FiniteVec(min) && FiniteVec(max) && max.x > min.x && max.y > min.y && max.z > min.z;
        }
    }

    U32 JoltWaterVolumes::acquire()
    {
        U32 slot = 0u;
        if (!_freeSlots.empty())
        {
            slot = _freeSlots.back();
            _freeSlots.pop_back();
        }
        else
        {
            slot = to_U32(_volumes.size());
            _volumes.emplace_back();
        }

        _volumes[slot] = Volume{ ._inUse = true, ._active = true };
        return slot;
    }

    void JoltWaterVolumes::release(const U32 slot) noexcept
    {
        if (slot >= _volumes.size() || !_volumes[slot]._inUse)
        {
            return;
        }

        _volumes[slot] = Volume{};
        _freeSlots.push_back(slot);
    }

    bool JoltWaterVolumes::update(const U32 slot, const BoundingBox& worldBounds, const PhysicsFluidSettings& settings) noexcept
    {
        if (slot >= _volumes.size() || !_volumes[slot]._inUse)
        {
            return false;
        }

        Volume& volume = _volumes[slot];
        volume._settings = settings;
        volume._min = worldBounds._min;
        volume._max = worldBounds._max;
        volume._valid = UsableBox(volume._min, volume._max);
        return volume._valid;
    }

    void JoltWaterVolumes::setActive(const U32 slot, const bool state) noexcept
    {
        if (slot < _volumes.size() && _volumes[slot]._inUse)
        {
            _volumes[slot]._active = state;
        }
    }

    U32 JoltWaterVolumes::applyBuoyancy(JPH::PhysicsSystem& physics,
                                        const JPH::BroadPhaseLayerFilter& broadPhaseFilter,
                                        const JPH::ObjectLayerFilter& objectFilter,
                                        const F32 deltaTimeSec)
    {
        if (deltaTimeSec <= 0.f)
        {
            return 0u;
        }

        JPH::BodyInterface& bodyInterface = physics.GetBodyInterface();
        const JPH::Vec3 gravity = physics.GetGravity();
        const JPH::Vec3 surfaceNormal = JPH::Vec3::sAxisY();

        U32 buoyantBodies = 0u;
        for (const Volume& volume : _volumes)
        {
            if (!volume.applies())
            {
                continue;
            }

            const JPH::AABox box(JPH::Vec3(volume._min.x, volume._min.y, volume._min.z),
                                 JPH::Vec3(volume._max.x, volume._max.y, volume._max.z));
            _overlapScratch.clear();
            OverlapCollector collector(_overlapScratch);
            physics.GetBroadPhaseQuery().CollideAABox(box, collector, broadPhaseFilter, objectFilter);
            if (_overlapScratch.empty())
            {
                continue;
            }

            const PhysicsFluidSettings& fluid = volume._settings;
            const JPH::Vec3 centre = box.GetCenter();
            const JPH::RVec3 surfacePoint(centre.GetX(), volume._max.y, centre.GetZ());
            const JPH::Vec3 flow(fluid._flowVelocity.x, fluid._flowVelocity.y, fluid._flowVelocity.z);
            for (const JPH::BodyID& bodyID : _overlapScratch)
            {
                if (bodyInterface.ApplyBuoyancyImpulse(bodyID, surfacePoint, surfaceNormal, fluid._buoyancy, fluid._linearDrag,
                                                       fluid._angularDrag, flow, gravity, deltaTimeSec))
                {
                    ++buoyantBodies;
                }
            }
        }

        return buoyantBodies;
    }

    U32 JoltWaterVolumes::activeCount() const noexcept
    {
        U32 count = 0u;
        for (const Volume& volume : _volumes)
        {
            count += volume.applies() ? 1u : 0u;
        }
        return count;
    }
}
