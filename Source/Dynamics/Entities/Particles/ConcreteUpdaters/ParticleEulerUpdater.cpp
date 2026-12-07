// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/ParticleEulerUpdater.h"

namespace Divide
{

void ParticleEulerUpdater::update(const U64 deltaTimeUS, ParticleData& data)
{
    update(deltaTimeUS, data, VECTOR3_ZERO);
}

void ParticleEulerUpdater::update(const U64 deltaTimeUS, ParticleData& data, const float3& sceneGravity)
{
    const F32 dt = Time::MicrosecondsToSeconds<F32>(deltaTimeUS);
    const float3 ambientAcceleration = _globalAcceleration + sceneGravity * _gravityMultiplier;

    for (U32 i = 0; i < data.aliveCount(); ++i)
    {
        float4& position = data._position[i];
        float4& velocity = data._velocity[i];
        data._previousY[i] = position.y;
        velocity.xyz += (data._acceleration[i].xyz + ambientAcceleration) * dt;
        position.xyz += velocity.xyz * dt;
    }
}

} //namespace Divide
