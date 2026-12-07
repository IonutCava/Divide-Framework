// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/ParticleBoxGenerator.h"

namespace Divide
{

void ParticleBoxGenerator::generate(const ParticleSpawnSampler& sampler,
    [[maybe_unused]] const U64 deltaTimeUS,
    ParticleData& data,
    const U32 startIndex,
    const U32 endIndex) const
{
    for (U32 i = startIndex; i < endIndex; ++i)
    {
        auto random = sampler.random(i);
        data._position[i].xyz = random.range(_posMin, _posMax);
    }
}

} //namespace Divide
