

#include "Headers/WarScene.h"
#include "Rendering/Decals/Headers/DecalPool.h"
#include "Headers/WarSceneAIProcessor.h"

#include "Scenes/Headers/SceneInput.h"

#include "GUI/Headers/GUIButton.h"
#include "GUI/Headers/GUIMessageBox.h"
#include "GUI/Headers/GUIText.h"
#include "GUI/Headers/SceneGUIElements.h"

#include "AI/Headers/AIManager.h"
#include "Geometry/Material/Headers/Material.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Time/Headers/ApplicationTimer.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Editor/Headers/Editor.h"

#include "Platform/Audio/Headers/AudioDescriptor.h"
#include "Platform/Audio/Headers/SFXDevice.h"
#include "Platform/File/Headers/FileManagement.h"

#include "Dynamics/Entities/Units/Headers/NPC.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "Rendering/Camera/Headers/CameraTrack.h"
#include "Dynamics/Entities/Units/Headers/Player.h"
#include "Managers/Headers/ProjectManager.h"
#include "Managers/Headers/RenderPassManager.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/GFXRTPool.h"
#include "Platform/Video/Headers/IMPrimitive.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"
#include "Rendering/Lighting/Headers/LightPool.h"

#include "Graphs/Headers/SceneGraph.h"

#include "ECS/Components/Headers/BoundsComponent.h"
#include "ECS/Components/Headers/RigidBodyComponent.h"
#include "ECS/Components/Headers/RenderingComponent.h"
#include "ECS/Components/Headers/SpotLightComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"
#include "ECS/Components/Headers/UnitComponent.h"

#include "Environment/Terrain/Headers/Terrain.h"
#include "Utility/Headers/Localization.h"

namespace Divide {

WarScene::WarScene(PlatformContext& context, Project& parent, const SceneEntry& entry)
   : Scene(context, parent, entry),
    _timeLimitMinutes(5),
    _scoreLimit(3)
{
    const size_t idx = parent.parent().addSelectionCallback([&](PlayerIndex /*idx*/, const vector<SceneGraphNode*>& node)
    {
        string selectionText;
        for (SceneGraphNode* it : node)
        {
            selectionText.append("\n");
            selectionText.append(it->name().c_str());
        }

        _GUI->modifyText("entityState", selectionText, true);
    });

    _selectionCallbackIndices.push_back(idx);
}

WarScene::~WarScene()
{
    if (_targetLines && !_context.gfx().destroyIMP(_targetLines) )
    {
        DebugBreak();
    }
}

void WarScene::toggleTerrainMode() {
    _terrainMode = !_terrainMode;
}

void WarScene::debugDraw(GFX::CommandBuffer& bufferInOut,
                         GFX::MemoryBarrierCommand& memCmdInOut )
{
    if (state()->renderState().isEnabledOption(SceneRenderState::RenderOptions::RENDER_CUSTOM_PRIMITIVES))
    {
        if (!_targetLines)
        {
            _targetLines = _context.gfx().newIMP("WarScene Target Lines");
            PipelineDescriptor pipelineDescriptor = {};
            pipelineDescriptor._shaderProgramHandle = _context.gfx().imShaders()->imOverlayShaderNoTexture();

            pipelineDescriptor._stateBlock = _context.gfx().getNoDepthTestBlock();
            _targetLines->setPipelineDescriptor(pipelineDescriptor);
        }
        else
        {
            _targetLines->getCommandBuffer(bufferInOut, memCmdInOut);
        }
    }
    else if (_targetLines)
    {
        if (!_context.gfx().destroyIMP(_targetLines))
        {
            DebugBreak();
        }
    }
    Scene::debugDraw(bufferInOut, memCmdInOut);
}

namespace {
    constexpr bool g_enableOldGameLogic = false;
    constexpr F32 PLAYER_EYE_HEIGHT = 1.82f;
    F32 phi = 0.0f;
    float3 initPos;
    bool initPosSet = false;

