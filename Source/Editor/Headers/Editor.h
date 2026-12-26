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
#ifndef DVD_EDITOR_H_
#define DVD_EDITOR_H_

#include "GizmoSelectionRefresh.h"
#include "UndoManager.h"

#include "Core/Headers/FrameListener.h"
#include "Core/Headers/PlatformContextComponent.h"
#include "Core/Time/Headers/ProfileTimer.h"
#include "Core/Math/BoundingVolumes/Headers/BoundingSphere.h"
#include "Core/TemplateLibraries/Headers/CircularBuffer.h"
#include "Rendering/Camera/Headers/CameraSnapshot.h"
#include "Editor/Widgets/Headers/Gizmo.h"
#include "Editor/Widgets/Headers/DockedWindow.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Managers/Headers/ProjectManager.h"
#include "Scenes/Headers/SimulationBaseline.h"
#include "Utility/Headers/XMLNode.h"

#include "Platform/Video/Headers/Pipeline.h"
#include "Platform/Headers/DisplayWindow.h"
#include "Platform/Input/Headers/InputAggregatorInterface.h"
#include "Platform/Video/Buffers/VertexBuffer/Headers/GPUBuffer.h"
#include "Platform/Video/Buffers/RenderTarget/Headers/RenderTarget.h"

struct ImDrawData;
struct ImTextureData;

#ifndef ImTextureID
namespace ImGui
{
    typedef ImU64 ImTextureID;
}
#endif //ImTextureID

namespace Divide
{
    namespace EditorTheme
    {
        constexpr I32 DIVIDE_LIGHT = 0;
        constexpr I32 DIVIDE_DARK = 1;
        constexpr I32 SYSTEM = 2;
        constexpr I32 COUNT = 3;
        constexpr std::array<const char*, COUNT> NAMES{ "Light", "Dark", "System" };

        [[nodiscard]] constexpr I32 FromName( const std::string_view name ) noexcept
        {
            for ( I32 index = 0; index < COUNT; ++index )
            {
                if ( name == NAMES[index] )
                {
                    return index;
                }
            }
            return SYSTEM;
        }

        [[nodiscard]] constexpr I32 Resolve( const I32 selection, const SDL_SystemTheme systemTheme ) noexcept
        {
            if ( selection != DIVIDE_LIGHT && selection != DIVIDE_DARK )
            {
                return systemTheme == SDL_SYSTEM_THEME_LIGHT ? DIVIDE_LIGHT : DIVIDE_DARK;
            }
            return selection;
        }
    }

    namespace EditorUIScale
    {
        constexpr I32 MIN_PERCENT = 75;
        constexpr I32 MAX_PERCENT = 200;
        constexpr I32 DEFAULT_PERCENT = 100;
        constexpr std::array<I32, 9> PRESETS = { 75, 85, 90, 100, 110, 125, 150, 175, 200 };
        constexpr std::array<const char*, PRESETS.size()> PRESET_LABELS = {
            "75%", "85%", "90%", "100%", "110%", "125%", "150%", "175%", "200%"
        };
        static_assert( PRESETS.front() == MIN_PERCENT && PRESETS.back() == MAX_PERCENT );

        [[nodiscard]] constexpr I32 ClampPercent( const I32 percent ) noexcept
        {
            return std::clamp( percent, MIN_PERCENT, MAX_PERCENT );
        }

        /// The scale applied to fonts and style sizes: monitor content scale times the user's percentage.
        /// Both factors are always applied to the unscaled theme, so repeated changes never compound.
        [[nodiscard]] inline F32 EffectiveScale( const F32 monitorScale, const I32 percent ) noexcept
        {
            const F32 monitor = (std::isfinite( monitorScale ) && monitorScale > 0.f) ? monitorScale : 1.f;
            return monitor * (to_F32( ClampPercent( percent ) ) / 100.f);
        }
    }

    namespace SceneViewCamera
    {
        constexpr I32 NO_PLAYER = -1;

        /// The player whose camera the scene view shows is the one the last render pass used,
        /// or none if that player no longer exists.
        [[nodiscard]] constexpr I32 ResolvePlayer( const U8 activePlayerCount, const U8 playerPass ) noexcept
        {
            return playerPass < activePlayerCount ? to_I32( playerPass ) : NO_PLAYER;
        }
    }

    namespace EditorShortcuts
    {
        enum class HistoryAction : U8
        {
            NONE = 0,
            UNDO,
            REDO
        };

        /// Ctrl+Z and Ctrl+Y act on the editor's history while it edits, whichever panel or viewport has keyboard focus.
        /// Reads the key event's own modifiers: ImGui's Ctrl state is stale while the scene view owns the keyboard.
        [[nodiscard]] constexpr HistoryAction HistoryShortcut( const Input::KeyCode key, const U16 modMask, const bool pressed, const bool editing ) noexcept
        {
            constexpr U16 ctrlMask = to_U16( to_base( Input::KeyModifier::LCTRL ) | to_base( Input::KeyModifier::RCTRL ) );
            // Windows reports AltGr as left Ctrl plus right Alt; AltGr chords type characters, so they are not Ctrl
            constexpr U16 altGrMask = to_base( Input::KeyModifier::RALT );
            if ( !pressed || !editing || (modMask & ctrlMask) == 0u || (modMask & altGrMask) != 0u )
            {
                return HistoryAction::NONE;
            }
            if ( key == Input::KeyCode::KC_Z )
            {
                return HistoryAction::UNDO;
            }
            if ( key == Input::KeyCode::KC_Y )
            {
                return HistoryAction::REDO;
            }
            return HistoryAction::NONE;
        }
    }

