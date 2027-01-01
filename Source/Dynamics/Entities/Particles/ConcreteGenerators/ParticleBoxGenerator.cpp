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
        float3 position = random.range(_posMin, _posMax);
        for (U8 axis = 0u; axis < 3u; ++axis)
        {
            if (_spacing[axis] > EPSILON_F32)
            {
                // Tolerance keeps the outermost point when the extent is a multiple of the spacing
                const F32 lastPoint = std::floor(_halfExtent[axis] / _spacing[axis] + 1e-3f);
                const F32 point = std::round((position[axis] - _pos[axis]) / _spacing[axis]);
                const F32 snapped = _pos[axis] + std::clamp(point, -lastPoint, lastPoint) * _spacing[axis];
                position[axis] = std::clamp(snapped, _posMin[axis], _posMax[axis]);
            }
        }
        data._position[i].xyz = position;
    }
}

} //namespace Divide
