// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_LIGHT_ENGINE_SCENE_H
#define DVD_LIGHT_ENGINE_SCENE_H

#include "Scenes/Headers/Scene.h"

namespace Divide {

class Script;
class SceneScriptBindings;

BEGIN_SCENE(LightEngine)
    explicit LightEngine(PlatformContext& context, Project& parent, const SceneEntry& entry);
    ~LightEngine() override;

    bool load() override;
    void postLoadMainThread() override;

   protected:
    /// Runs on the fixed simulation step, so the animation speed does not depend on frame rate
    void updateSceneStateInternal(U64 deltaTimeUS) override;

   private:
    void loadLightAnimationScript();

   private:
    /// Declared before the script so it outlives the functions it registers there
    std::unique_ptr<SceneScriptBindings> _scriptBindings;
    std::unique_ptr<Script> _lightAnimationScript;
    /// ChaiScript provided by the scene's animation script; empty when the
    /// script is missing or broken
    std::function<void(D64)> _updateLightAnimation;
END_SCENE(LightEngine)

}  // namespace Divide

#endif //DVD_LIGHT_ENGINE_SCENE_H
