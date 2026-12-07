// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/ParticleVelocityGenerator.h"

namespace Divide
{

void ParticleVelocityGenerator::generate(const ParticleSpawnSampler& sampler,
    [[maybe_unused]] const U64 deltaTimeUS,
    ParticleData& data,
    const U32 startIndex,
    const U32 endIndex) const
{
    for (U32 i = startIndex; i < endIndex; ++i)
    {
        auto random = sampler.random(i);
        data._velocity[i].xyz = random.range(_minStartVel, _maxStartVel);
    }
}

} //namespace Divide
