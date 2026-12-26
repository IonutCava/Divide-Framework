// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/JoltWaterVolumes.h"

#include "Core/Math/BoundingVolumes/Headers/BoundingBox.h"

#include <Jolt/Physics/Body/BodyLock.h>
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

    void JoltWaterVolumes::Volume::queueWake() noexcept
    {
        if (!_valid)
        {
            return;
        }
        if (_wakePending)
        {
            _wakeMin = Min(_wakeMin, _min);
            _wakeMax = Max(_wakeMax, _max);
        }
        else
        {
            _wakeMin = _min;
            _wakeMax = _max;
            _wakePending = true;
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

        const Volume previous = _volumes[slot];
        _volumes[slot] = Volume{ ._wakeMin = previous._wakeMin, ._wakeMax = previous._wakeMax, ._inUse = true, ._active = true, ._wakePending = previous._wakePending };
        return slot;
    }

    void JoltWaterVolumes::release(const U32 slot) noexcept
    {
        if (slot >= _volumes.size() || !_volumes[slot]._inUse)
        {
            return;
        }

        Volume& volume = _volumes[slot];
        if (volume._active)
        {
            volume.queueWake();
        }
        _volumes[slot] = Volume{ ._wakeMin = volume._wakeMin, ._wakeMax = volume._wakeMax, ._wakePending = volume._wakePending };
        _freeSlots.push_back(slot);
    }

    bool JoltWaterVolumes::update(const U32 slot, const BoundingBox& worldBounds, const PhysicsFluidSettings& settings) noexcept
    {
        if (slot >= _volumes.size() || !_volumes[slot]._inUse)
        {
            return false;
        }

        Volume& volume = _volumes[slot];
        const bool changed = !volume._valid || volume._settings != settings || volume._min != worldBounds._min || volume._max != worldBounds._max;
        if (!changed)
        {
            return true;
        }

        if (volume._active)
        {
            volume.queueWake();
        }
        volume._settings = settings;
        volume._min = worldBounds._min;
        volume._max = worldBounds._max;
        volume._valid = UsableBox(volume._min, volume._max);
        if (volume._active)
        {
            volume.queueWake();
        }
        return volume._valid;
    }

    void JoltWaterVolumes::setActive(const U32 slot, const bool state) noexcept
    {
        if (slot < _volumes.size() && _volumes[slot]._inUse && _volumes[slot]._active != state)
        {
            _volumes[slot]._active = state;
            _volumes[slot].queueWake();
        }
    }

    void JoltWaterVolumes::setShown( const U32 slot, const bool state ) noexcept
    {
        if ( slot < _volumes.size() && _volumes[slot]._inUse )
        {
            _volumes[slot]._shown = state;
        }
    }

    U32 JoltWaterVolumes::applyBuoyancy(JPH::PhysicsSystem& physics,
                                        const JPH::BroadPhaseLayerFilter& broadPhaseFilter,
                                        const JPH::ObjectLayerFilter& objectFilter,
                                        const F32 deltaTimeSec)
    {
        JPH::BodyInterface& bodyInterface = physics.GetBodyInterface();
        for (Volume& volume : _volumes)
        {
            if (volume._wakePending)
            {
                bodyInterface.ActivateBodiesInAABox(JPH::AABox(JPH::Vec3(volume._wakeMin.x, volume._wakeMin.y, volume._wakeMin.z),
                                                               JPH::Vec3(volume._wakeMax.x, volume._wakeMax.y, volume._wakeMax.z)),
                                                    broadPhaseFilter, objectFilter);
                volume._wakePending = false;
            }
        }

        if (deltaTimeSec <= 0.f)
        {
            return 0u;
        }

        const JPH::BodyLockInterface& locks = physics.GetBodyLockInterface();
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
                // Body::ApplyBuoyancyImpulse leaves the sleep timer alone, unlike the BodyInterface variant, so a body settled
                // in the fluid can fall asleep
                JPH::BodyLockWrite lock(locks, bodyID);
                if (!lock.Succeeded())
                {
                    continue;
                }
                JPH::Body& body = lock.GetBody();
                if (body.IsDynamic() && body.IsActive() &&
                    body.ApplyBuoyancyImpulse(surfacePoint, surfaceNormal, fluid._buoyancy, fluid._linearDrag,
                                              fluid._angularDrag, flow, gravity, deltaTimeSec))
                {
                    ++buoyantBodies;
                }
            }
        }

        return buoyantBodies;
    }

    F32 JoltWaterVolumes::submergedFraction(const float3& feet, const F32 height) const noexcept
    {
        if (!(height > 0.f))
        {
            return 0.f;
        }

        F32 fraction = 0.f;
        for (const Volume& volume : _volumes)
        {
            if (volume.applies() &&
                feet.x >= volume._min.x && feet.x <= volume._max.x &&
                feet.y >= volume._min.y && feet.y <= volume._max.y &&
                feet.z >= volume._min.z && feet.z <= volume._max.z)
            {
                fraction = std::max(fraction, std::min((volume._max.y - feet.y) / height, 1.f));
            }
        }
        return fraction;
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
