// Copyright (c) 2026 DIVIDE-Studio
#pragma once
#ifndef DVD_PHYSICS_JOLT_LAYERS_H_
#define DVD_PHYSICS_JOLT_LAYERS_H_

#include <Jolt/Jolt.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>

namespace Divide
{

/// What a body collides with. Jolt.cpp maps each layer to the broad phase layer of the same name.
namespace Layers
{
    constexpr JPH::ObjectLayer NON_MOVING   = 0u;
    constexpr JPH::ObjectLayer MOVING       = 1u;
    /// Moves, but collides with NON_MOVING only and is left out of queries by default. Put a sensor on MOVING to keep it from
    /// reporting these bodies.
    constexpr JPH::ObjectLayer NON_BLOCKING = 2u;
    constexpr JPH::ObjectLayer NUM_LAYERS   = 3u;
}

namespace BroadPhaseLayers
{
    constexpr JPH::BroadPhaseLayer NON_MOVING( 0u );
    constexpr JPH::BroadPhaseLayer MOVING( 1u );
    constexpr JPH::BroadPhaseLayer NON_BLOCKING( 2u );
    constexpr JPH::uint            NUM_LAYERS( 3u );
}

} // namespace Divide

#endif //DVD_PHYSICS_JOLT_LAYERS_H_
