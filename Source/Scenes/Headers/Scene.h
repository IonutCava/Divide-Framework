/*
   Copyright (c) 2018-2026 DIVIDE-Studio
   Copyright (c) 2009-2026 Ionut Cava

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
#ifndef DVD_SCENE_H_
#define DVD_SCENE_H_

#include "CameraLookLock.h"
#include "SceneState.h"
#include "SelectionPickingCore.h"
#include "SimulationBaseline.h"

#include "Core/Resources/Headers/Resource.h"
#include "Core/Headers/PlatformContextComponent.h"
#include "Core/TemplateLibraries/Headers/SharedPtrFactory.h"
#include "Environment/Sky/Headers/CloudDrift.h"
#include "Environment/Sky/Headers/Sun.h"
#include "Graphs/Headers/SceneNodeFwd.h"
#include "Rendering/HeatHaze/Headers/HeatHaze.h"
#include "Utility/Headers/XMLParser.h"

#include <ctime>

namespace Divide {

class Camera;
struct Task;
struct NodeSaveLocation;

namespace Input {
    struct MouseMoveEvent;
    enum class InputDeviceType : U8;
}

class Sky;
class GUI;
class Light;
class Project;
class Object3D;
class LoadSave;
class ByteBuffer;
class IMPrimitive;
class ParticleData;
class ProjectManager;
class SceneGraphNode;
class ParticleEmitter;
struct ParticleEmitterSettings;
struct SceneGraphNodeDescriptor;
class PlatformContext;
class SceneShaderData;
class RenderPassManager;
class DirectionalLightComponent;
class EnvironmentProbeComponent;

struct LightingFrame;
struct SceneEntry;
struct InputParams;
struct ResourceDescriptorBase;

FWD_DECLARE_MANAGED_CLASS(Mesh);
FWD_DECLARE_MANAGED_CLASS(Player);
FWD_DECLARE_MANAGED_CLASS(LightPool);
FWD_DECLARE_MANAGED_CLASS(DecalPool);
FWD_DECLARE_MANAGED_CLASS(SceneGraph);
FWD_DECLARE_MANAGED_CLASS(SceneInput);
FWD_DECLARE_MANAGED_CLASS(SceneGUIElements);
FWD_DECLARE_MANAGED_CLASS(PhysicsPlayTools);
FWD_DECLARE_MANAGED_CLASS(SelectionPicker);
struct PickQuery;
FWD_DECLARE_MANAGED_CLASS(SceneEnvironmentProbePool);

namespace AI {
    FWD_DECLARE_MANAGED_CLASS(AIManager);
}

namespace GFX
{
    class CommandBuffer;
    struct MemoryBarrierCommand;
}

namespace Attorney {
    class SceneTestAccess;
    class SceneProjectManager;
    class SceneGraph;
    class SceneRenderPass;
    class SceneLoadSave;
    class SceneGUI;
    class SceneInput;
    class SceneEnvironmentProbeComponent;
}

struct Selections
{
    static constexpr U8 MAX_SELECTIONS = 254u;

    std::array<I64, MAX_SELECTIONS> _selections = create_array<MAX_SELECTIONS, I64>(-1);
    U8 _selectionCount = 0u;

    [[nodiscard]] bool contains(const I64 guid) const noexcept
    {
        const auto end = _selections.cbegin() + _selectionCount;
        return std::find(_selections.cbegin(), end, guid) != end;
    }

    /// Removes every entry for guid; the last entry fills each gap, so order is not kept
    void remove(const I64 guid) noexcept
    {
        for (size_t i = _selectionCount; i > 0u; --i)
        {
            if (_selections[i - 1u] == guid)
            {
                --_selectionCount;
                _selections[i - 1u] = _selections[_selectionCount];
                _selections[_selectionCount] = -1;
            }
        }
    }
};

struct DragSelectData
{
    int2 _startDragPos;
    int2 _endDragPos;
    bool _isDragging = false;
    bool _simulationPaused = false;
    /// The drag replaced the selection with nodes it found, rather than leaving locked nodes in place.
    bool _selectionApplied = false;
};

struct SceneEntry
{
    Str<256> _name{};
    bool _scriptEnabled{ false };
};

using SceneEntries = vector<SceneEntry>;
using PlayerList = std::array<Player_ptr, Config::MAX_LOCAL_PLAYER_COUNT>;

class Scene : public Resource, public PlatformContextComponent {
    friend class Attorney::SceneProjectManager;
    friend class Attorney::SceneGraph;
    friend class Attorney::SceneRenderPass;
    friend class Attorney::SceneLoadSave;
    friend class Attorney::SceneTestAccess;
    friend class Attorney::SceneGUI;
    friend class Attorney::SceneInput;
    friend class Attorney::SceneEnvironmentProbeComponent;

    public:
        static constexpr U32 SUN_LIGHT_TAG  = 0xFFF0F0;

        static I64 DEFAULT_SCENE_GUID;

        struct DayNightData
        {
            // Largest members first to minimise padding.
            SunClock _sunClock{};
            float3 _skyLightSunDirection = VECTOR3_ZERO; ///< Towards the sun, at the last sky light refresh
            FColour3 _skyLightSunColour = VECTOR3_ZERO; ///< Colour set on the sun light, at the last check
            Sky* _skyInstance = nullptr;
            DirectionalLightComponent* _sunLight = nullptr;
            std::optional<D64> _exactSecondsOfDay{}; ///< For the next update only
            std::optional<D64> _cloudSeconds{}; ///< Unset while the clouds follow the scene's own time
            CloudDrift _cloudDrift{};
            SimpleLocation _location = { 51.4545f, -2.5879f };
            F32 _speedFactor = 1.0f;
            F32 _timeAccumulatorHour = 0.0f;
            F32 _skyLightSunIntensity = 0.f; ///< Intensity set on the sun light, 0 when off, at the last check
            SimpleTime _time = { 13u, 30u };
            SimpleDate _date = { Config::DayNight::DEFAULT_SUN_DAY, Config::DayNight::DEFAULT_SUN_MONTH };
            bool _resetTime = true;
            bool _increaseWeatherScale = true;
        };

        /// Return the full path to the scene's location on disk. It's equivalent to GetSceneRootFolder(scene.parent()) + scene.name(). (e.g. ./Projects/Foo/Scenes/MyScene/ for project "Foo" and scene "MyScene")
        [[nodiscard]] static ResourcePath GetSceneFullPath( const Scene& scene );
        /// Project and scene names scope generated data under the supplied save or cache root.
        [[nodiscard]] static ResourcePath GetSceneDataPath( const Scene& scene, const ResourcePath& root );
        /// Return the full path to the location of Scenes folder in the project (e.g. ./Projects/Foo/Scenes/ for project "Foo")
        [[nodiscard]] static ResourcePath GetSceneRootFolder( const Project& project );
        /// Made from the project and scene names, so that two machines can tell whether they run the same scene
        [[nodiscard]] static U64 GetNetworkID( const Scene& scene );

    protected:
        static bool OnStartup(PlatformContext& context);
        static bool OnShutdown(PlatformContext& context);
        static string GetPlayerSGNName(PlayerIndex idx);

    public:

        explicit Scene(PlatformContext& context, Project& parent, const SceneEntry& entry);
        virtual ~Scene() override;

        /// Scene is rendering, so add intensive tasks here to save CPU cycles
        [[nodiscard]] bool idle();

        [[nodiscard]] inline Project& parent() noexcept { return _parent; }
        [[nodiscard]] inline const Project& parent() const noexcept { return _parent; }

        [[nodiscard]] bool setScreenFade( bool toBlack, D64 durationMS );
        /// The post effects of one player's view, or nullptr if this scene has no such player
        [[nodiscard]] ViewEffects* playerViewEffects( PlayerIndex idx ) noexcept;

#pragma region Logic Loop
        virtual void processInput(PlayerIndex idx, U64 gameDeltaTimeUS, U64 appDeltaTimeUS );
        virtual void processTasks( U64 gameDeltaTimeUS, U64 appDeltaTimeUS );
        virtual void processGUI(U64 gameDeltaTimeUS, U64 appDeltaTimeUS);
        /// The application has lost or gained focus
        virtual void onChangeFocus(bool hasFocus);
        virtual void updateSceneStateInternal(U64 deltaTimeUS);
        /// Once per player per present, paused or not, after look input and before that player's view is built. A camera
        /// that follows simulated state goes here, interpolated by GFXDevice::FrameInterpolationFactor(). The player pass
        /// is already idx. Use playerCamera(idx, true): playerCamera(idx) returns the scene's override camera while one is set.
        virtual void updatePlayerCamera(PlayerIndex idx);
        /// Update animations, network data, sounds, triggers etc.
        void updateSceneState( U64 deltaTimeUS, U32 gameTimeMS );
        virtual void collectRuntimeDecalDefinitions( vector<Str<64>>& ) const
        {
        }

#pragma endregion

#pragma region Task Management
        void registerTask(Task& taskItem, bool start = true, TaskPriority priority = TaskPriority::DONT_CARE);
        void clearTasks();
        void releaseMusic();
        void removeTask(const Task& task);
#pragma endregion

#pragma region Object Picking
        [[nodiscard]] const Selections& getCurrentSelection(const PlayerIndex index = 0) const;
        [[nodiscard]] bool              findSelection(PlayerIndex idx, bool clearOld, bool recursive);

        [[nodiscard]] bool resetSelection(PlayerIndex idx, const bool resetIfLocked);
        bool setSelected(PlayerIndex idx, const vector<SceneGraphNode*>& SGNs, bool recursive, vector<SceneGraphNode*>* committedOut = nullptr);

        void beginDragSelection(PlayerIndex idx, int2 mousePos);
        [[nodiscard]] bool physicsToolsAvailable() const;
        /// True while the player's physics play tool takes the mouse: with the cursor off the editor windows, or anywhere during a grab
        [[nodiscard]] bool physicsToolsOwnMouse(PlayerIndex idx) const;
        [[nodiscard]] bool physicsGrabActive(PlayerIndex idx) const;
        [[nodiscard]] bool physicsToolsCanSpawn() const;
        /// Returns true if the gesture left the player with a selection it made or confirmed.
        bool endDragSelection(PlayerIndex idx, bool applySelection);
        /// For a player that no longer has the mouse: its button releases won't arrive anymore
        void endMouseGestures(PlayerIndex idx);
        void pickDragRectangle(PlayerIndex idx, DragSelectData& data);
        /// Called only when a drag-select input gesture ends with a selection it made.
        virtual void onSelectionGestureComplete(PlayerIndex idx, bool simulationPaused);
#pragma endregion

#pragma region Entity Management
                      void            addMusic(MusicType type, const std::string_view name, const ResourcePath& srcFile);
        [[nodiscard]] SceneGraphNode* addSky(SceneGraphNode* parentNode, const XML::Node& pt, const Str<64>& nodeName = "");
        [[nodiscard]] SceneGraphNode* addInfPlane(SceneGraphNode* parentNode, const XML::Node& pt, const Str<64>& nodeName = "");
        [[nodiscard]] SceneGraphNode* addWater(SceneGraphNode* parentNode, const XML::Node& pt, const Str<64>& nodeName = "", U64 xmlLoadPath = 0u);
        [[nodiscard]] SceneGraphNode* addTerrain(SceneGraphNode* parentNode, const XML::Node& pt, const Str<64>& nodeName = "");
        [[nodiscard]] SceneGraphNode* addParticleEmitter(std::string_view name,
                                                         std::shared_ptr<ParticleData> data,
                                                         SceneGraphNode* parentNode,
                                                         const ParticleEmitterSettings* settings = nullptr,
                                                         const SceneGraphNodeDescriptor* nodeDescriptor = nullptr,
                                                         U64 xmlLoadPath = 0u);
        [[nodiscard]] SceneGraphNode* addParticleEmitter(std::string_view name,
                                                         const ParticleEmitterSettings& settings,
                                                         SceneGraphNode* parentNode,
                                                         const SceneGraphNodeDescriptor* nodeDescriptor = nullptr,
                                                         U64 xmlLoadPath = 0u);
        /// For the end of a frame or loading, never a scene update. xmlLoadPath must be unique in the scene: it names the node's resources
        [[nodiscard]] SceneGraphNode* addNodeFromXML(const XML::SceneNode& sceneNode, SceneGraphNode* parent, const XML::Node& nodeTree, U64 xmlLoadPath);
        /// Same rules, for a node and everything below it from SceneGraph::CaptureNode. Null if the node can't be created
        [[nodiscard]] SceneGraphNode* addCapturedNode(const XML::SceneNode& capturedNode, SceneGraphNode& parent, U64 xmlLoadPath);
#pragma endregion

#pragma region Time Of Day
        void initDayNightCycle(Sky& skyInstance, DirectionalLightComponent& sunLight) noexcept;
        void linkSkyAndSun();
        void unlinkSkyAndSun() noexcept;
        [[nodiscard]] DirectionalLightComponent* findSun() const; ///< Also finds a sun without a sky
        void setSun(DirectionalLightComponent* sun);
        void onSunRemoved(const SceneGraphNode& node) noexcept; ///< Does nothing for other nodes

                      /// Negative values should work
                      void setDayNightCycleTimeFactor(F32 factor) noexcept;
        [[nodiscard]] F32  getDayNightCycleTimeFactor() const noexcept;

                      void              setTimeOfDay(const SimpleTime& time) noexcept;
        [[nodiscard]] const SimpleTime& getTimeOfDay() const noexcept;
                      /// For a scene that drives the time itself, on every tick: replaces the next step of the day/night cycle
                      /// without a reset. Takes seconds after midnight of the sun date. They can have fractions and run past the
                      /// end of the day, which leaves that date alone. The sun's place depends on these two only.
                      void              setSecondsOfDay(D64 seconds) noexcept;
                      /// Puts the clouds where a steady wind and the scene's drift have taken them after this many seconds.
                      /// They stay there until the next call. Without a value they move on with the scene's own time.
                      void              setCloudClock(std::optional<D64> seconds) noexcept;

                      void              setSunDate(const SimpleDate& date) noexcept;
        [[nodiscard]] const SimpleDate& getSunDate() const noexcept;

                      void                  setGeographicLocation(const SimpleLocation& location) noexcept;
        [[nodiscard]] const SimpleLocation& getGeographicLocation() const noexcept;

        [[nodiscard]] float3  getSunPosition() const;
        [[nodiscard]] float3  getSunDirection() const;
        [[nodiscard]] SunInfo    getCurrentSunDetails() const noexcept;
        /// See Sun::HazeDarkness. Always 0 without a sky.
        [[nodiscard]] F32        getHazeDarkness() const noexcept;
        /// The sun light's intensity as the light pool resolves it: 0 without a sun, with the light off or after sunset
        [[nodiscard]] F32        sunIntensity() const noexcept;
        [[nodiscard]] Atmosphere getCurrentAtmosphere() const noexcept;
                      void       setCurrentAtmosphere(const Atmosphere& atmosphere) const noexcept;
#pragma endregion

#pragma region Player Camera
        [[nodiscard]] Camera* playerCamera(const bool skipOverride = false) const;
        [[nodiscard]] Camera* playerCamera(U8 index, const bool skipOverride = false) const;
        [[nodiscard]] Camera* displayCamera() const noexcept;
        [[nodiscard]] Camera* displayCamera( PlayerIndex index ) const noexcept;
        enum class CameraUnlockCursor : U8
        {
            RESTORE_LOOK_START,
            LEAVE_IN_PLACE
        };

        bool lockCameraToPlayerMouse(PlayerIndex index, bool lockState, CameraUnlockCursor unlockCursor = CameraUnlockCursor::RESTORE_LOOK_START) noexcept;
        void unlockAllCameraLook(CameraUnlockCursor unlockCursor = CameraUnlockCursor::LEAVE_IN_PLACE) noexcept;
        [[nodiscard]] const CameraLookLock& cameraLookLock() const noexcept { return _cameraLookLock; }
#pragma endregion

        void markWaterBodiesDirty() noexcept { _waterBodiesDirty = true; }

#pragma region Simulation Reset
        void beginSimulation();
        void requestSimulationReset() noexcept;
        /// Applied at frame start. A later beginSimulation() queues a restart
        void requestSimulationStop() noexcept;
        [[nodiscard]] bool                      simulationResetPending() const noexcept;
        [[nodiscard]] SimulationBaseline&       simulationBaseline() noexcept;
        [[nodiscard]] const SimulationBaseline& simulationBaseline() const noexcept;
        [[nodiscard]] U32                       simulationRun() const noexcept
        {
            return _simulationRun;
        }
        void rebaseSimulationDefault( const SceneGraphNode& node, U32 transformPartsMask );
        void rebaseSimulationDefault( const SceneGraphNode&  node,
                                      U32                    transformPartsMask,
                                      const TransformValues& values );
        /// Local values that keep the node's authored places under another parent, whatever the simulation did to either parent.
        /// False if there are none, for example because that parent has a scale of zero
        [[nodiscard]] bool tryReparentAuthoredTransform( const SceneGraphNode& node,
                                                         const SceneGraphNode& newParent,
                                                         AuthoredTransform&    authoredOut ) const;
        void onNodeReparented( SceneGraphNode& node, const AuthoredTransform& authored );
        /// The node's default local values, or its pending local values when no baseline holds them
        [[nodiscard]] TransformValues simulationDefaultTransform( const SceneGraphNode& node ) const;
        [[nodiscard]] AuthoredTransform authoredTransform( const SceneGraphNode& node ) const;
        void rebaseSimulationSceneDefault( SceneDefaultsField field );
#pragma endregion

        /// Contains all game related info for the scene (wind speed, visibility ranges, etc)
        PROPERTY_R(SceneState_uptr, state);
        PROPERTY_RW(bool, dayNightCycleEnabled, true);
        PROPERTY_R_IW(DayNightData, dayNightData);
        PROPERTY_R(SceneGraph_uptr, sceneGraph);
        PROPERTY_R(AI::AIManager_uptr, aiManager);
        PROPERTY_R(SceneGUIElements_uptr, GUI);
        [[nodiscard]] LightingFrame lightingFrame() const noexcept;
        PROPERTY_R(LightPool_uptr, lightPool);
        PROPERTY_R(DecalPool_uptr, decalPool);
        PROPERTY_R(vector<HeatHaze::Volume>, heatHazeVolumes);
        PROPERTY_R(SceneInput_uptr, input);
        PROPERTY_R(SceneEnvironmentProbePool_uptr, envProbePool);
        /// Play-mode grab, drag, poke and spawn tool (editor builds)
        PROPERTY_R(PhysicsPlayTools_uptr, physicsPlayTools);
        /// Point and rectangle selection queries with physics occlusion, shared by the editor and gameplay
        PROPERTY_R(SelectionPicker_uptr, selectionPicker);
        PROPERTY_R_IW(bool, loadComplete, false);
        PROPERTY_R_IW(U64, sceneRuntimeUS, 0ULL);
        PROPERTY_R(SceneEntry, entry);
        PROPERTY_R(U8, playerCount, 0u);

    protected:
        enum class TimerClass : U8
        {
            GAME_TIME = 0,
            APP_TIME,
            COUNT
        };

                      virtual void onSetActive();
                      virtual void onRemoveActive();
        [[nodiscard]] virtual bool frameStarted();
        [[nodiscard]] virtual bool frameEnded();

        virtual void onSimulationBegin();
        /// Runs before the engine's own reset steps, which win. False when the scene could not restore its state
        [[nodiscard]] virtual bool onSimulationReset();

        /// Returns the first available action ID
        [[nodiscard]] virtual U16 registerInputActions();

        void       onNodeAdd(SceneGraphNode* node, bool reparented);
        void       onNodeMoved(const SceneGraphNode& node);
        void       onNodeSpatialChange(const SceneGraphNode& node);
        void       onNodeRemoved( SceneGraphNode* node );
        void       onNodeDestroy(SceneGraphNode* node);
        /// Runs on the thread destroying the node, before its components and children are destroyed
        virtual void onNodeDestroyInternal(SceneGraphNode& node);
        /// parentLocation: where the parent's node file was saved. It names the parent the node was saved under, which differs
        /// from parent when the node moves up because the model no longer generates that parent. Returns the node, or null without one
        SceneGraphNode* loadAsset(const XML::SceneNode& sceneNode, SceneGraphNode* parent, const NodeSaveLocation& parentLocation, U64 xmlLoadPath);

        virtual void debugDraw(GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut );
        virtual void drawCustomUI( const Rect<I32>& targetViewport, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut );
        /// Return true if input was consumed
        [[nodiscard]] virtual bool mouseMoved(const Input::MouseMoveEvent& arg);

#pragma region Save Load
        [[nodiscard]] virtual bool save(ByteBuffer& outputBuffer) const;
        [[nodiscard]] virtual bool load(ByteBuffer& inputBuffer);
        [[nodiscard]] bool dropSavedTransformEdits(ByteBuffer& bufferInOut) const;

        /// Builds every scene XML file in memory. Reads live scene state, so call it on the main thread outside the
        /// scene update; XML::writeSnapshot() can then write the files on any thread.
        [[nodiscard]] virtual bool saveXML(const Str<256>& sceneName, XML::SaveSnapshot& snapshotOut) const;

        [[nodiscard]]         bool saveNodeToXML(const SceneGraphNode* node) const;
        [[nodiscard]] NodeLoadResult loadNodeFromXML( SceneGraphNode* node, bool rebaseDefault );
        [[nodiscard]] virtual bool loadXML();

        [[nodiscard]] virtual bool load();
        [[nodiscard]] virtual bool unload();
        [[nodiscard]] virtual bool postLoad();
        /// Gets called on the main thread before load() starts, on whichever thread load() then runs
        void prepareLoadMainThread();
        /// Gets called on the main thread when the scene finishes loading (e.g. used by the GUI system)
        virtual void postLoadMainThread();
#pragma endregion

#pragma region Player Management
        void findHoverTarget(PlayerIndex idx, int2 aimPos, bool recursive);
        /// Editor rules in the editor's edit mode, gameplay rules otherwise
        [[nodiscard]] PickQuery selectionQuery() const;
        void clearHoverTarget(PlayerIndex idx);

        void addPlayerInternal(bool queue);
        void removePlayerInternal(PlayerIndex idx);
        void onPlayerAdd(const Player_ptr& player);
        void onPlayerRemove(const Player_ptr& player);
        void currentPlayerPass( PlayerIndex idx);

        [[nodiscard]] U8          getSceneIndexForPlayer(PlayerIndex idx) const;
        [[nodiscard]] Player*     getPlayerForIndex(PlayerIndex idx) const; ///< nullptr if that player left
        [[nodiscard]] PlayerIndex getPlayerIndexForDevice(Input::InputDeviceType deviceType, U32 deviceIndex) const;
#pragma endregion

        void addGuiTimer( TimerClass intervalClass, U64 intervalUS, DELEGATE<void, U64/*elapsed time*/> cbk);
        void addTaskTimer( TimerClass intervalClass, U64 intervalUS, DELEGATE<void, U64/*elapsed time*/> cbk);

    private:
        struct TimerStruct
        {
            U64 _internalTimer{0u};
            U64 _internalTimerTotal{0u};
            const U64 _callbackIntervalUS{0u};
            const TimerClass _timerClass{TimerClass::GAME_TIME};
            DELEGATE<void, U64/*elapsed time US*/> _cbk;
        };

    private:
        void processInternalTimers( U64 appDeltaUS, U64 gameDeltaUS, vector<TimerStruct>& timers );
        /// Returns true if the camera was moved/rotated/etc
        bool updateCameraControls(PlayerIndex idx) const;
        void updateSelectionData(PlayerIndex idx, DragSelectData& data);
        void queueDirtyNodeEvent(const SceneGraphNode& node, U8 eventMask);
        void flushDirtySceneData();
        void resetWaterBodySlots();
        void rebuildWaterBodySlots();
        void removeWaterBodySlot(I64 guid);
        void upsertWaterBodySlot(const SceneGraphNode& node);
        [[nodiscard]] bool waterBodiesSettled(); ///< True once, when changed water has come to rest
        void flushVegetation();
        [[nodiscard]] bool checkCameraUnderwater(const Camera& camera) const noexcept;
        void               applySimulationReset();
        [[nodiscard]] ResourceDescriptor<Sky> makeSkyDescriptor( const SceneGraphNode& parentNode, const Str<64>& nodeName ) const;
        size_t             restoreSimulationTransforms();
        void               updateDayNight( U64 gameDeltaTimeUS );
        [[nodiscard]] bool authoredWorldTransform( const SceneGraphNode*                node,
                                                   TransformValues AuthoredTransform::* source,
                                                   TransformValues&                     worldOut ) const;

    protected:
        Project&         _parent;

        PlayerList _scenePlayers;

        std::atomic_uint _loadingTasks{0u};
        /// DEFAULT camera far plane captured by prepareLoadMainThread() for loader-thread use
        F32              _loadCameraFarPlane{ 0.f };
        XML::SceneNode   _xmlSceneGraphRootNode;
        IMPrimitive*     _linesPrimitive = nullptr;
        vector<size_t>   _selectionCallbackIndices;

        std::array<Selections,      Config::MAX_LOCAL_PLAYER_COUNT> _currentSelection;
        std::array<Selections,      Config::MAX_LOCAL_PLAYER_COUNT> _tempSelection;
        std::array<I64,             Config::MAX_LOCAL_PLAYER_COUNT> _currentHoverTarget;
        std::array<DragSelectData,  Config::MAX_LOCAL_PLAYER_COUNT> _dragSelectData;
        /// One bit per player slot that a queued add has claimed but the project manager has not filled yet
        U8 _reservedPlayerSlots = 0u;
        static_assert( Config::MAX_LOCAL_PLAYER_COUNT <= 8u, "_reservedPlayerSlots holds one bit per local player" );

    private:
        std::string _icon;

        SharedMutex          _tasksMutex;
        vector<Task*>        _tasks;
        vector<PickHit> _rectPickHits;
        vector<SceneGraphNode*> _rectPickNodes;
        SimulationBaseline      _simulationBaseline;

        vector<TimerStruct> _taskTimers;
        vector<TimerStruct> _guiTimers;

        struct DirtyNodeEvent
        {
            I64 _guid = -1;
            U8 _eventMask = 0u;
            U8 _dirtyMask = 0u;
        };

        Mutex _dirtyNodeEventLock;
        fixed_vector<DirtyNodeEvent, 512u, true> _dirtyNodeEvents;
        // Drain buffer for flushDirtySceneData. swap() on these vectors heap-allocates a
        // temporary the size of the container, because the inline buffer exceeds EASTL_MAX_STACK_USAGE.
        fixed_vector<DirtyNodeEvent, 512u, true> _dirtyNodeEventsPending;

        fixed_vector<U8, GLOBAL_WATER_BODIES_COUNT, true> _freeWaterBodySlots;
        fixed_vector<std::pair<I64, U8>, GLOBAL_WATER_BODIES_COUNT, true> _waterBodySlots;
        int2 _cameraLookCursorRestorePos{};
        U32 _cameraLookWindowID = 0u;
        CameraLookLock _cameraLookLock;
        std::array<WaterBodyData, GLOBAL_WATER_BODIES_COUNT> _lastWaterBodies{};
        U32 _waterSettleTicks = 0u; ///< Ticks until changed water counts as resting
        bool _waterBodiesDirty = true;
        bool _vegetationFinalizeDirty = true;
        bool                                                              _simulationResetPending  = false;
        bool                                                              _simulationBeginPending  = false;
        U32                                                               _simulationRun           = 0u;
};

