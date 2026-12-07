// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/ParticleTimeGenerator.h"

namespace Divide
{

void ParticleTimeGenerator::generate(const ParticleSpawnSampler& sampler,
    [[maybe_unused]] const U64 deltaTimeUS,
    ParticleData& data,
    const U32 startIndex,
    const U32 endIndex) const
{
    for (U32 i = startIndex; i < endIndex; ++i)
    {
        const F32 lifetime = sampler.random(i).range(_minTime, _maxTime);
        data._misc[i].set(lifetime, 0.f, lifetime > EPSILON_F32 ? 1.f / lifetime : 0.f, 0.f);
    }
}

} //namespace Divide
