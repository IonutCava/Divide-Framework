/*
   Copyright (c) 2026 DIVIDE-Studio
   This file is part of DIVIDE Framework.
   SPDX-License-Identifier: MIT
*/

#pragma once
#ifndef DVD_HEAT_HAZE_SYSTEM_H_
#define DVD_HEAT_HAZE_SYSTEM_H_

#include "ECSSystem.h"
#include "Core/Headers/PlatformContextComponent.h"
#include "ECS/Components/Headers/HeatHazeComponent.h"

namespace Divide
{
    class HeatHazeSystem final : public PlatformContextComponent,
                                 public ECSSystem<HeatHazeSystem, HeatHazeComponent>
    {
        using Parent = ECSSystem<HeatHazeSystem, HeatHazeComponent>;

    public:
        HeatHazeSystem( ECS::ECSEngine& parentEngine, PlatformContext& context );

        /// Replaces the list with every enabled volume at its node's current world transform. Run it after the step's transforms.
        void gatherVolumes( vector<HeatHaze::Volume>& volumesOut );
    };

} // namespace Divide

#endif //DVD_HEAT_HAZE_SYSTEM_H_
