// Copyright (c) 2026 DIVIDE-Studio
#pragma once
#ifndef DVD_TEST_NAVIGATION_SCENE_H_
#define DVD_TEST_NAVIGATION_SCENE_H_

#include "Scenes/Headers/Scene.h"

namespace Divide
{
class IMPrimitive;

/// Feature-test scene: bakes a navmesh from the heightfield terrain plus any explicit NAVIGATION obstacle nodes, plans a
/// route across the terrain and draws both the navmesh and the route.
BEGIN_SCENE(TestNavigation)
    explicit TestNavigation(PlatformContext& context, Project& parent, const SceneEntry& entry);
    ~TestNavigation() override;

    bool load() override;
    bool unload() override;
    void updateSceneStateInternal(U64 deltaTimeUS) override;
    void debugDraw(GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut) override;

   private:
    void planRoute();

   private:
    IMPrimitive* _pathLines = nullptr;
    vector<float3> _path;
    bool _routePlanned = false;
    bool _pathDirty = false;
END_SCENE(TestNavigation)

} //namespace Divide

#endif //DVD_TEST_NAVIGATION_SCENE_H_
