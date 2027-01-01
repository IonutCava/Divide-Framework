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
#ifndef DVD_SCENE_MANAGER_H
#define DVD_SCENE_MANAGER_H

#include "Scenes/Headers/Scene.h"
#include "Scenes/Headers/ScenePool.h"
#include "Scenes/Headers/SceneLoadState.h"

#include "Core/Headers/FrameListener.h"
#include "Core/Headers/KernelComponent.h"
#include "Core/Math/BoundingVolumes/Headers/BoundingSphere.h"
#include "Rendering/RenderPass/Headers/RenderPassCuller.h"
#include "Rendering/Lighting/Headers/LightUploadState.h"
#include "Platform/Video/Textures/Headers/SamplerDescriptor.h"
#include "Platform/Input/Headers/InputAggregatorInterface.h"

namespace Divide
{

    class LoadSave
    {
        public:
        static bool loadScene( Scene* activeScene );
        // Reads live scene state, so call it on the main thread outside the scene update.
        [[nodiscard]] static bool snapshotSceneXML( const Scene* activeScene, const Str<256>& sceneName, XML::SaveSnapshot& snapshotOut );
        // Reads live scene state, so call it on the main thread outside the scene update. Leaves dataOut empty when
        // the scene has saving disabled.
        [[nodiscard]] static bool serializeSceneCache( Scene* activeScene, ByteBuffer& dataOut );
        // File I/O only; safe on any thread.
        [[nodiscard]] static bool writeSceneCache( const ResourcePath& path, ByteBuffer& data );
        /// Advances the autosave timer by one frame and returns whether an autosave is due. Never due if the scene does
        /// not save its state
        [[nodiscard]] static bool AutoSaveDue( U64& timerUSInOut, U64 deltaTimeUS, bool savesState ) noexcept;
        /// Puts a copy of the backup in the place of a current save that can't be read
        [[nodiscard]] static bool restoreBackupSave( const ResourcePath& path );
        /// The editor's own moves only: the rest of the save and its backup stays as it is
        static void dropTransformEdits( const Scene& scene );

        static bool saveNodeToXML( Scene* activeScene, const SceneGraphNode* node );
        static NodeLoadResult loadNodeFromXML( Scene* activeScene, SceneGraphNode* node, bool rebaseDefault );
    };

    enum class RenderStage : U8;
    namespace Attorney
    {
        class ProjectScenePool;
        class ProjectManagerProject;

        class ProjectManagerScene;
        class ProjectManagerEditor;
        class ProjectManagerTestAccess;
        class ProjectManagerKernel;
        class ProjectManagerRenderPass;
        class ProjectManagerSSRAccessor;
        class ProjectManagerCameraAccessor;
    };

    namespace AI
    {
        namespace Navigation
        {
            FWD_DECLARE_MANAGED_CLASS( DivideRecast );
        };
    };

    namespace Time
    {
        class ProfileTimer;
    };

    namespace GFX
    {
        struct MemoryBarrierCommand;
    };

    class Editor;
    class Texture;
    class ShadowMap;
    class UnitComponent;
    class RenderPassExecutor;
    class ShaderComputeQueue;
    class SSRPreRenderOperator;
    class DirectionalLightSystem;
    class ContentExplorerWindow;
    class SolutionExplorerWindow;
    class GUIConsoleCommandParser;

    struct CameraSnapshot;
    struct SizeChangeParams;

    FWD_DECLARE_MANAGED_CLASS( Player );

    [[nodiscard]] bool operator==(const SceneEntry& lhs, const SceneEntry& rhs) noexcept;

    struct ProjectID
    {
        U64 _guid{ 0u };
        Str<256> _name{ "" };
    };

    using ProjectIDs = vector<ProjectID>;

    struct SwitchSceneTarget
    {
        SceneEntry _targetScene = {};
        bool _unloadPreviousScene = true;
        bool _loadInSeparateThread = true;
        bool _deferToStartOfFrame = true;
        bool _createIfNotExist = false;
    };

    struct ProjectStartupSceneConfig
    {
        string startupScene{ Config::DEFAULT_SCENE_NAME };
    };

    struct SwitchProjectTarget
    {
        ProjectID _targetProject = {};
    };

