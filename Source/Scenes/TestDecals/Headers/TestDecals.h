// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_TEST_DECALS_SCENE_H
#define DVD_TEST_DECALS_SCENE_H

#include "Scenes/Headers/Scene.h"
#include "Scripting/Headers/Script.h"

namespace Divide
{

class SceneGraphNode;
class SceneScriptBindings;

/// Greybox validation scene for clustered decals. The decals are DecalComponent nodes in the scene data: wall and floor
/// grids, overlapping priorities, an overlap stack past the per-cluster cap, a masked receiver, a decal outside the
/// default view and one that follows a moving box. A fixed-step script adds transient impacts.
BEGIN_SCENE(TestDecals)
    explicit TestDecals(PlatformContext& context, Project& parent, const SceneEntry& entry);
    ~TestDecals() override;

    bool load() override;
    void postLoadMainThread() override;

   protected:
    /// Runs on the fixed simulation step
    void updateSceneStateInternal(U64 deltaTimeUS) override;
    bool onSimulationReset() override;

   private:
    void onNodeDestroyInternal( SceneGraphNode& node ) override;
    [[nodiscard]] bool loadImpactScript();
    void tickImpacts();

    static constexpr U8 FIXED_STEPS_BEFORE_HOME = 2u;

    std::unique_ptr<SceneScriptBindings> _bindings;
    std::unique_ptr<Script> _impacts;
    Script::FunctionHandle _spawn{};
    I64 _probeOwner{ -1 };
    U32 _checkStep{ 0u };
    U32 _authoredCount{ 0u };
    SceneGraphNode* _movingBox{ nullptr };
    float3 _movingBoxHome{};
    D64 _movingBoxTimeS{ 0.0 };
    U8 _fixedStepsBeforeHome{ FIXED_STEPS_BEFORE_HOME };
END_SCENE(TestDecals)

}  // namespace Divide

#endif //DVD_TEST_DECALS_SCENE_H
