// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_TEST_PLACEMENT_SCENE_H_
#define DVD_TEST_PLACEMENT_SCENE_H_

#include "Scenes/Headers/Scene.h"

namespace Divide
{

/// Greybox validation scene for vegetation placement by rules. Its terrain lays out one case per region: open meadow,
/// a painted forest with a clearing, a road excluded through a terrain blend layer, a pad that excludes everything, a
/// cutting that excludes trees only, bare forest floor that excludes grass only, a lake below the declared water level
/// and five ramps of rising slope. Once the terrain has placed its vegetation the scene reads the terrain's census,
/// logs what stands in each region and reports every case that placement got wrong as an error.
BEGIN_SCENE(TestPlacement)
    explicit TestPlacement(PlatformContext& context, Project& parent, const SceneEntry& entry);
    ~TestPlacement() override;

    bool unload() override;

   protected:
    /// Runs on the fixed simulation step
    void updateSceneStateInternal(U64 deltaTimeUS) override;

   private:
    U64 _nextPollUS{ 0u };
    bool _reported{ false };
END_SCENE(TestPlacement)

}  // namespace Divide

#endif //DVD_TEST_PLACEMENT_SCENE_H_