    class EditorKeyRouting
    {
    public:
        [[nodiscard]] bool route(const U8 key, const bool pressed, const bool consume) noexcept
        {
            if (pressed)
            {
                if (!_down[key])
                {
                    _down[key] = true;
                    _consumed[key] = consume;
                }
                return _consumed[key];
            }
            const bool result = _down[key] ? _consumed[key] : consume;
            _down[key] = false;
            _consumed[key] = false;
            _forwarded[key] = false;
            return result;
        }

        void markForwarded(const U8 key) noexcept
        {
            _forwarded[key] = true;
        }

        [[nodiscard]] bool consumedPress(const U8 key) const noexcept
        {
            return _down[key] && _consumed[key];
        }

        [[nodiscard]] bool forwardedPress(const U8 key) const noexcept
        {
            return _down[key] && _forwarded[key];
        }

        /// Closing: every held key keeps its owner, but ImGui, whose keys are cleared, no longer holds any
        void suspend() noexcept
        {
            _forwarded = {};
        }

        /// While closed: swallows the repeats and the release of a press the editor kept. A new press is the
        /// game's and stays so once the editor reopens, so its release reaches the game whatever has focus.
        [[nodiscard]] bool routeWhileClosed( const U8 key, const bool pressed ) noexcept
        {
            const bool owned = _down[key] && _consumed[key];
            _down[key] = pressed;
            if ( !pressed )
            {
                _consumed[key] = false;
            }
            return owned;
        }

    private:
        std::array<bool, 256> _down{};
        std::array<bool, 256> _consumed{};
        std::array<bool, 256> _forwarded{};
    };

    class PreviewMouseRouting
    {
    public:
        [[nodiscard]] bool route( Input::MouseButton button,
                                  bool pressed,
                                  bool overPreview,
                                  bool locked      = false,
                                  U32  deviceIndex = 0u ) noexcept;

        [[nodiscard]] bool owns( Input::MouseButton button, U32 deviceIndex = 0u ) const noexcept;

        [[nodiscard]] bool ownsAnyDevice( Input::MouseButton button ) const noexcept;

        [[nodiscard]] bool ownsMotion( U32 deviceIndex ) const noexcept;

        [[nodiscard]] bool anyOwned() const noexcept;

        void cancel() noexcept;

    private:
        struct DeviceState
        {
            U32 _deviceIndex{ 0u };
            U8 _owned{ 0u };
            U8 _cancelled{ 0u };
            bool _active{ false };
        };

        [[nodiscard]] DeviceState* findDevice( U32 deviceIndex ) noexcept;

        [[nodiscard]] const DeviceState* findDevice( U32 deviceIndex ) const noexcept;

        [[nodiscard]] DeviceState* allocateDevice( U32 deviceIndex ) noexcept;

        [[nodiscard]] static constexpr U8 Bit( const Input::MouseButton button ) noexcept
        {
            static_assert( to_base( Input::MouseButton::COUNT ) <= 8u, "One bit per mouse button in a U8" );
            return to_base( button ) < to_base( Input::MouseButton::COUNT ) ? to_U8( 1u << to_base( button ) ) : U8{ 0u };
        }

        std::array<DeviceState, 8> _devices{};
    };

    namespace Attorney
    {
        class EditorGizmo;
        class EditorApplication;
        class EditorMenuBar;
        class EditorOutputWindow;
        class EditorOptionsWindow;
        class EditorGeneralWidget;
        class EditorWindowManager;
        class EditorPropertyWindow;
        class EditorSceneViewWindow;
        class EditorSolutionExplorerWindow;
        class EditorRenderPassExecutor;
        class EditorEditorComponent;
        class EditorKernel;
        class EditorTestAccess;
    }

    namespace GFX
    {
        class CommandBuffer;
    }
    class Application;
    class Scene;
    class Kernel;
    class Camera;
    class Texture;
    class LightPool;
    class RenderPass;
    class ECSManager;
    class UndoManager;
    class IMPrimitive;
    class OutputWindow;
    class PanelManager;
    class PostFXWindow;
    class DisplayWindow;
    class ShaderProgram;
    class PropertyWindow;
    class RenderingComponent;
    class SceneGraphNode;
    class SceneViewWindow;
    class PlatformContext;
    class ApplicationOutput;
    class NodePreviewWindow;
    class ContentExplorerWindow;
    class SolutionExplorerWindow;
    class SceneEnvironmentProbePool;

    FWD_DECLARE_MANAGED_CLASS( Gizmo );
    FWD_DECLARE_MANAGED_CLASS( Mesh );
    FWD_DECLARE_MANAGED_CLASS( MenuBar );
    FWD_DECLARE_MANAGED_CLASS( StatusBar );
    FWD_DECLARE_MANAGED_CLASS( EditorOptionsWindow );

    struct Selections;
    struct SizeChangeParams;
    struct TransformSettings;
    struct PushConstantsStruct;

    template<typename T>
    struct UndoEntry;
    
    struct IMGUICallbackData
    {
        GFX::CommandBuffer* _cmdBuffer = nullptr;
        Handle<Texture> _texture = INVALID_HANDLE<Texture>;
        int4 _colourData = { 1, 1, 1, 1 };
        float2 _depthRange = { 0.002f, 1.f };
        U32 _arrayLayer = 0u;
        U32 _mip = 0u;
        bool _isDepthTexture = false;
        bool _flip = true;
        bool _opaquePreview = false;
    };

    struct GPUVertexBuffer
    {
        GPUBuffer_uptr _vertexBuffer;
        GPUBuffer_uptr _indexBuffer;

        std::array<GPUBuffer::Handle, 2> _handles;
    };

    PushConstantsStruct IMGUICallbackToPushConstants(const IMGUICallbackData& data, bool isArrayTexture);