    void AimFlashlight( const SceneGraphNode& light, const Camera& camera )
    {
        TransformComponent* tComp = light.get<TransformComponent>();
        tComp->setPosition( camera.snapshot()._eye );
        tComp->setRotation( camera.snapshot()._orientation.inverse() ); // The camera holds world to view
    }
}

namespace{
    constexpr std::string_view SELECTION_MARKER = "greybox_checker";
    SceneGraphNode* g_terrain = nullptr;
}

void WarScene::collectRuntimeDecalDefinitions( vector<Str<64>>& namesInOut ) const
{
    if ( std::none_of( namesInOut.begin(), namesInOut.end(), []( const Str<64>& name )
         {
             return std::string_view{ name } == SELECTION_MARKER;
         } ) )
    {
        namesInOut.emplace_back( SELECTION_MARKER.data() );
    }
}

void WarScene::updateSceneStateInternal(const U64 deltaTimeUS) {
    PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

    if (!_sceneReady) {
        return;
    }

    if ( _pendingSelectionMark != -1 )
    {
        const SceneGraphNode* unit = sceneGraph()->findNodeByGUID( _pendingSelectionMark );
        _pendingSelectionMark = -1;
        if ( unit != nullptr )
        {
            Decals::Placement marker{};
            marker._definition = decalPool()->findDefinition( SELECTION_MARKER );
            marker._position   = unit->get<TransformComponent>()->getWorldPosition();
            marker._axisY      = WORLD_Z_NEG_AXIS;
            marker._axisZ      = WORLD_Y_AXIS;
            marker._size       = { 3.f, 3.f, 4.f };
            marker._tint       = { 0.15f, 1.f, 0.4f };
            marker._lifetimeMS = 1200.f;
            marker._fadeOutMS  = 500.f;
            const auto queued = decalPool()->spawnDecal( 1u, marker );
            DIVIDE_UNUSED( queued );
        }
    }

    if (_terrainMode) {
        if (g_terrain == nullptr) {
            auto objects = sceneGraph()->getNodesByType(SceneNodeType::TYPE_TERRAIN);
            if (!objects.empty())
            {
                g_terrain = objects.front();
            }
        } else {
            float3 camPos = playerCamera()->snapshot()._eye;
            if (g_terrain->get<BoundsComponent>()->getBoundingBox().containsPoint(camPos)) {
                const Terrain& ter = g_terrain->getNode<Terrain>();

                camPos -= g_terrain->get<TransformComponent>()->getWorldPosition();
                playerCamera()->setEye( ter.getVertFromGlobal( camPos.x, camPos.z, true )._position + float3( 0.0f, PLAYER_EYE_HEIGHT, 0.0f ) );
            }
        }
    }

    if constexpr(g_enableOldGameLogic) {
        if (_resetUnits) {
            resetUnits();
            _resetUnits = false;
        }

        SceneGraphNode* particles = _particleEmitter;
        const F32 radius = 200;

        if (particles) {
            phi += 0.001f;
            if (phi > 360.0f) {
                phi = 0.0f;
            }

            TransformComponent* tComp = particles->get<TransformComponent>();
            if (!initPosSet) {
                initPos.set(tComp->getWorldPosition());
                initPosSet = true;
            }

            tComp->setPosition(radius * std::cos(phi) + initPos.x,
                              (radius * 0.5f) * std::sin(phi) + initPos.y,
                               radius * std::sin(phi) + initPos.z);
            tComp->rotateY(phi);
        }

        if (!_aiManager->getNavMesh(_armyNPCs[0][0]->get<UnitComponent>()->getUnit<NPC>()->getAIEntity()->getAgentRadiusCategory())) {
            return;
        }

        float3 tempDestination;
        UColour4 redLine(255, 0, 0, 128);
        UColour4 blueLine(0, 0, 255, 128);
        vector<Line> paths;
        paths.reserve(_armyNPCs[0].size() + _armyNPCs[1].size());
        for (U8 i = 0; i < 2; ++i) {
            for (SceneGraphNode* node : _armyNPCs[i]) {
                AI::AIEntity* const character = node->get<UnitComponent>()->getUnit<NPC>()->getAIEntity();
                if (!node->IsActive()) {
                    continue;
                }
                tempDestination.set(character->getDestination());
                if (!tempDestination.isZeroLength()) {
                    paths.emplace_back(
                        character->getPosition(),
                        tempDestination,
                        i == 0 ? blueLine : redLine,
                        i == 0 ? blueLine / 2 : redLine / 2);
                }
            }
        }
        if (_targetLines) {
            _targetLines->fromLines(paths.data(), paths.size());
        }

        if (!_aiManager->updatePaused()) {
            _elapsedGameTime += deltaTimeUS;
            checkGameCompletion();
        }
    }
}

bool WarScene::load() {
    const bool loadState = Scene::load();
    setDayNightCycleTimeFactor(24);

    _sceneReady = true;
    if (loadState) {
        ResourceDescriptor<AudioDescriptor> selectionSound("agentSelection");
        selectionSound.assetName("beep.wav");
        selectionSound.assetLocation(Paths::g_soundsLocation);
        _selectionSound = CreateResource(selectionSound);

        return initializeAI(true);
    }
    return false;
}

void WarScene::onSelectionGestureComplete(const PlayerIndex idx, const bool simulationPaused)
{
    if ( simulationPaused )
    {
        return;
    }

    const Selections& selections = _currentSelection[idx];
    _pendingSelectionMark = selections._selectionCount > 0u ? selections._selections[0] : -1;
    if ( _selectionSound != INVALID_HANDLE<AudioDescriptor> )
    {
        for ( U8 i = 0u; i < selections._selectionCount; ++i )
        {
            SceneGraphNode* node = sceneGraph()->findNode( selections._selections[i] );
            if ( node != nullptr && findAI( node ) != nullptr )
            {
                _context.sfx().playSound( _selectionSound );
                return;
            }
        }
    }
}

bool WarScene::unload() {
    if (_selectionSound != INVALID_HANDLE<AudioDescriptor>) {
        DestroyResource(_selectionSound);
        _selectionSound = INVALID_HANDLE<AudioDescriptor>;
    }
    deinitializeAI(true);
    return Scene::unload();
}

U16 WarScene::registerInputActions() {
    U16 actionID = Scene::registerInputActions();

    //ToDo: Move these to per-scene XML file
    {
        PressReleaseActions::Entry actionEntry = {};
        actionEntry.releaseIDs().insert(actionID);
        DIVIDE_EXPECTED_CALL( _input->actionList().registerInputAction(actionID, [this](const InputParams& param) {toggleCamera(param); }) );

        _input->addKeyMapping(Input::KeyCode::KC_TAB, actionEntry);
        actionID++;
    }
    {
        PressReleaseActions::Entry actionEntry = {};
        DIVIDE_EXPECTED_CALL( _input->actionList().registerInputAction(actionID, [this](const InputParams& /*param*/) {registerPoint(0u, ""); }) );

        actionEntry.releaseIDs().insert(actionID);
        _input->addKeyMapping(Input::KeyCode::KC_1, actionEntry);
        actionID++;
    }
    {
        PressReleaseActions::Entry actionEntry = {};
        DIVIDE_EXPECTED_CALL( _input->actionList().registerInputAction(actionID, [this](const InputParams& /*param*/) {registerPoint(1u, ""); }));

        actionEntry.releaseIDs().insert(actionID);
        _input->addKeyMapping(Input::KeyCode::KC_2, actionEntry);
        actionID++;
    }
    {
        PressReleaseActions::Entry actionEntry = {};
        if (!_input->actionList().registerInputAction(actionID, [this](InputParams /*param*/) {
            /// TTT -> TTF -> TFF -> FFT -> FTT -> TFT -> TTT
            const bool dir   = _lightPool->lightTypeEnabled(LightType::DIRECTIONAL);
            const bool point = _lightPool->lightTypeEnabled(LightType::POINT);
            const bool spot  = _lightPool->lightTypeEnabled(LightType::SPOT);
            if (dir && point && spot) {
                _lightPool->toggleLightType(LightType::SPOT, false);
            } else if (dir && point && !spot) {
                _lightPool->toggleLightType(LightType::POINT, false);
            } else if (dir && !point && !spot) {
                _lightPool->toggleLightType(LightType::DIRECTIONAL, false);
                _lightPool->toggleLightType(LightType::SPOT, true);
            } else if (!dir && !point && spot) {
                _lightPool->toggleLightType(LightType::POINT, true);
            } else if (!dir && point && spot) {
                _lightPool->toggleLightType(LightType::DIRECTIONAL, true);
                _lightPool->toggleLightType(LightType::POINT, false);
            } else {
                _lightPool->toggleLightType(LightType::POINT, true);
            }
        }))
        {
            DIVIDE_UNEXPECTED_CALL();
        }
        actionEntry.releaseIDs().insert(actionID);
        _input->addKeyMapping(Input::KeyCode::KC_L, actionEntry);
        actionID++;
    }
    {
        PressReleaseActions::Entry actionEntry = {};
        DIVIDE_EXPECTED_CALL( _input->actionList().registerInputAction( actionID, [this]( const InputParams& param )
        {
            if constexpr ( Config::Build::ENABLE_EDITOR )
            {
                if ( _context.editor().inEditMode() )
                {
                    return;
                }
            }
            toggleFlashlight( getPlayerIndexForDevice( param._deviceType, param._deviceIndex ) );
        } ) );

        actionEntry.releaseIDs().insert( actionID );
        _input->addKeyMapping( Input::KeyCode::KC_F, actionEntry );
        _input->addJoystickMapping( Input::Joystick::JOYSTICK_1, Input::JoystickElementType::BUTTON_PRESS, 1u, actionEntry );
        actionID++;
    }

    return actionID;
}

void WarScene::toggleFlashlight( const PlayerIndex idx )
{
    Player* player = getPlayerForIndex( idx );
    if ( player == nullptr )
    {
        return;
    }

    Flashlight& flashlight = _flashlights[idx];
    SceneGraphNode* node = _sceneGraph->findNodeByGUID( flashlight._nodeGUID );
    if ( node == nullptr )
    {
        ResourceDescriptor<TransformNode> descriptor( Util::StringFormat( "Flashlight_{}", idx ) );

        SceneGraphNodeDescriptor lightNodeDescriptor;
        lightNodeDescriptor._serialize = false;
        lightNodeDescriptor._nodeHandle = FromHandle( CreateResource( descriptor ) );
        lightNodeDescriptor._name = descriptor.resourceName().c_str();
        lightNodeDescriptor._usageContext = NodeUsageContext::NODE_DYNAMIC;
        lightNodeDescriptor._componentMask = to_base( ComponentType::TRANSFORM ) |
                                             to_base( ComponentType::BOUNDS ) |
                                             to_base( ComponentType::NETWORKING ) |
                                             to_base( ComponentType::SPOT_LIGHT );

        // The player's node takes the light with it when the player leaves or the scene unloads
        node = player->getBoundNode()->addChildNode( lightNodeDescriptor );
        node->get<BoundsComponent>()->collisionsEnabled( false );
        SpotLightComponent* spotLight = node->get<SpotLightComponent>();
        spotLight->castsShadows( true );
        spotLight->Light::enabled( false ); // Toggled below
        spotLight->setDiffuseColour( DefaultColours::WHITE.rgb );
        flashlight._nodeGUID = node->getGUID();

        Camera* camera = player->camera();
        AimFlashlight( *node, *camera );
        // A player that is added again before the old one is gone gets the same camera
        if ( flashlight._cameraGUID != camera->getGUID() )
        {
            flashlight._cameraGUID = camera->getGUID();
            const U32 listenerID = camera->addUpdateListener( [this, idx]( const Camera& cam )
            {
                if ( const SceneGraphNode* light = _sceneGraph->findNodeByGUID( _flashlights[idx]._nodeGUID ) )
                {
                    AimFlashlight( *light, cam );
                }
            } );
            DIVIDE_UNUSED( listenerID );
        }
    }

    node->get<SpotLightComponent>()->toggleEnabled();
}

void WarScene::toggleCamera(const InputParams& param) {
    // None of this works with multiple players
    static bool tpsCameraActive = false;
    static bool flyCameraActive = true;
    static Camera* tpsCamera = nullptr;

    if (!tpsCamera) {
        tpsCamera = Camera::FindCamera(_ID("tpsCamera"));
    }

    const PlayerIndex idx = getPlayerIndexForDevice(param._deviceType, param._deviceIndex);
    if (_currentSelection[idx]._selectionCount > 0u) {
        SceneGraphNode* node = sceneGraph()->findNode(_currentSelection[idx]._selections[0]);
        if (node != nullptr) {
            if (flyCameraActive) {
                state()->playerState(idx).overrideCamera(tpsCamera);
                tpsCamera->setTarget(node->get<TransformComponent>(), float3(0.f, 0.75f, 1.f));
                flyCameraActive = false;
                tpsCameraActive = true;
                return;
            }
        }
    }
    if (tpsCameraActive) {
        state()->playerState(idx).overrideCamera(nullptr);
        tpsCameraActive = false;
        flyCameraActive = true;
    }
}

void WarScene::postLoadMainThread() {
    // The DEFAULT camera is shared with the main thread, so it is positioned here rather than in load()
    Camera::GetUtilityCamera(Camera::UtilityCamera::DEFAULT)->setEye(float3(43.13f, 147.09f, -4.41f));
    const quatf orientation = CameraOrientation(-90.0f /*yaw*/, 59.21f /*pitch*/, 0.0f /*roll*/);
    Camera::GetUtilityCamera(Camera::UtilityCamera::DEFAULT)->setOrientation(orientation);
    Camera::GetUtilityCamera(Camera::UtilityCamera::DEFAULT)->setHorizontalFoV(110);

    const vec2<U16> screenResolution = _context.gfx().renderTargetPool().getRenderTarget(RenderTargetNames::SCREEN)->getResolution();
    const Rect<U16> targetRenderViewport = { 0u, 0u, screenResolution.width, screenResolution.height };

    GUIButton* btn = _GUI->addButton("Simulate",
                                     LOCALE_TEXT("WAR_BTN_SIMULATE"),
                                     pixelPosition(targetRenderViewport.sizeX - 220, 60),
                                     pixelScale(100, 25));
    btn->setEventCallback(GUIButton::Event::MouseClick, [this](const I64 btnGUID) { startSimulation(btnGUID); });

    btn = _GUI->addButton("TerrainMode",
                          LOCALE_TEXT("WAR_BTN_TERRAIN_MODE"),
                          pixelPosition(targetRenderViewport.sizeX - 240, 90),
                          pixelScale(120, 25));
    btn->setEventCallback(GUIButton::Event::MouseClick,
        [this](I64 /*btnID*/) { toggleTerrainMode(); });

    const auto backDiagnostic = [](GUIText* label)
    {
        label->backgroundColour(UColour4(12, 16, 22, 210));
        label->backgroundPadding(2.f);
    };

    backDiagnostic(_GUI->addText("RenderBinCount",
                  pixelPosition(60, 83),
                  Font::DIVIDE_DEFAULT,
                  UColour4(255, 180, 180, 255),
                  Util::StringFormat(LOCALE_TEXT("WAR_HUD_RENDER_BIN_COUNT"), 0)));

    backDiagnostic(_GUI->addText("camPosition", pixelPosition(60, 103),
                  Font::DIVIDE_DEFAULT,
                  UColour4(180, 255, 180, 255),
                  Util::StringFormat(LOCALE_TEXT("WAR_HUD_CAMERA_POSITION"),
                  0.0f, 0.0f, 0.0f, 0.0f, 0.0f)));


    // Seed the full multiline labels before the first present. addText stores a single
    // line unless multiLine is set, so the first timer split would grow the vector
    // mid-frame. The timers rewrite these later.
    backDiagnostic(_GUI->addText("scoreDisplay",
                  pixelPosition(60, 123),  // Position
                  Font::DIVIDE_DEFAULT,  // Font
                  UColour4(180, 255, 180, 255),// Colour
                  Util::StringFormat(LOCALE_TEXT("WAR_HUD_SCORE_DISPLAY"),
                                     0, 0, _scoreLimit, 0, 0, 0, _timeLimitMinutes, 0, 0),
                  true));

    backDiagnostic(_GUI->addText("terrainInfoDisplay",
                  pixelPosition(60, 163),  // Position
                  Font::DIVIDE_DEFAULT,  // Font
                  UColour4(255, 180, 180, 255),// Colour
                  Util::StringFormat(LOCALE_TEXT("WAR_HUD_TERRAIN_INFO"),
                                     0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f),
                  true));

    backDiagnostic(_GUI->addText("entityState",
                  pixelPosition(60, 223),
                  Font::DIVIDE_DEFAULT,
                  UColour4(240, 244, 248, 255),
                  "",
                  true));

    _infoBox = _GUI->addMsgBox("infoBox", LOCALE_TEXT("WAR_INFOBOX_DEFAULT_TITLE"), LOCALE_TEXT("WAR_INFOBOX_DEFAULT_BODY"));

    // Add a first person camera
    {
        Camera* cam = Camera::CreateCamera("fpsCamera", Camera::Mode::FIRST_PERSON );
        cam->fromCamera(*Camera::GetUtilityCamera(Camera::UtilityCamera::DEFAULT));
        cam->speedFactor().move = 10.f;
        cam->speedFactor().turn = 10.f;
    }
    // Add a third person camera
    {
        Camera* cam = Camera::CreateCamera("tpsCamera", Camera::Mode::THIRD_PERSON );
        cam->fromCamera(*Camera::GetUtilityCamera(Camera::UtilityCamera::DEFAULT));
        cam->speedFactor().move = 0.02f;
        cam->speedFactor().turn = 0.01f;
    }

    addGuiTimer( TimerClass::APP_TIME,
                 Time::SecondsToMicroseconds( 0.25),
                 [this]( [[maybe_unused]] const U64 elapsedTimeUS )
                 {
                     const Camera* cam = playerCamera( _parent.parent().playerSlot( 0u ), true );
                     if ( cam == nullptr )
                     {
                         return;
                     }

                     float3 eyePos = cam->snapshot()._eye;
                     const float3 euler = CameraEuler( cam->snapshot()._orientation );
                     static Str<512> line;
     
                     Util::StringFormatTo(line, LOCALE_TEXT("WAR_HUD_RENDER_BIN_COUNT_UPDATED"),
                                         _context.kernel().renderPassManager()->getLastTotalBinSize(RenderStage::DISPLAY));
                     _GUI->modifyText("RenderBinCount", line.c_str(), false);
     
                     Util::StringFormatTo(line, LOCALE_TEXT("WAR_HUD_CAMERA_POSITION_PRECISE"),
                                                         eyePos.x, eyePos.y, eyePos.z, euler.pitch, euler.yaw);
                     _GUI->modifyText("camPosition", line.c_str(), false); 
         
                     static SceneGraphNode* terrain = nullptr;
                     if ( terrain == nullptr )
                     {
                         vector<SceneGraphNode*> terrains = _sceneGraph->getNodesByType( SceneNodeType::TYPE_TERRAIN );
                         if ( !terrains.empty() )
                         {
                             terrain = terrains.front();
                         }
                     }

                     if (terrain != nullptr)
                     {
                         const Terrain& ter = terrain->getNode<Terrain>();
                         CLAMP<F32>(eyePos.x,
                                     ter.getDimensions().width * 0.5f * -1.0f,
                                     ter.getDimensions().width * 0.5f);
                         CLAMP<F32>(eyePos.z,
                                     ter.getDimensions().height * 0.5f * -1.0f,
                                     ter.getDimensions().height * 0.5f);
                         const mat4<F32>& mat = terrain->get<TransformComponent>()->getWorldMatrix();
                         Terrain::Vert terVert = ter.getVertFromGlobal(eyePos.x, eyePos.z, true);
                         const float3 terPos = mat * terVert._position;
                         const float3& terNorm = terVert._normal;
                         const float3& terTan = terVert._tangent;
                         Util::StringFormatTo(line, LOCALE_TEXT("WAR_HUD_TERRAIN_INFO"),
                                                 terPos.x, terPos.y, terPos.z, 
                                                 terNorm.x, terNorm.y, terNorm.z,
                                                 terTan.x, terTan.y, terTan.z);
                         _GUI->modifyText("terrainInfoDisplay", line.c_str(), true);
                     }
                 });

    addGuiTimer( TimerClass::GAME_TIME,
                 Time::SecondsToMicroseconds( 1.0 ),
                 [this]( [[maybe_unused]] const U64 elapsedTimeUS )
                 {
                    Str<1024> selectionText;
                    const Selections& selections = _currentSelection[0];
                    for (U8 i = 0u; i < selections._selectionCount; ++i) {
                        SceneGraphNode* node = sceneGraph()->findNode(selections._selections[i]);
                        if (node != nullptr) {
                            AI::AIEntity* entity = findAI(node);
                            if (entity) {
                                selectionText.append("\n");
                                selectionText.append(entity->toString().c_str());
                            }
                        }
                    }
                    if (!selectionText.empty()) {
                        _GUI->modifyText("entityState", selectionText.c_str(), true);
                    }
                 });

    addGuiTimer( TimerClass::GAME_TIME,
                 Time::SecondsToMicroseconds( 5.0 ),
                 [this]( [[maybe_unused]] const U64 elapsedTimeUS )
                 {
                    U32 elapsedTimeMinutes = Time::MicrosecondsToSeconds<U32>(_elapsedGameTime) / 60 % 60;
                    U32 elapsedTimeSeconds = Time::MicrosecondsToSeconds<U32>(_elapsedGameTime) % 60;
                    U32 elapsedTimeMilliseconds = Time::MicrosecondsToMilliseconds<U32>(_elapsedGameTime) % 1000;


                    U32 limitTimeMinutes = _timeLimitMinutes;
                    U32 limitTimeSeconds = 0;
                    U32 limitTimeMilliseconds = 0;

                    static Str<256> line;
                    Util::StringFormatTo(line, LOCALE_TEXT("WAR_HUD_SCORE_DISPLAY"),
                                            AI::WarSceneAIProcessor::getScore(0),
                                            AI::WarSceneAIProcessor::getScore(1),
                                            _scoreLimit,
                                            elapsedTimeMinutes,
                                            elapsedTimeSeconds,
                                            elapsedTimeMilliseconds,
                                            limitTimeMinutes,
                                            limitTimeSeconds,
                                            limitTimeMilliseconds);
                    _GUI->modifyText("scoreDisplay", line.c_str(), true);
                 });

    Scene::postLoadMainThread();
}

void WarScene::onSetActive() {
    Scene::onSetActive();
    _pendingSelectionMark = -1;
    if (_selectionSound != INVALID_HANDLE<AudioDescriptor>) {
        _context.sfx().preloadSound(_selectionSound);
    }
}

void WarScene::weaponCollision(const RigidBodyComponent& collider) {
    Console::d_printfn(LOCALE_STR("WAR_LOG_WEAPON_TOUCHED"), collider.parentSGN()->name().c_str());
}

}