    [[nodiscard]] inline bool IsSet( const SwitchSceneTarget& target ) noexcept
    {
        return !target._targetScene._name.empty();
    }

    [[nodiscard]] inline bool IsSet( const SwitchProjectTarget& target ) noexcept
    {
        return !target._targetProject._name.empty();
    }


    class Project
    {
        friend class Attorney::ProjectScenePool;
        friend class Attorney::ProjectManagerProject;
        friend class Attorney::ProjectManagerTestAccess;

      public:
         [[nodiscard]] static bool CreateNewProject( const ProjectID& projectID );
         [[nodiscard]] static bool CreateNewScene( const SceneEntry& scene, const ProjectID& projectID );
         /// A name for the files of a new scene that works on every platform
         [[nodiscard]] static bool IsValidSceneName( std::string_view name );

      public:

        explicit Project( ProjectManager& parentMgr, const ProjectID& name );
        ~Project();

        [[nodiscard]] Scene* getActiveScene() const noexcept;

        void setActiveScene(  Scene* scene );
        [[nodiscard]] bool switchScene( const SwitchSceneTarget& scene );

        enum class SceneLoadPoll : U8
        {
            IDLE = 0u,
            RUNNING,
            ACTIVATED,
            FAILED
        };

        /// A background scene load is running, or it finished and the main thread has not applied it yet.
        [[nodiscard]] bool sceneLoadInFlight() const noexcept { return _sceneLoad.inFlight(); }
        /// Another scene is about to open or still loading, so edits of the active scene would be lost
        [[nodiscard]] bool sceneSwitchPending() const noexcept { return IsSet( _sceneSwitchTarget ) || _sceneLoad.inFlight(); }
        /// Main thread. Applies a finished background load (unload previous, post-load, activate) and reports what happened.
        [[nodiscard]] SceneLoadPoll pollSceneLoad();
        /// Asks a queued load that has not started yet to give up (shutdown while loading).
        void cancelSceneLoad() noexcept { _sceneLoad.requestCancel(); }
        /// Main thread. Cancels a pending load, waits for a running one to finish and applies its result. Must run before this project is destroyed.
        void drainSceneLoad();

        [[nodiscard]] inline const SceneEntries& getSceneEntries() const noexcept { return _sceneEntries; }
        /// Lists the scenes on disk again, with the script setting of the project
        void readSceneEntries();
        /// Looks at what is on disk now and ignores case
        [[nodiscard]] bool isSceneNameTaken( std::string_view name ) const;
        [[nodiscard]] inline const ProjectStartupSceneConfig& startupSceneConfig() const noexcept { return _startupSceneConfig; }

        [[nodiscard]] inline ProjectManager& parent() noexcept { return _parentManager; }

        PROPERTY_R_IW( ProjectID, id );

        PROPERTY_R(ScenePool, scenePool);

        /// Trades some frame rate for newer input on screen: `<lowLatency>true</lowLatency>` in the project's config.xml.
        PROPERTY_R_IW( bool, lowLatency, false );

      protected:
        [[nodiscard]] bool switchSceneInternal();
        [[nodiscard]] Scene* loadScene( const SceneEntry& sceneEntry );
        [[nodiscard]] bool   unloadScene( Scene* scene );

        void idle();
        bool onFrameStart();
        bool onFrameEnd();

      private:
        struct PendingSceneLoad
        {
            Scene* _scene = nullptr;
            Scene* _previousScene = nullptr;
            bool _unloadPrevious = false;
        };

        void runSceneLoad() noexcept;
        [[nodiscard]] bool completeSceneLoad();
        /// The part of setActiveScene that brings back the scene's saved state
        void startActiveScene( Scene& scene );

        SwitchSceneTarget _sceneSwitchTarget{};
        SceneLoadState _sceneLoad;
        PendingSceneLoad _pendingSceneLoad{};
        ProjectManager& _parentManager;

        vector<SceneEntry> _sceneEntries;
        ProjectStartupSceneConfig _startupSceneConfig;
    };

    FWD_DECLARE_MANAGED_CLASS( Project );
    
