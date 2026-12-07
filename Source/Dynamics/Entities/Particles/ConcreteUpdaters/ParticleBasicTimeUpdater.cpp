// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/ParticleBasicTimeUpdater.h"

namespace Divide
{

void ParticleBasicTimeUpdater::update(const U64 deltaTimeUS, ParticleData& data)
{
    const F32 dt = Time::MicrosecondsToSeconds<F32>(deltaTimeUS);
    U32 i = 0u;
    while (i < data.aliveCount())
    {
        float4& lifetime = data._misc[i];
        lifetime.x -= dt;
        if (lifetime.x <= 0.f)
        {
            data.kill(i);
        }
        else
        {
            lifetime.y = eastl::clamp(1.f - lifetime.x * lifetime.z, 0.f, 1.f);
            ++i;
        }
    }
}

} //namespace Divide
