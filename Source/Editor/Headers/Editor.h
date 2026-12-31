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

#include "EditorAppearance.h"
#include "EditorCameraControl.h"
#include "GizmoSelectionRefresh.h"
#include "PreviewView.h"
#include "UndoManager.h"

#include "Core/Headers/FrameListener.h"
#include "Core/Headers/KeyRouting.h"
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
    class Camera;
    struct CameraPose;

    namespace SceneViewCamera
    {
        [[nodiscard]] constexpr U8 ViewCount( const U8 players, const Camera* editingCamera ) noexcept
        {
            return editingCamera != nullptr && players > 0u ? 1u : players;
        }

        enum class PoseAccess : U8
        {
            WRITABLE = 0u,
            NO_CAMERA,
            OVERRIDDEN,
            DRIVEN
        };

        enum class CopyResult : U8
        {
            REFUSED = 0u,
            UNCHANGED,
            CHANGED
        };

        struct CameraPair
        {
            Camera* _editor       = nullptr;
            Camera* _gameplay     = nullptr;
            bool    _isOverridden = false;

            [[nodiscard]] PoseAccess access( bool toEditor ) const noexcept;
            /// Position and orientation only: each camera keeps its own lens
            [[nodiscard]] CopyResult copy( bool toEditor ) const;
            [[nodiscard]] CopyResult syncFrom( const Camera& view ) const;
        };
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
        class EditorNodeCreator;
        class EditorTerrainEditor;
    }

    namespace GFX
    {
        class CommandBuffer;
    }
    class Application;
    class Scene;
    class Kernel;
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
    class MaterialWindow;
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
    FWD_DECLARE_MANAGED_CLASS( NodeCreator );
    FWD_DECLARE_MANAGED_CLASS( AddNodeMenu );
    FWD_DECLARE_MANAGED_CLASS( TerrainEditor );
    FWD_DECLARE_MANAGED_CLASS( TerrainWidget );

    struct Selections;
    struct SizeChangeParams;
    struct TransformSettings;
    struct PushConstantsStruct;

    template<typename T>
    struct UndoEntry;
    struct UndoGroup;
    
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

    enum class SceneCopyResult : U8
    {
        FAILED = 0,
        SAVED,
        OUTDATED, ///< Saved but not opened: the scene was edited meanwhile
        COUNT
    };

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
        friend class Attorney::EditorNodeCreator;
        friend class Attorney::EditorTerrainEditor;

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
            DayNight,
            Material,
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
            ImVec2 _scaledMousePos{ 0.f, 0.f }; ///< In the display size of the gizmo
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
        /// Gets every key event, also while the editor is closed or locked out of the input
        void trackKey( const Input::KeyEvent& key ) noexcept;
        /// Key routing only, for key events that arrive while the editor is closed or locked out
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
        void registerUndoGroup( const UndoGroup& group );

        [[nodiscard]] bool unsavedSceneChanges() const noexcept { return _sceneEdits != _savedSceneEdits; }
        [[nodiscard]] inline bool inEditMode() const noexcept;
        [[nodiscard]] Camera* editingCamera() const noexcept
        {
            return inEditMode() ? _editorCamera : nullptr;
        }
        void syncLinkedCameras( const Camera& view );
        void onPlayerAdded( PlayerIndex idx ) noexcept;
        void onPlayerRemoved( PlayerIndex idx, I64 nodeGUID );
        void copySceneViewCamera( bool toEditor );
        [[nodiscard]] inline bool simulationPaused() const noexcept;
        [[nodiscard]] inline SimulationState          simulationState() const noexcept;
        void                                          setSimulationState( SimulationState state );
        [[nodiscard]] inline U32  stepQueue() const noexcept;
        [[nodiscard]] inline const TransformSettings& getTransformSettings() const noexcept;
        inline void setTransformSettings( const TransformSettings& settings ) const noexcept;

        void infiniteGridAxisWidth( const F32 value ) noexcept;
        void infiniteGridScale( const F32 value ) noexcept;
        void gizmoThickness( F32 value ) noexcept;

        void showStatusMessage( std::string_view message, F32 durationMS, bool error ) const noexcept;

        [[nodiscard]] inline const RenderTargetHandle& getNodePreviewTarget() const noexcept;
        /// One pixel large. Resize it before use
        [[nodiscard]] RenderTargetHandle createPreviewTarget( std::string_view name ) const;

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
        void onWindowFocusLost();
        void onLockedOutMouseMoved(Input::MouseMoveEvent& argInOut) override;
        void onLockedOutMouseButton(Input::MouseButtonEvent& argInOut) override;
        [[nodiscard]] bool onLockedOutKey(Input::KeyEvent& argInOut) override;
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
        /// Undo and redo put back the authored values an edit replaced, not the live value it started from
        void                            onNodeTransformRestored( const SceneGraphNode&    node,
                                                                 U32                      partsMask,
                                                                 const AuthoredTransform& authored ) const;
        [[nodiscard]] AuthoredTransform authoredTransform( const SceneGraphNode& node ) const;
        [[nodiscard]] U32               simulationRun() const noexcept;
        [[nodiscard]] bool              simulationBaselineActive() const noexcept;
        [[nodiscard]] bool              modalDialogOpen() const; ///< The scene must not change meanwhile
        [[nodiscard]] bool              needsSelection() const noexcept; ///< A dialog ends when another node is selected
        [[nodiscard]] SceneGraphNode*   findSceneNode( I64 guid ) const;
        void                            onSceneDefaultEdited( SceneDefaultsField field );
        [[nodiscard]] Scene*            activeSceneOrNull() const noexcept;

        /// Moves the editor's camera to the node, or shows the whole scene for the root
        void showNode( const SceneGraphNode* sgn );
        void saveNode( const SceneGraphNode* sgn );
        void loadNode( SceneGraphNode* sgn ) const;
        void queueRemoveNode( I64 nodeGUID );
        void updateEditorFocus();
        /// The camera the scene view renders through, or nullptr if there is no such player or camera
        [[nodiscard]] const Camera* effectiveSceneViewCamera() const noexcept;
        [[nodiscard]] PlayerIndex firstPlayer() const noexcept; ///< Slot of the player whose camera Copy and Link use
        [[nodiscard]] SceneViewCamera::CameraPair sceneViewCameras() const noexcept;
        void restorePlayerCameraPose( PlayerIndex player, const CameraPose& pose );
        [[nodiscard]] bool canRestorePlayerCameraPose( PlayerIndex player ) const noexcept;
        void applyUIScale();
        void updateFocusState( ImVec2 mousePos );
        [[nodiscard]] bool isOverNodePreview( ImVec2 globalMousePos, const DisplayWindow* source ) const;
        /// A gizmo drag or a physics grab keeps the mouse until it ends
        [[nodiscard]] bool sceneGestureActive( const Input::MouseMoveEvent& event ) const;
        void sendMousePosition( ImVec2 mousePos, bool sendToGizmo = true );
        /// Closing the editor clears ImGui's mouse position, and a click or a wheel turn can come before the next move
        void restoreMousePosition();
        /// Configures the font atlas for the current DPI scale
        void createFontTexture( ImGuiIO& io );
        void updateFontTextures( ImDrawData* drawData );

        [[nodiscard]] U32 saveItemCount() const noexcept;

        [[nodiscard]] bool isDefaultScene() const noexcept;

        void unsavedSceneChanges( bool state ) noexcept;

        void postRender( RenderStage stage, const CameraSnapshot& cameraSnapshot, RenderTargetID target, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut );
        void getCommandBuffer( GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut );


        PROPERTY_R_IW( I64, previewNodeGUID, -1 );
        [[nodiscard]] SceneGraphNode* previewMeshNode() const noexcept;
        [[nodiscard]] Handle<Texture> previewTexture() const noexcept;
        PROPERTY_R_IW( bool, running, false );
        PROPERTY_R_IW( FocusedWindowState, windowFocusState );
        POINTER_R_IW( Camera, selectedCamera, nullptr );
        POINTER_R_IW( Camera, editorCamera, nullptr );
        POINTER_R_IW( Camera, nodePreviewCamera, nullptr );
        PROPERTY_R_IW( bool, nodePreviewWindowVisible, false);
        PROPERTY_RW( bool, infiniteGridEnabledScene, true );
        PROPERTY_R( F32, infiniteGridAxisWidth, Config::Editor::GRID_AXIS_WIDTH );
        PROPERTY_R( F32, infiniteGridScale, Config::Editor::GRID_SCALE );
        PROPERTY_R( F32, gizmoThickness, Config::Editor::GIZMO_THICKNESS );
        PROPERTY_R_IW( FColour3, nodePreviewBGColour );
        /// True while the preview window has a supported node to draw this frame.
        PROPERTY_R_IW( bool, nodePreviewHasNode, false );
        PROPERTY_R_IW( PreviewView, previewView, {} );
        PROPERTY_INTERNAL( bool, lockSolutionExplorer, false );
        PROPERTY_INTERNAL( bool, sceneGizmoEnabled, true );

    protected:
        void renderDrawList( ImDrawData* pDrawData, I64 bufferGUID, const Rect<I32>& targetViewport, bool editorPass, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut );

        /// Saves all new changes to the current scene and uses the provided callbacks to return progress messages. msgCallback gets called per save-step/process, finishCallback gets called once at the end
        [[nodiscard]] bool saveSceneChanges( const DELEGATE<void, std::string_view>& msgCallback, const DELEGATE<void, bool>& finishCallback );
        [[nodiscard]] bool saveSceneCopy( const SceneEntry& copy, bool openCopy, const DELEGATE<void, std::string_view>& msgCallback, const DELEGATE<void, SceneCopyResult>& finishCallback );
        [[nodiscard]] bool switchScene( const SceneEntry& scene, bool createIfNotExists = false );
        [[nodiscard]] bool openProject( const ProjectID& projectID );
        /// Returns true if the window was closed
        [[nodiscard]] bool modalTextureView( std::string_view modalName, Handle<Texture> tex, float2 dimensions, bool preserveAspect, bool useModal ) const;
        void clearNodePreview();
        /// Return true if the specified node passed frustum culling during the main render pass
        [[nodiscard]] bool isNodeInView( const SceneGraphNode& node ) const noexcept;

        /// Null until init creates the windows
        [[nodiscard]] MaterialWindow* materialWindow() const;
        [[nodiscard]] bool readyForHistory();
        void onRemoveComponent( const EditorComponent& comp ) const;
        void clearUndoForOwner( I64 ownerGUID ) const;

        [[nodiscard]] const ProjectIDs& getProjectList() const noexcept;
        [[nodiscard]] const SceneEntries& getSceneList() const noexcept;
        [[nodiscard]] LightPool& getActiveLightPool() const;
        [[nodiscard]] SceneEnvironmentProbePool* getActiveEnvProbePool() const noexcept;

        inline void toggleMemoryEditor( bool state ) noexcept;

        /// True while the scene view shows the editor's own camera and takes its input
        [[nodiscard]] bool usesEditorCamera() const noexcept;
        [[nodiscard]] bool beginCameraDrag( const Input::MouseButtonEvent& button );
        [[nodiscard]] bool endCameraDrag( const Input::MouseButtonEvent& button );
        void stopCameraDrag();
        [[nodiscard]] bool onCameraWheel( const Input::MouseMoveEvent& wheel );
        [[nodiscard]] bool onSceneViewKey( const Input::KeyEvent& key, bool flyKey );
        [[nodiscard]] bool dialogOpen() const noexcept;
        [[nodiscard]] bool onMenuKey( const Input::KeyEvent& key );
        [[nodiscard]] bool onToolKey( const Input::KeyEvent& key );
        void releaseUIKey( Input::KeyCode key );
        void updateEditorCamera( F32 deltaSeconds );
        /// Shows the selected nodes, or the whole scene if there are none
        void frameSelection();
        void frameScene();

        [[nodiscard]] bool addComponent( SceneGraphNode* selection, ComponentType newComponentType ) const;
        [[nodiscard]] bool addComponent( const Selections& selections, ComponentType newComponentType ) const;
        [[nodiscard]] bool removeComponent( SceneGraphNode* selection, ComponentType newComponentType ) const;
        [[nodiscard]] bool removeComponent( const Selections& selections, ComponentType newComponentType ) const;

        GPUVertexBuffer* getOrCreateIMGUIBuffer( I64 bufferGUID, U32 maxVertices, U32 maxIndices, GFX::MemoryBarrierCommand& memCmdInOut );
        void initBasicImGUIState(ImGuiIO& io, ImGuiPlatformIO& platform_io, bool enableViewportSupport, string& clipboardStringBuffer) noexcept;

    protected:
        I64 _framedPreviewGUID{ -1 };
        bool _previewLayoutInitialized{ false };
        bool _materialPreviewTurn{ false }; ///< Two previews take turns. The last one was the material's

    private:
        Time::ProfileTimer& _editorUpdateTimer;
        Time::ProfileTimer& _editorRenderTimer;

        MenuBar_uptr             _menuBar;
        StatusBar_uptr           _statusBar;
        EditorOptionsWindow_uptr _optionsWindow;
        UndoManager_uptr         _undoManager;
        NodeCreator_uptr         _nodeCreator;
        TerrainEditor_uptr       _terrainEditor;
        TerrainWidget_uptr       _terrainWidget;
        AddNodeMenu_uptr         _addNodeMenu;
        Gizmo_uptr               _gizmo ;
        EditorCameraControl      _cameraControl;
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
        U32            _cameraDragButtons = 0u; ///< Mouse buttons whose release belongs to a camera drag, as it took the press
        F32            _queuedDPIValue = -1.f;
        F32            _monitorDPIScale = 1.f;
        F32            _appliedEffectiveScale = -1.f;
        I32            _uiScalePercent = EditorUIScale::DEFAULT_PERCENT;
        KeyRouting     _keyRouting{};
        PreviewMouseRouting _previewMouse{};
        F32            _frameSceneSeconds = 0.f; ///< Time left in which the camera follows the bounds of a scene that was just opened
        I32            _currentTheme = EditorTheme::SYSTEM;
        I32            _appliedTheme = -1;
        std::atomic<SDL_SystemTheme> _systemTheme{ SDL_SYSTEM_THEME_UNKNOWN };
        SimulationState _simulationState             = SimulationState::STOPPED;
        bool            _simulationStopStatusPending = false;
        bool            _canSaveSettings             = false;
        mutable bool    _themeEdited                 = false; ///< Theme changed in this editor since the last save or load
        bool           _showSampleWindow = false;
        bool           _showOptionsWindow = false;
        bool           _showMemoryEditor = false;
        bool           _resetLayout = false;
        bool           _isScenePaused = false;
        bool           _gridSettingsDirty = true;
        bool           _mouseCaptured = false;
        bool           _cameraLinkEnabled = false;
        std::optional<bool> _queueToggle;
        CircularBuffer<SceneEntry, 10> _recentSceneList;
        CameraSnapshot _render2DSnapshot;
        RenderTargetHandle _nodePreviewRTHandle{};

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

            static void OnNodeTransformRestored( const Editor&            editor,
                                                 const SceneGraphNode&    node,
                                                 const U32                partsMask,
                                                 const AuthoredTransform& authored )
            {
                editor.onNodeTransformRestored( node, partsMask, authored );
            }

            [[nodiscard]] static AuthoredTransform GetAuthoredTransform( const Editor&         editor,
                                                                         const SceneGraphNode& node )
            {
                return editor.authoredTransform( node );
            }

            [[nodiscard]] static U32 SimulationRun( const Editor& editor ) noexcept
            {
                return editor.simulationRun();
            }

            [[nodiscard]] static bool SimulationBaselineActive( const Editor& editor ) noexcept
            {
                return editor.simulationBaselineActive();
            }

            [[nodiscard]] static bool ModalDialogOpen( const Editor& editor )
            {
                return editor.modalDialogOpen();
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

            [[nodiscard]] static SceneViewCamera::CameraPair SceneViewCameras( const Editor& editor ) noexcept
            {
                return editor.sceneViewCameras();
            }

            [[nodiscard]] static bool IsCameraLinkEnabled( const Editor& editor ) noexcept
            {
                return editor._cameraLinkEnabled;
            }

            static void SetCameraLinkEnabled( Editor& editor, const bool state ) noexcept
            {
                editor._cameraLinkEnabled = state;
                editor._frameSceneSeconds = 0.f;
            }

            static void CopySceneViewCamera( Editor& editor, const bool toEditor )
            {
                editor.copySceneViewCamera( toEditor );
            }

            static void frameScene( Editor& editor )
            {
                editor.frameScene();
            }

            [[nodiscard]] static const EditorCameraControl& cameraControl( const Editor& editor ) noexcept
            {
                return editor._cameraControl;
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

            static void showNode( Editor& editor, const SceneGraphNode* targetNode )
            {
                editor.showNode( targetNode );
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

            static void OnNodeTransformRestored( const Editor&            editor,
                                                 const SceneGraphNode&    node,
                                                 const U32                partsMask,
                                                 const AuthoredTransform& authored )
            {
                editor.onNodeTransformRestored( node, partsMask, authored );
            }

            [[nodiscard]] static AuthoredTransform GetAuthoredTransform( const Editor&         editor,
                                                                         const SceneGraphNode& node )
            {
                return editor.authoredTransform( node );
            }

            [[nodiscard]] static U32 SimulationRun( const Editor& editor ) noexcept
            {
                return editor.simulationRun();
            }

            [[nodiscard]] static bool SimulationBaselineActive( const Editor& editor ) noexcept
            {
                return editor.simulationBaselineActive();
            }

            [[nodiscard]] static MaterialWindow* materialWindow( const Editor& editor )
            {
                return editor.materialWindow();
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
                editor._themeEdited  = editor._themeEdited || editor._currentTheme != newTheme;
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
                editor._themeEdited  = editor._themeEdited || editor._currentTheme != theme;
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

            [[nodiscard]] static const auto& dockedWindows( const Editor& editor ) noexcept
            {
                return editor._dockedWindows;
            }

            static void resetLayout( Editor& editor ) noexcept
            {
                editor._resetLayout = true;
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

            [[nodiscard]] static bool saveSceneCopy( Editor& editor, const SceneEntry& copy, const bool openCopy, const DELEGATE<void, std::string_view>& msgCallback, const DELEGATE<void, SceneCopyResult>& finishCallback )
            {
                return editor.saveSceneCopy( copy, openCopy, msgCallback, finishCallback );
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

            [[nodiscard]] static NodeCreator& nodeCreator( Editor& editor ) noexcept
            {
                return *editor._nodeCreator;
            }

            [[nodiscard]] static AddNodeMenu& addNodeMenu( Editor& editor ) noexcept
            {
                return *editor._addNodeMenu;
            }

            [[nodiscard]] static TerrainWidget& terrainWidget( Editor& editor ) noexcept
            {
                return *editor._terrainWidget;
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
            friend class Divide::MaterialWindow;
            friend class Divide::NodePreviewWindow;
            friend class Divide::EditorOptionsWindow;
            friend class Divide::ContentExplorerWindow;
            friend class Divide::SolutionExplorerWindow;
        };

        class EditorNodeCreator
        {
            [[nodiscard]] static Scene* activeScene( const Editor& editor ) noexcept
            {
                return editor.activeSceneOrNull();
            }

            [[nodiscard]] static const Camera* sceneViewCamera( const Editor& editor ) noexcept
            {
                return editor.effectiveSceneViewCamera();
            }

            [[nodiscard]] static bool needsSelection( const Editor& editor ) noexcept
            {
                return editor.needsSelection();
            }

            static void clearSelectedCamera( Editor& editor ) noexcept
            {
                editor.selectedCamera( nullptr );
            }

            static void onNodeTransformEdited( const Editor& editor, const SceneGraphNode& node )
            {
                editor.onNodeTransformEdited( node, to_base( TransformType::ALL ) );
            }

            static void registerUnsavedSceneChanges( Editor& editor ) noexcept
            {
                editor.unsavedSceneChanges( true );
            }

            friend class Divide::NodeCreator;
        };

        class EditorTerrainEditor
        {
            [[nodiscard]] static Scene* activeScene( const Editor& editor ) noexcept
            {
                return editor.activeSceneOrNull();
            }

            static void registerUnsavedSceneChanges( Editor& editor ) noexcept
            {
                editor.unsavedSceneChanges( true );
            }

            friend class Divide::TerrainEditor;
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
