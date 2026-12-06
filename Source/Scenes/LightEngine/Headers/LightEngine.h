// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_LIGHT_ENGINE_SCENE_H
#define DVD_LIGHT_ENGINE_SCENE_H

#include "Scenes/Headers/Scene.h"

namespace Divide {

class Script;
class PointLightComponent;
class TransformComponent;

BEGIN_SCENE(LightEngine)
    explicit LightEngine(PlatformContext& context, Project& parent, const SceneEntry& entry);
    ~LightEngine() override;

    bool load() override;
    void postLoadMainThread() override;

   private:
    void loadLightAnimationScript();

   private:
    /// Static grid the ChaiScript animation moves around
    vector<TransformComponent*> _lightNodeTransforms;
    vector<PointLightComponent*> _lightNodeComponents;
    vector<float3> _lightHomePositions;
    std::unique_ptr<Script> _lightAnimationScript;
    /// ChaiScript provided by the scene's animation script; empty when the
    /// script is missing or broken
    std::function<void(D64)> _updateLightAnimation;
END_SCENE(LightEngine)

}  // namespace Divide

#endif //DVD_LIGHT_ENGINE_SCENE_H