    ImGui::ImTextureID to_TexID(Handle<Texture> handle);
    Handle<Texture> from_TexID(ImGui::ImTextureID texID);

    class Editor final : public PlatformContextComponent,
                         public FrameListener,
                         public Input::InputAggregatorInterface,
                         NonMovable
    {

        friend class Attorney::EditorGizmo;
        friend class Attorney::EditorApplication;
        friend class Attorney::EditorMenuBar;
        friend class Attorney::EditorOutputWindow;
        friend class Attorney::EditorGeneralWidget;
        friend class Attorney::EditorOptionsWindow;
        friend class Attorney::EditorWindowManager;
        friend class Attorney::EditorPropertyWindow;
        friend class Attorney::EditorSceneViewWindow;
        friend class Attorney::EditorSolutionExplorerWindow;
        friend class Attorney::EditorRenderPassExecutor;
        friend class Attorney::EditorEditorComponent;
        friend class Attorney::EditorKernel;
        friend class Attorney::EditorTestAccess;

        struct QueueModelSpawn;

        public:
        static std::array<const char*, 3> g_supportedExportPlatforms;

        enum class WindowType : U8
        {
            PostFX = 0,
            SolutionExplorer,
            Properties,
            ContentExplorer,
            Output,
            NodePreview,
            SceneView,
            Diagnostics,
            COUNT
        };

        enum class ImGuiContextType : U8
        {
            Gizmo = 0,
            Editor = 1,
            COUNT
        };

        struct FocusedWindowState
        {
            bool _focusedScenePreview{ false };
            bool _hoveredScenePreview{ false };
            ImVec2 _globalMousePos{ 0.f, 0.f };
            ImVec2 _scaledMousePos{ 0.f, 0.f };
        };

    public:
        explicit Editor( PlatformContext& context, I32 theme = EditorTheme::SYSTEM );
        ~Editor() override;

        [[nodiscard]] bool init( const vec2<U16> renderResolution );
        [[nodiscard]] std::optional<FColour4> splashBackgroundColour() const;
        void prepareSimulation( bool openEditor );
        void close();
        void idle() noexcept;
        void update( U64 deltaTimeUS );
        /// Key routing only, for key events that arrive while the editor is closed
        [[nodiscard]] bool routeKeyWhileClosed( const Input::KeyEvent& key ) noexcept;
        /// Render any editor specific element that needs to be part of the scene (e.g. Control Gizmo)
        void drawScreenOverlay( const Camera* camera, const Rect<I32>& targetViewport, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut ) const;

        void toggle( bool state );
        void onWindowSizeChange( const SizeChangeParams& params );
        void onResolutionChange( const SizeChangeParams& params );
        void selectionChangeCallback( PlayerIndex idx, std::span<SceneGraphNode* const> nodes );
        /// Returns false if the scene was already the active one, which keeps its unsaved changes
        [[nodiscard]] bool onChangeScene( Scene* newScene );
        /// Call it after the saved state of a newly opened scene was applied
        void onSceneStateRestored( const Scene& scene );
        void onUnloadActiveScene();
        void onNodeReparented( const SceneGraphNode& node );
        void onNodeSpatialChange( const SceneGraphNode& node);

        [[nodiscard]] bool Undo();
        [[nodiscard]] inline size_t UndoStackSize() const noexcept;

        [[nodiscard]] bool Redo();
        [[nodiscard]] inline size_t RedoStackSize() const noexcept;

        [[nodiscard]] Rect<I32> scenePreviewRect( bool globalCoords ) const noexcept;
        [[nodiscard]] bool hasFocus() const;
        [[nodiscard]] bool isHovered() const;
        template<typename T>
        void registerUndoEntry( const UndoEntry<T>& entry );

        [[nodiscard]] bool unsavedSceneChanges() const noexcept { return _sceneEdits != _savedSceneEdits; }
        [[nodiscard]] inline bool inEditMode() const noexcept;
        [[nodiscard]] inline bool simulationPaused() const noexcept;
        [[nodiscard]] inline SimulationState          simulationState() const noexcept;
        void                                          setSimulationState( SimulationState state );
        [[nodiscard]] inline U32  stepQueue() const noexcept;
        [[nodiscard]] inline const TransformSettings& getTransformSettings() const noexcept;
        inline void setTransformSettings( const TransformSettings& settings ) const noexcept;

        void infiniteGridAxisWidth( const F32 value ) noexcept;
        void infiniteGridScale( const F32 value ) noexcept;

        void showStatusMessage( std::string_view message, F32 durationMS, bool error ) const noexcept;

        [[nodiscard]] inline const RenderTargetHandle& getNodePreviewTarget() const noexcept;

        void remapAbsolutePosition(Input::MouseEvent& eventInOut) const noexcept;

    protected: //frame listener
        [[nodiscard]] bool framePostRender( const FrameEvent& evt ) override;
        [[nodiscard]] bool frameEnded( const FrameEvent& evt ) noexcept override;

    public: // input
        [[nodiscard]] bool onKeyInternal(Input::KeyEvent& argInOut) override;
        [[nodiscard]] bool onMouseMoved(Input::MouseMoveEvent& argInOut) override;
        [[nodiscard]] bool onMouseMovedInternal(Input::MouseMoveEvent& argInOut) override;
        [[nodiscard]] bool onMouseButton(Input::MouseButtonEvent& argInOut) override;
        [[nodiscard]] bool onMouseButtonInternal(Input::MouseButtonEvent& argInOut) override;
        [[nodiscard]] bool routeIsolatedMouseButton( const Input::MouseButtonEvent& event, bool locked );
        void releaseIsolatedMouseButtons();
        void onLockedOutMouseMoved(Input::MouseMoveEvent& argInOut) override;
        void onLockedOutMouseButton(Input::MouseButtonEvent& argInOut) override;
        [[nodiscard]] bool onJoystickButtonInternal(Input::JoystickEvent& argInOut) override;
        [[nodiscard]] bool onJoystickAxisMovedInternal(Input::JoystickEvent& argInOut) override;
        [[nodiscard]] bool onJoystickPovMovedInternal(Input::JoystickEvent& argInOut) override;
        [[nodiscard]] bool onJoystickBallMovedInternal(Input::JoystickEvent& argInOut) override;
        [[nodiscard]] bool onJoystickRemapInternal(Input::JoystickEvent& argInOut) override;
        [[nodiscard]] bool onTextInputInternal(Input::TextInputEvent& argInOut) override;
        [[nodiscard]] bool onTextEditInternal(Input::TextEditEvent& argInOut) override;
        [[nodiscard]] bool onDeviceAddOrRemoveInternal(Input::InputEvent& argInOut) override;

        [[nodiscard]] bool wantsMouse() const;
        [[nodiscard]] bool wantsKeyboard() const noexcept;
        [[nodiscard]] bool wantsJoystick() const noexcept;

    public:
        [[nodiscard]] bool saveToXML() const;
        [[nodiscard]] bool loadFromXML();

    protected:
        [[nodiscard]] inline bool isInit() const noexcept;
        [[nodiscard]] bool render( );

        void toggleInternal(bool state);
        void setSimulationPaused( bool paused );
        void queueSimulationSteps( U32 steps );
        void onSimulationStepTicked() noexcept;
        void onNodeTransformEdited( const SceneGraphNode& node, U32 partsMask ) const;
        /// Undo and redo put back the default an edit replaced, not the live value it started from
        void                          onNodeTransformRestored( const SceneGraphNode&  node,
                                                               U32                    partsMask,
                                                               const TransformValues& defaultValues ) const;
        [[nodiscard]] TransformValues simulationDefaultTransform( const SceneGraphNode& node ) const;
        [[nodiscard]] U32             simulationRun() const noexcept;
        [[nodiscard]] bool            simulationBaselineActive() const noexcept;
        [[nodiscard]] SceneGraphNode* findSceneNode( I64 guid ) const;
        void                          onSceneDefaultEdited( SceneDefaultsField field );
        [[nodiscard]] Scene*          activeSceneOrNull() const noexcept;

        BoundingSphere teleportToNode( Camera* camera, const SceneGraphNode* sgn ) const;
        void saveNode( const SceneGraphNode* sgn );
        void loadNode( SceneGraphNode* sgn ) const;
        void queueRemoveNode( I64 nodeGUID );
        void updateEditorFocus();
        /// The camera the scene view renders through, or nullptr if there is no such player or camera
        [[nodiscard]] const Camera* effectiveSceneViewCamera() const noexcept;
        void applyUIScale();
        void updateFocusState( ImVec2 mousePos );
        [[nodiscard]] bool isOverNodePreview( ImVec2 globalMousePos, const DisplayWindow* source ) const;
        /// Configures the font atlas for the current DPI scale
        void createFontTexture( ImGuiIO& io );
        void updateFontTextures( ImDrawData* drawData );
        [[nodiscard]] static ImGuiViewport* FindViewportByPlatformHandle( ImGuiContext* context, const DisplayWindow* window );

        [[nodiscard]] U32 saveItemCount() const noexcept;

        [[nodiscard]] bool isDefaultScene() const noexcept;

        void unsavedSceneChanges( bool state ) noexcept;

        void postRender( RenderStage stage, const CameraSnapshot& cameraSnapshot, RenderTargetID target, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut );
        void getCommandBuffer( GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut );

        void renderModelSpawnModal();

        PROPERTY_R_IW( I64, previewNodeGUID, -1 );
        [[nodiscard]] SceneGraphNode* previewMeshNode() const noexcept;
        PROPERTY_R_IW( bool, running, false );
        PROPERTY_R_IW( FocusedWindowState, windowFocusState );
        POINTER_R_IW( Camera, selectedCamera, nullptr );
        POINTER_R_IW( Camera, editorCamera, nullptr );
        POINTER_R_IW( Camera, nodePreviewCamera, nullptr );
        PROPERTY_R_IW( bool, nodePreviewWindowVisible, false);
        PROPERTY_RW( bool, infiniteGridEnabledScene, true );
        PROPERTY_RW( bool, infiniteGridEnabledNode, true );
        PROPERTY_R( F32, infiniteGridAxisWidth, 2.f );
        PROPERTY_R( F32, infiniteGridScale, 1.f );
        PROPERTY_R_IW( FColour3, nodePreviewBGColour );
        PROPERTY_R_IW( bool, nodePreviewRenderSky, true );
        /// True while the preview window has a supported node to draw this frame.
        PROPERTY_R_IW( bool, nodePreviewHasNode, false );
        PROPERTY_INTERNAL( bool, lockSolutionExplorer, false );
        PROPERTY_INTERNAL( bool, sceneGizmoEnabled, false );

    protected:
        void renderDrawList( ImDrawData* pDrawData, I64 bufferGUID, const Rect<I32>& targetViewport, bool editorPass, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut );

        /// Saves all new changes to the current scene and uses the provided callbacks to return progress messages. msgCallback gets called per save-step/process, finishCallback gets called once at the end
        [[nodiscard]] bool saveSceneChanges( const DELEGATE<void, std::string_view>& msgCallback, const DELEGATE<void, bool>& finishCallback );
        [[nodiscard]] bool switchScene( const SceneEntry& scene, bool createIfNotExists = false );
        [[nodiscard]] bool openProject( const ProjectID& projectID );
        /// Returns true if the window was closed
        [[nodiscard]] bool modalTextureView( std::string_view modalName, Handle<Texture> tex, float2 dimensions, bool preserveAspect, bool useModal ) const;
        /// Returns true if the model was queued
        [[nodiscard]] bool modalModelSpawn( Handle<Mesh> mesh, bool showSpawnModalFirst, const float3& scale, const float3& position);
        /// Return true if the model was spawned as a scene node
        [[nodiscard]] bool spawnGeometry( SceneGraphNode& root, const QueueModelSpawn& model ) const;
        /// Return true if the specified node passed frustum culling during the main render pass
        [[nodiscard]] bool isNodeInView( const SceneGraphNode& node ) const noexcept;

        void onRemoveComponent( const EditorComponent& comp ) const;
        void clearUndoForOwner( I64 ownerGUID ) const;

        [[nodiscard]] const ProjectIDs& getProjectList() const noexcept;
        [[nodiscard]] const SceneEntries& getSceneList() const noexcept;
        [[nodiscard]] LightPool& getActiveLightPool() const;
        [[nodiscard]] SceneEnvironmentProbePool* getActiveEnvProbePool() const noexcept;

        inline void toggleMemoryEditor( bool state ) noexcept;

        void copyPlayerCamToEditorCam() noexcept;
        /// Turns text input on for window, and off for the window it was on before. nullptr turns it off. A change SDL
        /// refuses is retried on the next call.
        void textInputWindow( const DisplayWindow* window ) noexcept;
        void setEditorCamLookAt( const float3& eye, const float3& fwd, const float3& up );
        void setEditorCameraSpeed( const float3& speed ) noexcept;

        [[nodiscard]] bool addComponent( SceneGraphNode* selection, ComponentType newComponentType ) const;
        [[nodiscard]] bool addComponent( const Selections& selections, ComponentType newComponentType ) const;
        [[nodiscard]] bool removeComponent( SceneGraphNode* selection, ComponentType newComponentType ) const;
        [[nodiscard]] bool removeComponent( const Selections& selections, ComponentType newComponentType ) const;

        GPUVertexBuffer* getOrCreateIMGUIBuffer( I64 bufferGUID, U32 maxVertices, U32 maxIndices, GFX::MemoryBarrierCommand& memCmdInOut );
        void initBasicImGUIState(ImGuiIO& io, ImGuiPlatformIO& platform_io, bool enableViewportSupport, string& clipboardStringBuffer) noexcept;

    protected:
        I64 _framedPreviewGUID{ -1 };
        bool _previewLayoutInitialized{ false };

    private:
        Time::ProfileTimer& _editorUpdateTimer;
        Time::ProfileTimer& _editorRenderTimer;

        MenuBar_uptr             _menuBar;
        StatusBar_uptr           _statusBar;
        EditorOptionsWindow_uptr _optionsWindow;
        UndoManager_uptr         _undoManager;
        Gizmo_uptr               _gizmo ;
        GizmoSelectionRefresh    _gizmoSelectionRefresh;

        DisplayWindow* _mainWindow = nullptr;
        vector<std::pair<ImTextureData*, Handle<Texture>>> _fontTextures;
        Handle<ShaderProgram> _imguiProgram = INVALID_HANDLE<ShaderProgram>;
        Handle<ShaderProgram> _imguiPreviewProgram = INVALID_HANDLE<ShaderProgram>;
        Handle<ShaderProgram> _infiniteGridProgram = INVALID_HANDLE<ShaderProgram>;

        IMPrimitive* _infiniteGridPrimitive = nullptr;
        PipelineDescriptor  _infiniteGridPipelineDesc;
        PipelineDescriptor _axisGizmoPipelineDesc;
        IMPrimitive* _axisGizmo = nullptr;
        Pipeline* _editorPipeline = nullptr;
        Pipeline* _previewPipeline = nullptr;

        fixed_vector<std::pair<I64, GPUVertexBuffer>, 5, true> _imguiBuffers;

        std::pair<bufferPtr, size_t> _memoryEditorData = { nullptr, 0 };
        std::array<ImGuiContext*, to_base( ImGuiContextType::COUNT )> _imguiContexts = {};
        std::array<string, to_base( ImGuiContextType::COUNT )> _imguiStringBuffers = {};
        std::array<std::unique_ptr<DockedWindow>, to_base( WindowType::COUNT )> _dockedWindows = {};

        ResourcePath _externalTextEditorPath;

        SamplerDescriptor _editorSampler{};

        XML::Document _sharedSettings{ XML::KeyCase::INSENSITIVE };
        string         _layoutFile;
        string         _lastOpenSceneName{ "" };
        I64            _activeSceneUndoGUID{ -1 };
        U64            _sceneEdits      = 0u; ///< Edits made so far, in any scene
        U64            _savedSceneEdits = 0u; ///< How many of them need no more saving
        U32            _stepQueue = 1u;
        /// The window text input is on for while an editor text field has focus; 0 when it is off
        U32            _textInputWindowID = 0u;
        F32            _queuedDPIValue = -1.f;
        F32            _monitorDPIScale = 1.f;
        F32            _appliedEffectiveScale = -1.f;
        I32            _uiScalePercent = EditorUIScale::DEFAULT_PERCENT;
        EditorKeyRouting _keyRouting{};
        PreviewMouseRouting _previewMouse{};
        I32            _currentTheme = EditorTheme::SYSTEM;
        I32            _appliedTheme = -1;
        std::atomic<SDL_SystemTheme> _systemTheme{ SDL_SYSTEM_THEME_UNKNOWN };
        SimulationState _simulationState             = SimulationState::STOPPED;
        bool            _simulationStopStatusPending = false;
        bool            _canSaveSettings             = false;
        bool           _showSampleWindow = false;
        bool           _showOptionsWindow = false;
        bool           _showMemoryEditor = false;
        bool           _isScenePaused = false;
        bool           _gridSettingsDirty = true;
        bool           _mouseCaptured = false;
        bool           _syncEditorCamToPlayerCam = false;
        /// SDL refused the last text input change; further failures are not logged until one succeeds
        bool           _textInputFailed = false;
        std::optional<bool> _queueToggle;
        CircularBuffer<SceneEntry, 10> _recentSceneList;
        CameraSnapshot _render2DSnapshot;
        RenderTargetHandle _nodePreviewRTHandle{};

        struct QueueModelSpawn
        {
            Handle<Mesh> _mesh{ INVALID_HANDLE<Mesh> };
            TransformValues transform{};
            bool _showModal{true};
        };

        eastl::queue<QueueModelSpawn> _queuedModelSpawns;

    }; //Editor

