// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/ParticleRoundGenerator.h"

namespace Divide
{

void ParticleRoundGenerator::generate(const ParticleSpawnSampler& sampler,
    [[maybe_unused]] const U64 deltaTimeUS,
    ParticleData& data,
    const U32 startIndex,
    const U32 endIndex) const
{
    for (U32 i = startIndex; i < endIndex; ++i)
    {
        const F32 angle = sampler.random(i).range(0.f, M_PI_MUL_2_f);
        data._position[i].xyz = _center + float3{_radX * std::sin(angle), _radY * std::cos(angle), 0.f};
    }
}

} //namespace Divide
