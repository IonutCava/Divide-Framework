// Copyright (c) 2026 DIVIDE-Studio
#pragma once

#include "Graphs/Headers/SceneNode.h"

namespace Divide
{
namespace XML
{
    class Node;
}

struct ParticleEmitterSettings
{
    Str<256> _texture;
    FColour4 _colourStart = {1.f, 1.f, 1.f, 1.f};
    FColour4 _colourEnd = {1.f, 1.f, 1.f, 0.f};
    U64 _burstPeriodUS = 0u;
    U64 _burstDelayUS = 0u;
    float3 _position = VECTOR3_ZERO;
    float3 _halfExtent = {0.3f, 0.f, 0.3f};
    float3 _velocityMin = {-1.f, 2.f, -1.f};
    float3 _velocityMax = {1.f, 4.f, 1.f};
    float3 _acceleration = VECTOR3_ZERO;
    /// Snaps box spawn points to a grid around the box centre, e.g. drip points along an edge. 0 leaves an axis continuous
    float3 _spawnSpacing = VECTOR3_ZERO;
    float2 _radius = {1.f, 1.f};
    float2 _speed = {1.f, 3.f};
    float2 _lifetime = {2.f, 4.f};
    float2 _size = {0.15f, 0.25f};
    /// Camera distances where particles start to appear and are fully visible, in world units. 0 turns the fade off
    float2 _nearFade = VECTOR2_ZERO;
    U32 _capacity = 1024u;
    U32 _seed = 1u;
    U32 _burstCount = 0u;
    U32 _shape = 0u;
    U32 _velocityMode = 0u;
    U32 _collision = 0u;
    F32 _rate = 128.f;
    F32 _gravityScale = 1.f;
    F32 _floorHeight = 0.f;
    F32 _restitution = 0.65f;
    F32 _softDistance = 0.25f;
    /// Stretches each particle along its own velocity by the distance it covers in this many seconds
    F32 _velocityShutter = 0.f;
    F32 _emissionGain = 1.f;
    /// Scale of the unshadowed point and spot light the particles scatter
    F32 _localLightGain = 0.f;
    /// Above 0, draws each particle as a ray-marched flame this tall, as wide as the particle's size. Of the other look
    /// settings only the emission gain and the near fade apply to it
    F32 _flameHeight = 0.f;
    bool _enabled = true;
    /// Hides particles under static cover. Needs world AO, which only knows the scene around the camera
    bool _skyMask = false;

    bool operator==(const ParticleEmitterSettings&) const = default;
};

/// Deterministic identity of an emitter node: its name, its ancestors' names (nearest first) and,
/// for nodes loaded from scene XML, the hash of the node's child-index path in that XML (0 otherwise).
[[nodiscard]] U64 ParticleEmitterIdentityHash(std::string_view nodeName, std::span<const std::string_view> ancestorNames, U64 xmlLoadPath) noexcept;
/// Resource names are cache keys, so two live emitters must never share one. Tries "<node>_particle_<identity>",
/// then "_1", "_2", ... until tryReserve atomically claims a name nobody holds. Returns an empty name if none is free.
[[nodiscard]] Str<256> ReserveParticleEmitterName(std::string_view nodeName, U64 identityHash, const DELEGATE<bool, std::string_view>& tryReserve);

[[nodiscard]] bool ValidateParticleEmitterSettings(const ParticleEmitterSettings& settings) noexcept;
[[nodiscard]] bool LoadParticleEmitterSettings(const XML::Node& tree, ParticleEmitterSettings& settings);
void SaveParticleEmitterSettings(const ParticleEmitterSettings& settings, const XML::Node& tree);
}
