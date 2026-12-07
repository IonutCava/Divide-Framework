// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/ParticleBasicColourUpdater.h"

namespace Divide
{

void ParticleBasicColourUpdater::update([[maybe_unused]] const U64 deltaTimeUS, ParticleData& data)
{
    for (U32 i = 0; i < data.aliveCount(); ++i)
    {
        data._colour[i] = Lerp(data._startColour[i], data._endColour[i], data._misc[i].y);
    }
}

} //namespace Divide
