/*
   Copyright (c) 2018 DIVIDE-Studio
   Copyright (c) 2009 Ionut Cava

   This file is part of DIVIDE Framework.

   Permission is hereby granted, free of charge, to any person obtaining a copy
   of this software
   and associated documentation files (the "Software"), to deal in the Software
   without restriction,
   including without limitation the rights to use, copy, modify, merge, publish,
   distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so,
   subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED,
   INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
   PARTICULAR PURPOSE AND NONINFRINGEMENT.
   IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
   DAMAGES OR OTHER LIABILITY,
   WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
   IN CONNECTION WITH THE SOFTWARE
   OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

 */

#pragma once
#ifndef DVD_WAR_SCENE_H
#define DVD_WAR_SCENE_H

#include "Scenes/Headers/Scene.h"

namespace Divide {
class NPC;
class GUIMessageBox;
class RigidBodyComponent;
class SkinnedSubMesh;

namespace AI {
    class AITeam;
    class AIEntity;
    enum class WarSceneOrder : U8;
};

BEGIN_SCENE(WarScene)
    explicit WarScene(PlatformContext& context, Project& parent, const SceneEntry& entry);
    ~WarScene() override;

    bool load() override;
    bool unload() override;
    void postLoadMainThread() override;
    void updateSceneStateInternal(U64 deltaTimeUS) override;
    U16  registerInputActions() override;

    void registerPoint(U16 teamID, const string& unitName);
    void printMessage(U8 eventId, const string& unitName) const;
    void debugDraw( GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut ) override;
    void onSelectionGestureComplete(PlayerIndex idx, bool simulationPaused) override;
    void onNodeDestroyInternal(SceneGraphNode& node) override;

   private:
    void collectRuntimeDecalDefinitions( vector<Str<64>>& namesInOut ) const override;
    I64 _pendingSelectionMark{ -1 };
    void onSetActive() override;
    void startSimulation(I64 btnGUID);
    void toggleCamera(const InputParams& param);
    void toggleFlashlight( PlayerIndex idx );
    bool removeUnits();
    bool addUnits();
    bool resetUnits();
    void checkGameCompletion();
    void weaponCollision(const RigidBodyComponent& collider);
    AI::AIEntity* findAI(SceneGraphNode* node);
    bool initializeAI(bool continueOnErrors);
    bool deinitializeAI(bool continueOnErrors);

    void toggleTerrainMode();

   private:
    GUIMessageBox* _infoBox = nullptr;
    Handle<AudioDescriptor> _selectionSound{ INVALID_HANDLE<AudioDescriptor> };

   private:
    struct Flashlight
    {
        I64 _nodeGUID = -1;
        I64 _cameraGUID = -1; ///< The camera that already aims it
    };

   private:  // Game
    std::array<Flashlight, Config::MAX_LOCAL_PLAYER_COUNT> _flashlights;
    U32  _timeLimitMinutes;
    U32  _scoreLimit;
    U32  _runCount = 0;
    U64  _elapsedGameTime = 0;
    bool _sceneReady = false;
    bool _resetUnits = false;
    bool _terrainMode = false;
    U64 _lastNavMeshBuildTime = 0UL;
    /// Shared so the completion guard stays valid even if it outlives this scene object
    std::shared_ptr<std::atomic_bool> _navMeshBuildInProgress = std::make_shared<std::atomic_bool>(false);
    /// NPC's are the actual game entities
    vector<SceneGraphNode*> _armyNPCs[2];
    vector<AI::WarSceneOrder> _orders[2];
    IMPrimitive* _targetLines = nullptr;
    SceneGraphNode* _flag[2]{nullptr, nullptr};
    SceneGraphNode* _particleEmitter = nullptr;
    SceneGraphNode* _firstPersonWeapon = nullptr;
    /// Teams are factions for AIEntites so they can manage friend/foe situations
    AI::AITeam* _faction[2]{nullptr, nullptr};
END_SCENE(WarScene)

}  // namespace Divide

#endif //DVD_WAR_SCENE_H
