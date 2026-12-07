// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/ParticleSphereVelocityGenerator.h"

namespace Divide
{

void ParticleSphereVelocityGenerator::generate(const ParticleSpawnSampler& sampler,
    [[maybe_unused]] const U64 deltaTimeUS,
    ParticleData& data,
    const U32 startIndex,
    const U32 endIndex) const
{
    for (U32 i = startIndex; i < endIndex; ++i)
    {
        auto random = sampler.random(i);
        const F32 y = random.range(-1.f, 1.f);
        const F32 angle = random.range(0.f, M_PI_MUL_2_f);
        const F32 speed = random.range(_minVel, _maxVel);
        const F32 xz = std::sqrt(eastl::max(0.f, 1.f - y * y));
        data._velocity[i].xyz = speed * float3{xz * std::cos(angle), y, xz * std::sin(angle)};
    }
}

} //namespace Divide
