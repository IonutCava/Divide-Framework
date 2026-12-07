// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/ParticleFloorUpdater.h"

namespace Divide
{

void ParticleFloorUpdater::update([[maybe_unused]] const U64 deltaTimeUS, ParticleData& data)
{
    for (U32 i = 0; i < data.aliveCount(); ++i)
    {
        float4& position = data._position[i];
        const F32 contactY = _floorY + position.w * 0.5f;
        const bool crossedPlane = data._previousY[i] >= contactY && position.y <= contactY;
        if (position.y < contactY || crossedPlane)
        {
            position.y = contactY;
            F32& normalVelocity = data._velocity[i].y;
            if (normalVelocity < 0.f)
            {
                normalVelocity *= -_bounceFactor;
            }
        }
    }
}

} //namespace Divide
