// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/ParticlePositionColourUpdater.h"

namespace Divide
{

void ParticlePositionColourUpdater::update([[maybe_unused]] const U64 deltaTimeUS, ParticleData& data)
{
    const auto normalize = [](const F32 value, const F32 min, const F32 max)
    {
        return min < max ? eastl::clamp((value - min) / (max - min), 0.f, 1.f) : 0.f;
    };

    for (U32 i = 0; i < data.aliveCount(); ++i)
    {
        const float4& position = data._position[i];
        data._colour[i].set(
            normalize(position.x, _minPos.x, _maxPos.x),
            normalize(position.y, _minPos.y, _maxPos.y),
            normalize(position.z, _minPos.z, _maxPos.z),
            Lerp(data._startColour[i].a, data._endColour[i].a, data._misc[i].y));
    }
}

} //namespace Divide
