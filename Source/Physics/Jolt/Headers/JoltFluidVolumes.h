// Copyright (c) 2026 DIVIDE-Studio
#pragma once
#ifndef DVD_PHYSICS_JOLT_FLUID_VOLUMES_H_
#define DVD_PHYSICS_JOLT_FLUID_VOLUMES_H_

#include "Physics/Headers/PhysicsFluidSettings.h"

#include <Jolt/Physics/PhysicsSystem.h>

namespace Divide
{

class BoundingBox;

/// Axis-aligned buoyancy volumes for the Jolt backend. A slot stays valid from acquire() to release().
/// Each Kernel tick, applyBuoyancy() pushes the awake dynamic bodies, non-blocking ones included, overlapping each active volume
/// with Jolt's buoyancy impulse. Sleeping bodies are left asleep; they are woken only when a volume's box, settings or active state changes.
class JoltFluidVolumes
{
public:
    [[nodiscard]] U32 acquire();
    void release(U32 slot) noexcept;

    /// Stores the volume's world box and settings. Returns false, leaving the volume inert, when the box has a
    /// non-finite corner or a zero extent on any axis.
    bool update(U32 slot, const BoundingBox& worldBounds, const PhysicsFluidSettings& settings) noexcept;
    void setActive(U32 slot, bool state) noexcept;
    void setShown( U32 slot, bool state ) noexcept;

    /// One tick of buoyancy and drag for the bodies that pass the filters; returns how many bodies received an impulse
    U32 applyBuoyancy(JPH::PhysicsSystem& physics,
                      const JPH::BroadPhaseLayerFilter& broadPhaseFilter,
                      const JPH::ObjectLayerFilter& objectFilter,
                      F32 deltaTimeSec);

    /// Volumes that are in use, active and have a valid box
    [[nodiscard]] U32 activeCount() const noexcept;
    /// Share of a height standing at feet that is below the surface of the highest active volume containing feet, 0 to 1
    [[nodiscard]] F32 submergedFraction(const float3& feet, F32 height) const noexcept;

    template<typename Fn>
    void forEachActive(Fn&& fn) const
    {
        for (const Volume& volume : _volumes)
        {
            if (volume.applies())
            {
                fn( volume._min, volume._max, volume._shown );
            }
        }
    }

private:
    struct Volume
    {
        PhysicsFluidSettings _settings;
        float3 _min = VECTOR3_ZERO;
        float3 _max = VECTOR3_ZERO;
        /// Region whose bodies wake at the next applyBuoyancy(), covering the old and new box of a changed volume
        float3 _wakeMin = VECTOR3_ZERO;
        float3 _wakeMax = VECTOR3_ZERO;
        bool _inUse = false;
        bool _active = false;
        bool _valid = false;
        bool _shown = false; ///< Debug draw
        bool _wakePending = false;

        [[nodiscard]] bool applies() const noexcept { return _inUse && _active && _valid; }
        /// Adds this volume's current box to the pending wake region if the box is usable
        void queueWake() noexcept;
    };

    vector<Volume> _volumes;
    vector<U32> _freeSlots;
    /// Reused for every broad-phase overlap query, so steady-state ticks do not allocate
    JPH::BodyIDVector _overlapScratch;
};

} // namespace Divide

#endif //DVD_PHYSICS_JOLT_FLUID_VOLUMES_H_