    class ProjectManager final : public FrameListener,
        public Input::InputAggregatorInterface,
        public KernelComponent
    {

        friend class Attorney::ProjectScenePool;
        friend class Attorney::ProjectManagerProject;

        friend class Attorney::ProjectManagerScene;
        friend class Attorney::ProjectManagerEditor;
        friend class Attorney::ProjectManagerTestAccess;
        friend class Attorney::ProjectManagerKernel;
        friend class Attorney::ProjectManagerRenderPass;
        friend class Attorney::ProjectManagerSSRAccessor;
        friend class Attorney::ProjectManagerCameraAccessor;

      public:
        static bool OnStartup( PlatformContext& context );
        static bool OnShutdown( PlatformContext& context );

        explicit ProjectManager( Kernel& parentKernel );
        ~ProjectManager() override;

        void idle();

        void destroy();

        [[nodiscard]] ErrorCode loadProject( const ProjectID& targetProject, bool deferToStartOfFrame );

        // returns selection callback id
        size_t addSelectionCallback( const DELEGATE<void, U8, const vector<SceneGraphNode*>&>& selectionCallback );

        bool removeSelectionCallback( const size_t idx );

        [[nodiscard]] bool resetSelection( PlayerIndex idx, const bool resetIfLocked );
        void setSelected( PlayerIndex idx, const vector<SceneGraphNode*>& SGNs, bool recursive );
        void               onSelectionPruned( Scene& scene, PlayerIndex idx );
        void cullSceneGraph( const NodeCullParams& cullParams, const U16 cullFlags, VisibleNodeList<>& nodesOut );
        /// Searches the scenegraph for the specified nodeGUID and, if found, adds it (and its children) to nodesOut, followed by the sky if requested
        void findNode( const float3& cameraEye,
                       I64 nodeGUID,
                       SceneGraphNode* detachedRoot,
                       bool includeSky,
                       VisibleNodeList<>& nodesOut );
        /// init default culling values like max cull distance and other scene related states
        void initDefaultCullValues( RenderStage stage, NodeCullParams& cullParamsInOut ) noexcept;
        void getSortedReflectiveNodes( const Camera* camera, bool inView, VisibleNodeList<>& nodesOut ) const;
        void getSortedRefractiveNodes( const Camera* camera, bool inView, VisibleNodeList<>& nodesOut ) const;

        const VisibleNodeList<>& getRenderedNodeList() const noexcept;

        void onChangeFocus( bool hasFocus );

        [[nodiscard]] bool loadComplete() const noexcept;
        /// A scene of the active project is loading on a loader thread (or its result waits for the main thread).
        [[nodiscard]] bool sceneLoadInFlight() const noexcept;
        /// Update animations, network data, sounds, triggers etc.
        void updateSceneState( U64 deltaGameTimeUS, U64 deltaAppTimeUS );
        /// Gives shaders the game time at the frame about to be rendered. Call once per frame after the simulation
        /// ticks, with the frame's interpolation factor and the fixed tick duration.
        void updateRenderTime( D64 interpolation, U64 tickDurationUS, bool gameTimeFrozen );
        /// Advances camera track playbacks after the scene update, so look-at node targets are current.
        /// Only the first player's camera drives depth of field; other players' depth-of-field tracks are ignored.
        void updateCameraAnimations( U64 deltaSimTimeUS, U64 deltaAppTimeUS, bool simulationPaused );

        void onResolutionChange( const SizeChangeParams& params );

        [[nodiscard]] U8 playerPass() const noexcept
        {
            return _currentPlayerPass;
        }

        /// msgCallback runs on the thread that writes the files, finishCallback on the main thread
        [[nodiscard]] bool saveActiveScene( bool toCache, bool deferred, const DELEGATE<void, std::string_view>& msgCallback = {}, const DELEGATE<void, bool>& finishCallback = {} );
        /// Writes the open scene with its unsaved edits as a new scene of the project. The open scene stays open and unsaved
        [[nodiscard]] bool saveActiveSceneCopy( const SceneEntry& copy, const DELEGATE<void, std::string_view>& msgCallback = {}, const DELEGATE<void, bool>& finishCallback = {} );

        /// The save cache belongs to game mode: it is off while the editor runs or when this launch resolved editor startup to open
        [[nodiscard]] bool sceneSaveCacheEnabled() const;
        void dropSavedTransformEdits( const Scene& scene );

        [[nodiscard]] AI::Navigation::DivideRecast* recast() const noexcept
        {
            return _recast.get();
        }

        [[nodiscard]] SceneEnvironmentProbePool* getEnvProbes() const noexcept;

        [[nodiscard]] U8 activePlayerCount() const noexcept;
        /// The slot of the player shown in this view. Views have no gaps, but slots do once a player leaves
        [[nodiscard]] PlayerIndex playerSlot( U8 view ) const noexcept;

        public:  /// Input
         [[nodiscard]] bool onKeyInternal(Input::KeyEvent& argInOut) override;
         [[nodiscard]] bool onMouseMovedInternal(Input::MouseMoveEvent& argInOut) override;
         [[nodiscard]] bool onMouseButtonInternal(Input::MouseButtonEvent& argInOut) override;
         [[nodiscard]] bool onJoystickButtonInternal(Input::JoystickEvent& argInOut) override;
         [[nodiscard]] bool onJoystickAxisMovedInternal(Input::JoystickEvent& argInOut) override;
         [[nodiscard]] bool onJoystickPovMovedInternal(Input::JoystickEvent& argInOut) override;
         [[nodiscard]] bool onJoystickBallMovedInternal(Input::JoystickEvent& argInOut) override;
         [[nodiscard]] bool onJoystickRemapInternal(Input::JoystickEvent& argInOut) override;
         [[nodiscard]] bool onTextInputInternal(Input::TextInputEvent& argInOut) override;
         [[nodiscard]] bool onTextEditInternal(Input::TextEditEvent& argInOut) override;
         [[nodiscard]] bool onDeviceAddOrRemoveInternal(Input::InputEvent& argInOut) override;

        /// Called if a mouse move event was captured by a different system (editor, gui, etc).
        /// Used to cancel scene specific mouse move tracking
        void mouseMovedExternally( const Input::MouseMoveEvent& arg );

        PROPERTY_R_IW(ProjectIDs, availableProjects);

        [[nodiscard]] const PlatformContext& platformContext() const noexcept;
        [[nodiscard]]       PlatformContext& platformContext()       noexcept;

    protected:
        bool networkUpdate( U64 frameCount );

    protected:
        ProjectIDs& init( );
        void initPostLoadState( bool openEditor ) noexcept;

        void addPlayerInternal( Scene* parentScene, SceneGraphNode* playerNode, PlayerIndex slot );
        void removePlayerInternal( Scene* parentScene, SceneGraphNode* playerNode );

        /// The scene picks the slot, so queued adds and the gaps removed players leave cannot hand two nodes the same one
        void addPlayer( Scene* parentScene, SceneGraphNode* playerNode, PlayerIndex slot, bool queue );
        /// A deactivated scene's queued adds would land in slots its next activation hands out again
        void dropQueuedPlayerAdds( const Scene* parentScene );
        void removePlayer( Scene* parentScene, SceneGraphNode* playerNode, bool queue );

        [[nodiscard]] bool resetSelection( Scene* scene, PlayerIndex idx, bool resetIfLocked );

        void waitForSaveTask();
        /// Queued by the autosave timer and by every save to the scene files. Stays queued while another save still writes
        void saveQueuedSceneState();

    protected:
        [[nodiscard]] bool frameStarted( const FrameEvent& evt ) override;
        [[nodiscard]] bool frameEnded( const FrameEvent& evt ) override;

        void drawCustomUI( const Rect<I32>& targetViewport, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut );
        void postRender( GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut );
        void debugDraw( GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut );
        [[nodiscard]] LightDataBinding prepareLightData( RenderStagePass stagePass, const CameraSnapshot& cameraSnapshot, GFX::MemoryBarrierCommand& memCmdInOut );
        [[nodiscard]] Camera* playerCamera( bool skipOverride = false ) const noexcept;
        [[nodiscard]] Camera* playerCamera( PlayerIndex idx, bool skipOverride = false ) const noexcept;
        [[nodiscard]] I64 playerNodeGUID( PlayerIndex idx ) const noexcept; ///< -1 for an empty slot
        void editorPreviewNode( const I64 editorPreviewNode ) noexcept;
        [[nodiscard]] Camera* displayCamera( PlayerIndex idx ) const noexcept;
        void currentPlayerPass( PlayerIndex idx );
        void refreshPlayerPass() noexcept; ///< The updates before the next view must not use a player who left
        bool saveNode( const SceneGraphNode* targetNode );
        NodeLoadResult loadNode( SceneGraphNode* targetNode, bool rebaseDefault );
        std::pair<Handle<Texture>, SamplerDescriptor> getSkyTexture() const;
        /// With asyncSceneLoad the startup scene loads on a loader thread: the caller keeps the main thread
        /// presenting and applies the result with pollSceneLoad(). Otherwise the load finishes before this returns.
        [[nodiscard]] ErrorCode loadProjectInternal( const ProjectID& project, const std::optional<std::string>& startupScene = std::nullopt, bool asyncSceneLoad = false );
        [[nodiscard]] Project::SceneLoadPoll pollSceneLoad();
        void cancelSceneLoad() noexcept;

    private:
        /// Null while the startup scene is still loading or no project is active. Event listeners reachable from the SDL pump must use this.
        [[nodiscard]] Scene* activeSceneOrNull() const noexcept;
        void startSaveTask( TaskPriority priority, DELEGATE<bool>&& write, const DELEGATE<void, bool>& finishCallback );

    private:
        bool _init = false;

        Task* _saveTask = nullptr;
        PlayerIndex _currentPlayerPass = 0u;
        U64 _elapsedAppTime = 0ULL;
        U32 _elapsedAppTimeMS = 0u;
        U64 _elapsedGameTime = 0ULL;
        U32 _elapsedGameTimeMS = 0u;
        U64 _saveTimer = 0ULL;

        std::array<Time::ProfileTimer*, to_base( RenderStage::COUNT )> _sceneGraphCullTimers;

        bool _playerQueueDirty = false;
        bool _autoSaveQueued = false;
        bool _openEditorAtStartup = false;
        struct QueuedPlayerAdd
        {
            Scene* _scene = nullptr;
            SceneGraphNode* _node = nullptr;
            PlayerIndex _slot = 0u;
        };
        eastl::queue<QueuedPlayerAdd>  _playerAddQueue;
        eastl::queue<std::pair<Scene*, SceneGraphNode*>>  _playerRemoveQueue;
        AI::Navigation::DivideRecast_uptr _recast;

        SwitchProjectTarget _projectSwitchTarget{};

        vector<std::pair<size_t, DELEGATE<void, U8 /*player index*/, const vector<SceneGraphNode*>& /*nodes*/>> > _selectionChangeCallbacks;
        vector<SceneGraphNode*> _committedSelection;
        VisibleNodeList<> _recentlyRenderedNodes;

        // Destroyed first: unloading its scenes uses the members above
        PROPERTY_R(Project_uptr, activeProject, nullptr);
    };