    namespace Attorney
    {
        class EditorGizmo
        {
            static void renderDrawList( Editor& editor, ImDrawData* pDrawData, const I64 windowGUID, const Rect<I32>& targetViewport, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
            {
                editor.renderDrawList( pDrawData, windowGUID, targetViewport, false, bufferInOut, memCmdInOut );
            }

            static void OnNodeTransformEdited( const Editor& editor, const SceneGraphNode& node, const U32 partsMask )
            {
                editor.onNodeTransformEdited( node, partsMask );
            }

            static void OnNodeTransformRestored( const Editor&          editor,
                                                 const SceneGraphNode&  node,
                                                 const U32              partsMask,
                                                 const TransformValues& defaultValues )
            {
                editor.onNodeTransformRestored( node, partsMask, defaultValues );
            }

            [[nodiscard]] static TransformValues SimulationDefaultTransform( const Editor&         editor,
                                                                             const SceneGraphNode& node )
            {
                return editor.simulationDefaultTransform( node );
            }

            [[nodiscard]] static U32 SimulationRun( const Editor& editor ) noexcept
            {
                return editor.simulationRun();
            }

            [[nodiscard]] static bool SimulationBaselineActive( const Editor& editor ) noexcept
            {
                return editor.simulationBaselineActive();
            }

            [[nodiscard]] static SceneGraphNode* FindSceneNode( const Editor& editor, const I64 guid )
            {
                return editor.findSceneNode( guid );
            }

            friend class Divide::Gizmo;
        };

