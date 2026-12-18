// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_TEST_DECALS_SCENE_H
#define DVD_TEST_DECALS_SCENE_H

#include "Scenes/Headers/Scene.h"

namespace Divide
{

class SceneGraphNode;

/// Greybox validation scene for clustered decals. The decals are DecalComponent nodes in the scene data: wall and floor
/// grids, overlapping priorities, an overlap stack past the per-cluster cap, a masked receiver, a decal outside the
/// default view and one that follows a moving box. The code only moves the box.
BEGIN_SCENE(TestDecals)
    explicit TestDecals(PlatformContext& context, Project& parent, const SceneEntry& entry);
    ~TestDecals() override;

    bool load() override;
    void postLoadMainThread() override;

   protected:
    /// Runs on the fixed simulation step
    void updateSceneStateInternal(U64 deltaTimeUS) override;

   private:
    SceneGraphNode* _movingBox{ nullptr };
    float3 _movingBoxHome{};
    D64 _movingBoxTimeS{ 0.0 };
    U8 _fixedStepsBeforeHome{ 2u };
END_SCENE(TestDecals)

}  // namespace Divide

#endif //DVD_TEST_DECALS_SCENE_H