    namespace Attorney
    {
        class ProjectScenePool
        {
            static bool unloadScene( Divide::Project& project, Scene* scene )
            {
                return project.unloadScene( scene );
            }

            friend class Divide::ScenePool;
        };

        class ProjectManagerProject
        {
            static void waitForSaveTask( Divide::ProjectManager& mgr )
            {
                mgr.waitForSaveTask();
            }

            static void idle( const Divide::Project_uptr& project )
            {
                project->idle();
            }

            [[nodiscard]] static bool onFrameStart( Divide::Project& project )
            {
                return project.onFrameStart();
            }
            
            [[nodiscard]] static bool onFrameEnd( Divide::Project& project )
            {
                return project.onFrameEnd();
            }

            friend class Divide::Project;
            friend class Divide::ProjectManager;
        };

        class ProjectManagerScene
        {
            static void addPlayer( Divide::ProjectManager& manager, Scene* parentScene, SceneGraphNode* playerNode, const PlayerIndex slot, const bool queue )
            {
                manager.addPlayer( parentScene, playerNode, slot, queue );
            }

            static void dropQueuedPlayerAdds( Divide::ProjectManager& manager, const Scene* parentScene )
            {
                manager.dropQueuedPlayerAdds( parentScene );
            }

            static void removePlayer( Divide::ProjectManager& manager, Scene* parentScene, SceneGraphNode* playerNode, const bool queue )
            {
                manager.removePlayer( parentScene, playerNode, queue );
            }

