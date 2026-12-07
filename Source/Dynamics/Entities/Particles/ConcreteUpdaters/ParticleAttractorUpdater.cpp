// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/ParticleAttractorUpdater.h"

namespace Divide
{

void ParticleAttractorUpdater::update([[maybe_unused]] const U64 deltaTimeUS, ParticleData& data)
{
    for (U32 i = 0; i < data.aliveCount(); ++i)
    {
        for (const float4& attractor : _attractors)
        {
            const float3 offset = attractor.xyz - data._position[i].xyz;
            const F32 distanceSq = offset.dot(offset);
            if (distanceSq > EPSILON_F32)
            {
                data._acceleration[i].xyz += offset * (attractor.w / distanceSq);
            }
        }
    }
}

} //namespace Divide
