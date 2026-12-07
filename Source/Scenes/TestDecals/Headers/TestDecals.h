// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_TEST_DECALS_SCENE_H
#define DVD_TEST_DECALS_SCENE_H

#include "Scenes/Headers/Scene.h"

namespace Divide
{

class SceneGraphNode;

/// Greybox validation scene for clustered decals: wall and floor grids, an overlap stack past the per-cluster cap,
/// a decal outside the default view and one that follows a moving box. See docs/architecture/decals.md.
BEGIN_SCENE(TestDecals)
    explicit TestDecals(PlatformContext& context, Project& parent, const SceneEntry& entry);
    ~TestDecals() override;

    bool load() override;
    void postLoadMainThread() override;

   protected:
    /// Runs on the fixed simulation step
    void updateSceneStateInternal(U64 deltaTimeUS) override;

   private:
    void placeDecals();

   private:
    SceneGraphNode* _movingBox{ nullptr };
    float3 _movingBoxHome{};
    D64 _movingBoxTimeS{ 0.0 };
    F32 _movingBoxOffset{ 0.0f };
    U32 _movingBoxDecal{ U32_MAX };
    U16 _splatDefinition{ U16_MAX };
    U16 _bulletHoleDefinition{ U16_MAX };
    U16 _checkerDefinition{ U16_MAX };
    U8 _fixedStepsBeforePlacement{ 2u };
END_SCENE(TestDecals)

}  // namespace Divide

#endif //DVD_TEST_DECALS_SCENE_H
