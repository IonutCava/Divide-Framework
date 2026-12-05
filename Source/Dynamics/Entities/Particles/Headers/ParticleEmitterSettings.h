// Copyright (c) 2026 DIVIDE-Studio
#pragma once

#include "Graphs/Headers/SceneNode.h"

namespace Divide
{
struct ParticleEmitterSettings
{
    U32 _capacity = 1024u;
    bool _enabled = true;
    U32 _seed = 1u;
    F32 _rate = 128.f;
    U32 _burstCount = 0u;
    U64 _burstPeriodUS = 0u;
    U64 _burstDelayUS = 0u;
    U32 _shape = 0u;
    float3 _position = VECTOR3_ZERO;
    float3 _halfExtent = {0.3f, 0.f, 0.3f};
    float2 _radius = {1.f, 1.f};
    U32 _velocityMode = 0u;
    float3 _velocityMin = {-1.f, 2.f, -1.f};
    float3 _velocityMax = {1.f, 4.f, 1.f};
    float2 _speed = {1.f, 3.f};
    float2 _lifetime = {2.f, 4.f};
    float2 _size = {0.15f, 0.25f};
    FColour4 _colourStart = {1.f, 1.f, 1.f, 1.f};
    FColour4 _colourEnd = {1.f, 1.f, 1.f, 0.f};
    F32 _gravityScale = 1.f;
    float3 _acceleration = VECTOR3_ZERO;
    U32 _collision = 0u;
    F32 _floorHeight = 0.f;
    F32 _restitution = 0.65f;
    Str<256> _texture;

    bool operator==(const ParticleEmitterSettings&) const = default;
};

[[nodiscard]] bool ValidateParticleEmitterSettings(const ParticleEmitterSettings& settings) noexcept;
[[nodiscard]] bool LoadParticleEmitterSettings(const boost::property_tree::ptree& tree, ParticleEmitterSettings& settings);
void SaveParticleEmitterSettings(const ParticleEmitterSettings& settings, boost::property_tree::ptree& tree);
}