namespace Attorney {
class SceneProjectManager
{
   private:
    static bool loadComplete(Scene* scene) noexcept
    {
        return scene->loadComplete();
    }

    static void onPlayerAdd(Scene* scene, const Player_ptr& player) {
        scene->onPlayerAdd(player);
    }

    static void onPlayerRemove(Scene* scene, const Player_ptr& player) {
        scene->onPlayerRemove(player);
    }

    static void currentPlayerPass(Scene* scene, const PlayerIndex idx) {
        scene->currentPlayerPass(idx);
    }

    static void debugDraw(Scene* scene, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut ) {
        scene->debugDraw(bufferInOut, memCmdInOut);
    }

    static void drawCustomUI(Scene* scene, const Rect<I32>& targetViewport, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut ) {
        scene->drawCustomUI(targetViewport, bufferInOut, memCmdInOut);
    }

    static bool frameStarted(Scene* scene) { 
        return scene->frameStarted();
    }

    static bool frameEnded(Scene* scene) {
        return scene->frameEnded();
    }

    static bool load(Scene* scene) {
        return scene->load();
    }

    static bool unload(Scene* scene) { 
        return scene->unload();
    }

    static void prepareLoadMainThread(Scene* scene) {
        scene->prepareLoadMainThread();
    }

