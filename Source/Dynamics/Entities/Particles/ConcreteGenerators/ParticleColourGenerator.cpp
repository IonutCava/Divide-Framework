// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/ParticleColourGenerator.h"

namespace Divide
{

void ParticleColourGenerator::generate(const ParticleSpawnSampler& sampler,
    [[maybe_unused]] const U64 deltaTimeUS,
    ParticleData& data,
    const U32 startIndex,
    const U32 endIndex) const
{
    for (U32 i = startIndex; i < endIndex; ++i)
    {
        auto random = sampler.random(i);
        data._startColour[i] = random.range(_minStartCol, _maxStartCol);
        data._endColour[i] = random.range(_minEndCol, _maxEndCol);
    }
}

} //namespace Divide