        class EditorSceneViewWindow
        {
            [[nodiscard]] static bool editorEnabledGizmo( const Editor& editor ) noexcept
            {
                return editor._gizmo->isEnabled();
            }

            static void editorEnableGizmo( const Editor& editor, const bool state ) noexcept
            {
                editor._gizmo->enable( state );
            }

            static void copyPlayerCamToEditorCam( Editor& editor ) noexcept
            {
                editor.copyPlayerCamToEditorCam();
            }

            static void setEditorCamLookAt( Editor& editor, const float3& eye, const float3& fwd, const float3& up ) noexcept
            {
                editor.setEditorCamLookAt( eye, fwd, up );
            }

            static void setEditorCameraSpeed( Editor& editor, const float3& speed ) noexcept
            {
                editor.setEditorCameraSpeed( speed );
            }

            static void editorStepQueue( Editor& editor, const U32 steps )
            {
                editor.queueSimulationSteps( steps );
            }

            [[nodiscard]] static I64 ActiveSceneGUID( const Editor& editor ) noexcept
            {
                return editor._activeSceneUndoGUID;
            }

            [[nodiscard]] static const Camera* effectiveSceneViewCamera( const Editor& editor ) noexcept
            {
                return editor.effectiveSceneViewCamera();
            }

            friend class Divide::SceneViewWindow;
            friend class Divide::NodePreviewWindow;
        };