            static void clearSelection( Divide::ProjectManager& manager, Scene* scene, const PlayerIndex idx )
            {
                DIVIDE_EXPECTED_CALL( manager.resetSelection( scene, idx, true ) );
            }

            friend class Divide::Scene;
        };

        class ProjectManagerKernel
        {
            static ProjectIDs& init( Divide::ProjectManager* manager)
            {
                return manager->init();
            }

            static void initPostLoadState( Divide::ProjectManager* manager, const bool openEditor ) noexcept
            {
                manager->initPostLoadState( openEditor );
            }

            static void SetOpenEditorAtStartup( Divide::ProjectManager* manager, const bool openEditor ) noexcept
            {
                manager->_openEditorAtStartup = openEditor;
            }

            static ErrorCode loadStartupProject( Divide::ProjectManager* manager, const ProjectID& project, const std::optional<std::string>& scene )
            {
                return manager->loadProjectInternal( project, scene, true );
            }

            [[nodiscard]] static Project::SceneLoadPoll pollSceneLoad( Divide::ProjectManager* manager )
            {
                return manager->pollSceneLoad();
            }

            static void cancelSceneLoad( Divide::ProjectManager* manager ) noexcept
            {
                manager->cancelSceneLoad();
            }

            static void currentPlayerPass( Divide::ProjectManager* manager, const PlayerIndex idx )
            {
                manager->currentPlayerPass( idx );
            }

