// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/ParticleVelocityFromPositionGenerator.h"

namespace Divide
{

void ParticleVelocityFromPositionGenerator::generate(const ParticleSpawnSampler& sampler,
    [[maybe_unused]] const U64 deltaTimeUS,
    ParticleData& data,
    const U32 startIndex,
    const U32 endIndex) const
{
    for (U32 i = startIndex; i < endIndex; ++i)
    {
        const F32 speedScale = sampler.random(i).range(_minScale, _maxScale);
        data._velocity[i].xyz = speedScale * (data._position[i].xyz - _offset);
    }
}

} //namespace Divide