        class EditorSolutionExplorerWindow
        {
            static void setSelectedCamera( Editor& editor, Camera* camera )  noexcept
            {
                editor.selectedCamera( camera );
            }

            [[nodiscard]] static const Camera* getSelectedCamera( const Editor& editor )  noexcept
            {
                return editor.selectedCamera();
            }

            static void editorEnableGizmo( const Editor& editor, const bool state ) noexcept
            {
                editor._gizmo->enable( state );
            }

            static BoundingSphere teleportToNode( const Editor& editor, Camera* camera, const SceneGraphNode* targetNode )
            {
                return editor.teleportToNode( camera, targetNode );
            }

            static void saveNode( Editor& editor, const SceneGraphNode* targetNode )
            {
                editor.saveNode( targetNode );
            }

            static void loadNode( const Editor& editor, SceneGraphNode* targetNode )
            {
                editor.loadNode( targetNode );
            }

            static void queueRemoveNode( Editor& editor, const I64 nodeGUID )
            {
                editor.queueRemoveNode( nodeGUID );
            }


            [[nodiscard]] static bool lockSolutionExplorer( const Editor& editor )
            {
                return editor.lockSolutionExplorer();
            }

            [[nodiscard]] static bool isNodeInView( const Editor& editor, const SceneGraphNode& node )
            {
                return editor.isNodeInView( node );
            }
            friend class Divide::SolutionExplorerWindow;
        };

        class EditorPropertyWindow
        {
            static void setSelectedCamera( Editor& editor, Camera* camera )  noexcept
            {
                editor.selectedCamera( camera );
            }

            [[nodiscard]] static Camera* getSelectedCamera( const Editor& editor )  noexcept
            {
                return editor.selectedCamera();
            }

            static void lockSolutionExplorer( Editor& editor, const bool state ) noexcept
            {
                editor.lockSolutionExplorer( state );
            }