            [[nodiscard]] static Camera* displayCamera( const Divide::ProjectManager* manager, const PlayerIndex idx ) noexcept
            {
                return manager->displayCamera( idx );
            }

            static bool networkUpdate( Divide::ProjectManager* manager, const U64 frameCount )
            {
                return manager->networkUpdate( frameCount );
            }

            friend class Divide::Kernel;
        };

        class ProjectManagerEditor
        {
            static SceneEnvironmentProbePool* getEnvProbes( const Divide::ProjectManager* manager ) noexcept
            {
                return manager->getEnvProbes();
            }

            static bool saveNode( Divide::ProjectManager* mgr, const SceneGraphNode* targetNode )
            {
                return mgr->saveNode( targetNode );
            }

            static NodeLoadResult loadNode( Divide::ProjectManager* mgr,
                                            SceneGraphNode*         targetNode,
                                            const bool              rebaseDefault )
            {
                return mgr->loadNode( targetNode, rebaseDefault );
            }

            static Camera* playerCamera( const Divide::ProjectManager* mgr, bool skipOverride = false ) noexcept
            {
                return mgr->playerCamera( skipOverride );
            }

            static Camera* playerCamera( const Divide::ProjectManager* mgr, PlayerIndex idx, bool skipOverride = false ) noexcept
            {
                return mgr->playerCamera( idx, skipOverride );
            }

            [[nodiscard]] static I64 playerNodeGUID( const Divide::ProjectManager* mgr, const PlayerIndex idx ) noexcept
            {
                return mgr->playerNodeGUID( idx );
            }

            static void editorPreviewNode( Divide::ProjectManager* mgr, const I64 editorPreviewNode )
            {
                return mgr->editorPreviewNode( editorPreviewNode );
            }
            friend class Divide::Editor;
        };

        class ProjectManagerSSRAccessor
        {

            static std::pair<Handle<Texture>, SamplerDescriptor> getSkyTexture( const Divide::ProjectManager* mgr )
            {
                return mgr->getSkyTexture();
            }

            friend class Divide::SSRPreRenderOperator;
        };

        class ProjectManagerCameraAccessor
        {
            [[nodiscard]] static Camera* DisplayCamera( const Divide::ProjectManager* mgr ) noexcept
            {
                return mgr->displayCamera( mgr->playerPass() );
            }