    static void postLoadMainThread(Scene* scene) {
        scene->postLoadMainThread();
    }

    static void onSetActive(Scene* scene) {
        scene->onSetActive();
    }

    static void onRemoveActive(Scene* scene)
    {
        scene->onRemoveActive();
    }

    static bool onStartup(PlatformContext& context) {
        return Scene::OnStartup(context);
    }

    static bool onShutdown(PlatformContext& context) {
        return Scene::OnShutdown(context);
    }

    static SceneGUIElements* gui(Scene* scene) noexcept {
        return scene->_GUI.get();
    }

    static bool resetSelection(Scene* scene, const PlayerIndex idx, const bool resetIfLocked) {
        return scene->resetSelection(idx, resetIfLocked);
    }

    static bool setSelected(Scene* scene, const PlayerIndex idx, const vector<SceneGraphNode*>& sgns, const bool recursive, vector<SceneGraphNode*>* committedOut = nullptr) {
        return scene->setSelected(idx, sgns, recursive, committedOut);
    }

    static void clearHoverTarget(Scene* scene, const Input::MouseMoveEvent& arg);

    static SceneEnvironmentProbePool* getEnvProbes(Scene* scene) noexcept {
        return scene->_envProbePool.get();
    }

    [[nodiscard]] static PlayerList& getPlayers( Scene* scene) noexcept
    {
        return scene->_scenePlayers;
    }