            static void saveNode( Editor& editor, const SceneGraphNode* targetNode )
            {
                editor.saveNode( targetNode );
            }

            static void OnNodeTransformEdited( const Editor& editor, const SceneGraphNode& node, const U32 partsMask )
            {
                editor.onNodeTransformEdited( node, partsMask );
            }

            static void OnNodeTransformRestored( const Editor&          editor,
                                                 const SceneGraphNode&  node,
                                                 const U32              partsMask,
                                                 const TransformValues& defaultValues )
            {
                editor.onNodeTransformRestored( node, partsMask, defaultValues );
            }

            [[nodiscard]] static TransformValues SimulationDefaultTransform( const Editor&         editor,
                                                                             const SceneGraphNode& node )
            {
                return editor.simulationDefaultTransform( node );
            }

            [[nodiscard]] static U32 SimulationRun( const Editor& editor ) noexcept
            {
                return editor.simulationRun();
            }

            [[nodiscard]] static bool SimulationBaselineActive( const Editor& editor ) noexcept
            {
                return editor.simulationBaselineActive();
            }

            friend class Divide::PropertyWindow;
        };


        class EditorApplication
        {
            static void systemTheme( Editor& editor, const SDL_SystemTheme theme ) noexcept
            {
                editor._systemTheme.store( theme, std::memory_order_relaxed );
            }

            friend class Divide::Application;
        };

        class EditorOptionsWindow
        {
            [[nodiscard]] static I32 getTheme( const Editor& editor ) noexcept
            {
                return editor._currentTheme;
            }

            static void setTheme( Editor& editor, const I32 newTheme ) noexcept
            {
                editor._currentTheme = newTheme;
            }

            [[nodiscard]] static I32 getUIScalePercent( const Editor& editor ) noexcept
            {
                return editor._uiScalePercent;
            }

            static void setUIScalePercent( Editor& editor, const I32 percent ) noexcept
            {
                editor._uiScalePercent = EditorUIScale::ClampPercent( percent );
            }

            [[nodiscard]] static const ResourcePath& externalTextEditorPath( const Editor& editor ) noexcept
            {
                return editor._externalTextEditorPath;
            }

            static void externalTextEditorPath( Editor& editor, const ResourcePath& path )
            {
                editor._externalTextEditorPath = path;
            }

            friend class Divide::EditorOptionsWindow;
        };

        class EditorMenuBar
        {
            [[nodiscard]] static I32 getTheme( const Editor& editor ) noexcept
            {
                return editor._currentTheme;
            }

            static void setTheme( Editor& editor, const I32 theme ) noexcept
            {
                editor._currentTheme = theme;
            }

            [[nodiscard]] static I32 getUIScalePercent( const Editor& editor ) noexcept
            {
                return editor._uiScalePercent;
            }

            static void setUIScalePercent( Editor& editor, const I32 percent ) noexcept
            {
                editor._uiScalePercent = EditorUIScale::ClampPercent( percent );
            }

            static void toggleMemoryEditor( Editor& editor, const bool state )  noexcept
            {
                editor.toggleMemoryEditor( state );
            }

            [[nodiscard]] static bool memoryEditorEnabled( const Editor& editor ) noexcept
            {
                return editor._showMemoryEditor;
            }

            [[nodiscard]] static bool& sampleWindowEnabled( Editor& editor ) noexcept
            {
                return editor._showSampleWindow;
            }

            [[nodiscard]] static bool& optionWindowEnabled( Editor& editor ) noexcept
            {
                return editor._showOptionsWindow;
            }

            [[nodiscard]] static const CircularBuffer<SceneEntry, 10>& getRecentSceneList( const Editor& editor ) noexcept
            {
                return editor._recentSceneList;
            }    
            
            [[nodiscard]] static const SceneEntries& getSceneList( const Editor& editor ) noexcept
            {
                return editor.getSceneList();
            }

            [[nodiscard]] static const ProjectIDs& getProjectList( Editor& editor ) noexcept
            {
                return editor.getProjectList();
            }

            [[nodiscard]] static bool openProject( Editor& editor, const ProjectID& projectID ) noexcept
            {
                return editor.openProject( projectID );
            }

            friend class Divide::MenuBar;
        };

        class EditorGeneralWidget
        {
            static void setTransformSettings( const Editor& editor, const TransformSettings& settings ) noexcept
            {
                editor.setTransformSettings( settings );
            }

            [[nodiscard]] static const TransformSettings& getTransformSettings( const Editor& editor ) noexcept
            {
                return editor.getTransformSettings();
            }

            [[nodiscard]] static LightPool& getActiveLightPool( const Editor& editor )
            {
                return editor.getActiveLightPool();
            }

            [[nodiscard]] static SceneEnvironmentProbePool* getActiveEnvProbePool( const Editor& editor )
            {
                return editor.getActiveEnvProbePool();
            }

            static void enableGizmo( const Editor& editor, const bool state ) noexcept
            {
                return editor._gizmo->enable( state );
            }

            static void setSceneGizmoEnabled( Editor& editor, const bool state ) noexcept
            {
                return editor.sceneGizmoEnabled( state );
            }

            [[nodiscard]] static bool getSceneGizmoEnabled( const Editor& editor ) noexcept
            {
                return editor.sceneGizmoEnabled();
            }

            [[nodiscard]] static U32 saveItemCount( const Editor& editor ) noexcept
            {
                return editor.saveItemCount();
            }

            [[nodiscard]] static bool hasUnsavedSceneChanges( const Editor& editor ) noexcept
            {
                return editor.unsavedSceneChanges();
            }

            [[nodiscard]] static bool isDefaultScene( const Editor& editor ) noexcept
            {
                return editor.isDefaultScene();
            }