            [[nodiscard]] static Camera* DisplayCamera( const Divide::ProjectManager& mgr, const PlayerIndex idx ) noexcept
            {
                return mgr.displayCamera( idx );
            }

            static Camera* playerCamera( const Divide::ProjectManager* mgr, const bool skipOverride = false ) noexcept
            {
                return mgr->playerCamera( skipOverride );
            }

            static Camera* playerCamera( const Divide::ProjectManager& mgr, const bool skipOverride = false ) noexcept
            {
                return mgr.playerCamera( skipOverride );
            }

            static Camera* playerCamera( const Divide::ProjectManager* mgr, const PlayerIndex idx, const bool skipOverride = false ) noexcept
            {
                return mgr->playerCamera( idx, skipOverride );
            }

            static Camera* playerCamera( const Divide::ProjectManager& mgr, const PlayerIndex idx, const bool skipOverride = false ) noexcept
            {
                return mgr.playerCamera( idx, skipOverride );
            }

            friend class Divide::Scene;
            friend class Divide::Editor;
            friend class Divide::ShadowMap;
            friend class Divide::RenderPass;
            friend class Divide::DirectionalLightSystem;
            friend class Divide::ContentExplorerWindow;
            friend class Divide::SolutionExplorerWindow;
            friend class Divide::GUIConsoleCommandParser;
        };

        class ProjectManagerRenderPass
        {
            static void cullScene( Divide::ProjectManager* mgr, const NodeCullParams& cullParams, const U16 cullFlags, VisibleNodeList<>& nodesOut )
            {
                mgr->cullSceneGraph( cullParams, cullFlags, nodesOut );
            }

            static void FindNode( Divide::ProjectManager* const mgr,
                                  const float3& cameraEye,
                                  const I64 nodeGUID,
                                  SceneGraphNode* const detachedRoot,
                                  const bool includeSky,
                                  VisibleNodeList<>& nodesOut )
            {
                mgr->findNode( cameraEye,
                               nodeGUID,
                               detachedRoot,
                               includeSky,
                               nodesOut );
            }

            static void initDefaultCullValues( Divide::ProjectManager* mgr, const RenderStage stage, NodeCullParams& cullParamsInOut ) noexcept
            {
                mgr->initDefaultCullValues( stage, cullParamsInOut );
            }

            [[nodiscard]] static LightDataBinding prepareLightData( Divide::ProjectManager* mgr, const RenderStagePass stagePass, const CameraSnapshot& cameraSnapshot, GFX::MemoryBarrierCommand& memCmdInOut )
            {
                return mgr->prepareLightData( stagePass, cameraSnapshot, memCmdInOut );
            }

            static void debugDraw( Divide::ProjectManager* mgr, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
            {
                mgr->debugDraw( bufferInOut, memCmdInOut );
            }

            static void drawCustomUI( Divide::ProjectManager* mgr, const Rect<I32>& targetViewport, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
            {
                mgr->drawCustomUI( targetViewport, bufferInOut, memCmdInOut );
            }

            static void postRender( Divide::ProjectManager* mgr, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
            {
                mgr->postRender(bufferInOut, memCmdInOut);
            }

            [[nodiscard]] static const Camera* DisplayCamera( const Divide::ProjectManager* mgr ) noexcept
            {
                return mgr->displayCamera( mgr->playerPass() );
            }

            static const SceneStatePerPlayer& playerState( const Divide::ProjectManager* mgr ) noexcept
            {
                return mgr->activeProject()->getActiveScene()->state()->playerState();
            }

            static LightPool& lightPool( Divide::ProjectManager* mgr )
            {
                return *mgr->activeProject()->getActiveScene()->lightPool();
            }

            static DecalPool& decalPool( Divide::ProjectManager* mgr )
            {
                return *mgr->activeProject()->getActiveScene()->decalPool();
            }

            static  SceneRenderState& renderState( Divide::ProjectManager* mgr ) noexcept
            {
                return mgr->activeProject()->getActiveScene()->state()->renderState();
            }

            friend class Divide::RenderPass;
            friend class Divide::RenderPassManager;
            friend class Divide::RenderPassExecutor;
        };

    };  // namespace Attorney

};  // namespace Divide

#endif //DVD_SCENE_MANAGER_H