    friend class Divide::Project;
    friend class Divide::ProjectManager;
};

class SceneRenderPass {
    static SceneEnvironmentProbePool* getEnvProbes(Scene* scene) noexcept
    {
        return scene->_envProbePool.get();
    }

    friend class Divide::RenderPass;
    friend class Divide::RenderPassManager;
};

class SceneEnvironmentProbeComponent
{
    static void registerProbe(Scene* scene, EnvironmentProbeComponent* probe);
    static void unregisterProbe(Scene* scene, const EnvironmentProbeComponent* const probe);

    friend class Divide::EnvironmentProbeComponent;
};

class SceneLoadSave {
    static bool save(const Scene* scene, ByteBuffer& outputBuffer) {
        return scene->save(outputBuffer);
    }

    static bool load(Scene* scene, ByteBuffer& inputBuffer) {
        return scene->load(inputBuffer);
    }

    static bool dropSavedTransformEdits(const Scene& scene, ByteBuffer& bufferInOut) {
        return scene.dropSavedTransformEdits(bufferInOut);
    }

    static bool saveNodeToXML(Scene* scene, const SceneGraphNode* node) {
        return scene->saveNodeToXML(node);
    }

    static NodeLoadResult loadNodeFromXML(Scene* scene, SceneGraphNode* node, const bool rebaseDefault) {
        return scene->loadNodeFromXML(node, rebaseDefault);
    }  
    
