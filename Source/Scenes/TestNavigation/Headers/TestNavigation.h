// Copyright (c) 2026 DIVIDE-Studio
#pragma once
#ifndef DVD_TEST_NAVIGATION_SCENE_H_
#define DVD_TEST_NAVIGATION_SCENE_H_

#include "Scenes/Headers/Scene.h"

namespace Divide
{
class IMPrimitive;

/// Feature-test scene: bakes a navmesh from the heightfield terrain plus any explicit NAVIGATION obstacle nodes, plans a
/// route across the terrain and draws both the navmesh and the route. The bake runs on a worker thread; the scene only
/// polls an atomic status from its update, so the frame is never blocked.
BEGIN_SCENE(TestNavigation)
    explicit TestNavigation(PlatformContext& context, Project& parent, const SceneEntry& entry);
    ~TestNavigation() override;

    bool unload() override;
    void updateSceneStateInternal(U64 deltaTimeUS) override;
    void debugDraw(GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut) override;

    enum class BakeStatus : U8
    {
        IDLE = 0,
        RUNNING,
        SUCCEEDED,
        FAILED
    };

    /// Shared with the build callback so it stays valid if the scene is destroyed before the worker finishes
    struct BakeState
    {
        std::atomic<BakeStatus> _status{ BakeStatus::IDLE };
    };

   private:
    [[nodiscard]] bool terrainReady() const;
    void startBake();
    void onBakeSucceeded();
    void planRoute();

   private:
    std::shared_ptr<BakeState> _bakeState = std::make_shared<BakeState>();
    IMPrimitive* _pathLines = nullptr;
    vector<float3> _path;
    SceneGraphNode* _terrainNode = nullptr;
    U64 _nextPollUS = 0u;
    bool _sceneGraphReadyForBake = false;
    bool _bakeStarted = false;
    bool _routePlanned = false;
    bool _pathDirty = false;
END_SCENE(TestNavigation)

} //namespace Divide

#endif //DVD_TEST_NAVIGATION_SCENE_H_
