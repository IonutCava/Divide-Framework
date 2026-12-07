// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/ParticleVelocityColourUpdater.h"

namespace Divide
{

void ParticleVelocityColourUpdater::update([[maybe_unused]] const U64 deltaTimeUS, ParticleData& data)
{
    const auto normalize = [](const F32 value, const F32 min, const F32 max)
    {
        return min < max ? eastl::clamp((value - min) / (max - min), 0.f, 1.f) : 0.f;
    };

    for (U32 i = 0; i < data.aliveCount(); ++i)
    {
        const float4& velocity = data._velocity[i];
        data._colour[i].set(
            normalize(velocity.x, _minVel.x, _maxVel.x),
            normalize(velocity.y, _minVel.y, _maxVel.y),
            normalize(velocity.z, _minVel.z, _maxVel.z),
            Lerp(data._startColour[i].a, data._endColour[i].a, data._misc[i].y));
    }
}

} //namespace Divide