    static bool saveXML(const Scene* scene, const Str<256>& sceneName, XML::SaveSnapshot& snapshotOut) {
        return scene->saveXML(sceneName, snapshotOut);
    }

    friend class Divide::LoadSave;
};

class SceneGraph
{
    static void onNodeAdd(Scene* scene, SceneGraphNode* node, const bool reparented)
    {
        scene->onNodeAdd(node, reparented);
    }

    static void OnNodeRemoved( Scene* scene, SceneGraphNode* node )
    {
        scene->onNodeRemoved( node );
    }

    static void onNodeDestroy(Scene* scene, SceneGraphNode* node)
    {
        scene->onNodeDestroy(node);
    }

    static void onNodeMoved(Scene* scene, const SceneGraphNode& node)
    {
        scene->onNodeMoved(node);
    }

    static void onNodeSpatialChange(Scene* scene, const SceneGraphNode& node)
    {
        scene->onNodeSpatialChange(node);
    }

    static SceneEnvironmentProbePool* getEnvProbes(Scene* scene) noexcept
    {
        return scene->_envProbePool.get();
    } 
    
    static LightPool* getLightPool(Scene* scene) noexcept
    {
        return scene->lightPool().get();
    }

    static void addSceneGraphToLoad(Scene* scene, const XML::SceneNode&& rootNode)
    { 
        scene->_xmlSceneGraphRootNode = rootNode; 
    }