            static void registerUnsavedSceneChanges( Editor& editor ) noexcept
            {
                editor.unsavedSceneChanges( true );
            }

            static void OnNodeTransformEdited( const Editor& editor, const SceneGraphNode& node, const U32 partsMask )
            {
                editor.onNodeTransformEdited( node, partsMask );
            }

            static void OnSceneDefaultEdited( Editor& editor, const SceneDefaultsField field )
            {
                editor.onSceneDefaultEdited( field );
            }

            [[nodiscard]] static bool saveSceneChanges( Editor& editor, const DELEGATE<void, std::string_view>& msgCallback, const DELEGATE<void, bool>& finishCallback )
            {
                return editor.saveSceneChanges( msgCallback, finishCallback );
            }

            static bool switchScene( Editor& editor, const SceneEntry& scene, bool createIfNotExists )
            {
                return editor.switchScene( scene, createIfNotExists );
            }

            static void inspectMemory( Editor& editor, const std::pair<bufferPtr, size_t> data ) noexcept
            {
                editor._memoryEditorData = data;
            }

            [[nodiscard]] static bool modalTextureView( const Editor& editor, const std::string_view modalName, Handle<Texture> tex, const float2 dimensions, const bool preserveAspect, const bool useModal )
            {
                return editor.modalTextureView( modalName, tex, dimensions, preserveAspect, useModal );
            }

            [[nodiscard]] static bool modalModelSpawn( Editor& editor, Handle<Mesh> mesh, bool showSpawnModalFirst, const float3& scale, const float3& position )
            {
                return editor.modalModelSpawn( mesh, showSpawnModalFirst, scale, position );
            }

            [[nodiscard]] static ImGuiContext& getImGuiContext( Editor& editor, const Editor::ImGuiContextType type ) noexcept
            {
                return *editor._imguiContexts[to_base( type )];
            }

            [[nodiscard]] static ImGuiContext& imguizmoContext( Editor& editor, const Editor::ImGuiContextType type ) noexcept
            {
                return *editor._imguiContexts[to_base( type )];
            }

            [[nodiscard]] static bool addComponent( const Editor& editor, const Selections& selections, const ComponentType newComponentType )
            {
                return editor.addComponent( selections, newComponentType );
            }

            [[nodiscard]] static bool removeComponent( const Editor& editor, SceneGraphNode* selection, const ComponentType newComponentType )
            {
                return editor.removeComponent( selection, newComponentType );
            }

            [[nodiscard]] static bool removeComponent( const Editor& editor, const Selections& selections, const ComponentType newComponentType )
            {
                return editor.removeComponent( selections, newComponentType );
            }

            static void showStatusMessage( const Editor&          editor,
                                           const std::string_view message,
                                           const F32              durationMS,
                                           const bool             error ) noexcept
            {
                editor.showStatusMessage( message, durationMS, error );
            }

            [[nodiscard]] static const ResourcePath& externalTextEditorPath( const Editor& editor ) noexcept
            {
                return editor._externalTextEditorPath;
            }

            /// Unsupported node types are ignored so they never replace a previewable selection.
            static void setPreviewNode( Editor& editor, SceneGraphNode* previewNode ) noexcept;

            friend class Divide::Gizmo;
            friend class Divide::MenuBar;
            friend class Divide::PostFXWindow;
            friend class Divide::PropertyWindow;
            friend class Divide::NodePreviewWindow;
            friend class Divide::EditorOptionsWindow;
            friend class Divide::ContentExplorerWindow;
            friend class Divide::SolutionExplorerWindow;
        };

        class EditorRenderPassExecutor
        {
            static void getCommandBuffer( Editor& editor, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
            {
                editor.getCommandBuffer( bufferInOut, memCmdInOut );
            }

             static void postRender( Editor& editor, const RenderStage stage, const CameraSnapshot& cameraSnapshot, const RenderTargetID target, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
            {
                editor.postRender( stage, cameraSnapshot, target, bufferInOut, memCmdInOut );
            }

            friend class Divide::RenderPass;
            friend class Divide::RenderPassExecutor;
            friend class Divide::RenderPassManager;
        };

        class EditorEditorComponent
        {

            static void registerUnsavedSceneChanges( Editor& editor ) noexcept
            {
                editor.unsavedSceneChanges( true );
            }

            static void onRemoveComponent( const Editor& editor, const EditorComponent& comp )
            {
                editor.onRemoveComponent( comp );
            }

            static void clearUndoForOwner( const Editor& editor, const I64 ownerGUID )
            {
                editor.clearUndoForOwner( ownerGUID );
            }


            friend class Divide::EditorComponent;
            friend class Divide::RenderingComponent;
        };

        class EditorKernel
        {
            static void simulationPaused( Editor& editor, const bool state )
            {
                editor.setSimulationPaused( state );
            }

            static void OnSimulationStepTicked( Editor& editor ) noexcept
            {
                editor.onSimulationStepTicked();
            }

            friend class Divide::Kernel;
        };
    } //namespace Attorney

    struct ScopedReadOnly final : NonCopyable
    {
        ScopedReadOnly()
        {
            ImGui::BeginDisabled();
        }
        ~ScopedReadOnly()
        {
            ImGui::EndDisabled();
        }
    };

    void PushImGuiContext(ImGuiContext* ctx);
    void PopImGuiContext();

    struct ScopedImGuiContext final : NonCopyable
    {
        ScopedImGuiContext(ImGuiContext* ctx)
        {
            PushImGuiContext(ctx);
        }
        ~ScopedImGuiContext()
        {
            PopImGuiContext();
        }
    };
} //namespace Divide

#endif //DVD_EDITOR_H_

#include "Editor.inl"
