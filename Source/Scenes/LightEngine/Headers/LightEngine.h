// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_LIGHT_ENGINE_SCENE_H
#define DVD_LIGHT_ENGINE_SCENE_H

#include "Scenes/Headers/Scene.h"
#include "Scripting/Headers/Script.h"

namespace Divide {

class SceneScriptBindings;

BEGIN_SCENE(LightEngine)
    explicit LightEngine(PlatformContext& context, Project& parent, const SceneEntry& entry);
    ~LightEngine() override;

    bool load() override;
    void postLoadMainThread() override;

   protected:
    /// Runs on the fixed simulation step, so the animation speed does not depend on frame rate
    void updateSceneStateInternal(U64 deltaTimeUS) override;
    bool onSimulationReset() override;

   private:
    /// Returns true if the script ran without an error
    bool loadLightAnimationScript();
    void loadBindingCheck();
    void runBindingCheckStep();
    [[noreturn]] void failBindingCheck(std::string_view detail) const;

   private:
    /// Declared before the script so it outlives the functions it registers there
    std::unique_ptr<SceneScriptBindings> _scriptBindings;
    std::unique_ptr<Script> _lightAnimationScript;
    /// The script's animateLights function; re-resolved when the script reloads
    Script::NamedFunction _animateLights{};

    enum class BindingCheckStage : U8
    {
        OFF,
        CHECK_LIVE_NODES,
        WAIT_FOR_DESTROYED_NODE,
        DONE
    };

    /// Smoke runs only: checks the scene-node calls against this scene's real graph
    struct BindingCheck
    {
        string _failure;
        /// Declared before the script so it outlives the functions it registers there
        std::unique_ptr<SceneScriptBindings> _bindings;
        std::unique_ptr<Script> _script;
        I64 _destroyedNodeGUID{ -1 };
        U16 _stepsWaited{ 0u };
        BindingCheckStage _stage{ BindingCheckStage::OFF };
    } _bindingCheck;
END_SCENE(LightEngine)

}  // namespace Divide

#endif //DVD_LIGHT_ENGINE_SCENE_H