    friend class Divide::SceneGraph;
};

class SceneGUI {
    static SceneGUIElements* guiElements(Scene* scene) noexcept {
        return scene->_GUI.get();
    }

    friend class Divide::GUI;
};

class SceneInput {
    static bool mouseMoved(Scene* scene, const Input::MouseMoveEvent& arg) {
        return scene->mouseMoved(arg);
    }

    static void endMouseGestures(Scene* scene, const PlayerIndex idx) {
        scene->endMouseGestures(idx);
    }

    friend class Divide::SceneInput;
};

}  // namespace Attorney

#pragma region Scene Factory
namespace SceneList {
    template<typename T>
    using SharedPtrFactory = Divide::SharedPtrFactory<T>;
    using ScenePtrFactory = std::function<std::shared_ptr<Scene>(PlatformContext& context, Project& parent, const SceneEntry& name)>;
    using SceneFactoryMap = std::unordered_map<U64, ScenePtrFactory>;
    using SceneNameMap = std::unordered_map<U64, Str<256>>;

    void registerSceneFactory(const char* name, const ScenePtrFactory& factoryFunc);

    template<typename T>
    inline void registerScene(const char* name, const SharedPtrFactory<T>& scenePtr) {
        registerSceneFactory(name, scenePtr);
    }
}

#define STRUCT_NAME(M) CONCATENATE(M, RegisterStruct)
#define REGISTER_SCENE(SceneName)                                                    \
class SceneName;                                                                     \
static struct STRUCT_NAME(SceneName) {                                               \
  STRUCT_NAME(SceneName)()                                                           \
  {                                                                                  \
     SceneList::registerScene(#SceneName, SceneList::SharedPtrFactory<SceneName>()); \
  }                                                                                  \
} CONCATENATE(SceneName, RegisterVariable);
#define BEGIN_SCENE(SceneName)         \
REGISTER_SCENE(SceneName);             \
class SceneName final : public Scene { \
    public:
#define END_SCENE(SceneName) };
#pragma endregion

}  // namespace Divide

#endif //DVD_SCENE_H
