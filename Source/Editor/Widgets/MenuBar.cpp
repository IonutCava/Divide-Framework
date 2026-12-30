// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/MenuBar.h"
#include "Editor/Headers/Utils.h"
#include "Editor/Widgets/Headers/ImGuiExtensions.h"
#include "Utility/Headers/Localization.h"

#include "Core/Headers/Kernel.h"
#include "Core/Headers/Application.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/DisplayManager.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Headers/RenderSmokeTest.h"
#include "Core/Resources/Headers/ResourceCache.h"

#include "Editor/Headers/Editor.h"
#include "Editor/Headers/EditorAppearance.h"

#include "Managers/Headers/ProjectManager.h"

#include "Geometry/Shapes/Predefined/Headers/Box3D.h"
#include "Geometry/Shapes/Predefined/Headers/Sphere3D.h"
#include "Geometry/Shapes/Predefined/Headers/Quad3D.h"
#include "Geometry/Shapes/Headers/Mesh.h"
#include "Platform/Audio/Headers/SFXDevice.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/GFXRTPool.h"
#include "Platform/Video/Textures/Headers/Texture.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Rendering/Headers/Renderer.h"
#include "Rendering/PostFX/Headers/PostFX.h"
#include "Rendering/PostFX/Headers/PreRenderOperator.h"
#include "Rendering/Lighting/Headers/LightPool.h"

#include "GUI/Headers/GUI.h"

#include "Graphs/Headers/SceneGraph.h"
#include "Scenes/Headers/SceneEnvironmentProbePool.h"

#include "ECS/Components/Headers/EnvironmentProbeComponent.h"
#include "ECS/Systems/Headers/ECSManager.h"

#include "ECS/Systems/Headers/AnimationSystem.h"
#include "Geometry/Material/Headers/Material.h"
#include "Geometry/Material/Headers/MaterialEnums.h"

#include <imgui_internal.h>
#include <IconsForkAwesome.h>
#include <ECS/SystemManager.h>

namespace Divide
{
    namespace
    {
        constexpr const char* COPYRIGHT_TEXT = "Copyright (c) 2018-2026 DIVIDE-Studio";

        template<size_t N, typename... Args>
        const char* FormatInto( char( &buffer )[N], fmt::format_string<Args...> format, Args&&... args )
        {
            const auto result = fmt::format_to_n( buffer, N - 1u, format, FWD( args )... );
            *result.out = '\0';
            return buffer;
        }

        void DrawRenderGPUMenu( Configuration& config )
        {
            const GPUSelectionState& selection = GFXDevice::GetGPUSelection();
            if ( selection._adapters.empty() )
            {
                ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_GPU_VULKAN_ONLY" ), "", false, false );
                return;
            }

            const std::span<const GPUAdapterInfo> adapters{ selection._adapters.data(), selection._adapters.size() };
            const GPUAdapterChoice saved = PickGPUAdapter( adapters,
                                                           std::string_view{ config.runtime.preferredGPU.c_str() },
                                                           std::string_view{ config.runtime.preferredGPUName.c_str() } );
            const bool automaticSaved = saved._outcome == GPUPreferenceOutcome::AUTOMATIC;
            const bool savedMatched = saved._outcome == GPUPreferenceOutcome::MATCHED_UUID || saved._outcome == GPUPreferenceOutcome::MATCHED_NAME;

            ImGui::TextDisabled( "%s", LOCALE_TEXT( "EDITOR_MENU_GPU_APPLIES_RESTART" ) );
            const bool startupChoiceStillSaved = selection._preferredUUID == config.runtime.preferredGPU &&
                                                 selection._preferredName == config.runtime.preferredGPUName;
            if ( startupChoiceStillSaved && !GPUPreferenceHonoured( selection._outcome ) )
            {
                ImGui::TextColored( Util::ThemeColours::Current()._danger,
                                    LOCALE_TEXT( "EDITOR_MENU_GPU_SAVED_NOT_USED" ),
                                    selection._preferredName.empty() ? selection._preferredUUID.c_str() : selection._preferredName.c_str(),
                                    Names::gpuPreferenceOutcome[to_base( selection._outcome )] );
            }
            if ( saved._index != selection._activeIndex )
            {
                ImGui::TextColored( Util::ThemeColours::Current()._paused, "%s", LOCALE_TEXT( "EDITOR_MENU_GPU_RESTART_SWITCH" ) );
            }
            ImGui::Separator();

            const char* automaticName = selection._automaticIndex < adapters.size() ? adapters[selection._automaticIndex]._name.c_str() : LOCALE_TEXT( "EDITOR_MENU_GPU_NONE" );
            if ( ImGui::MenuItem( Util::StringFormat( LOCALE_TEXT( "EDITOR_MENU_GPU_AUTOMATIC" ), automaticName ).c_str(), "", automaticSaved ) )
            {
                GFXDevice::SetPreferredGPU( config, nullptr );
            }

            for ( size_t i = 0u; i < adapters.size(); ++i )
            {
                const GPUAdapterInfo& adapter = adapters[i];
                const string displayLabel = Util::StringFormat( LOCALE_TEXT( "EDITOR_MENU_GPU_ADAPTER_LABEL" ),
                                                                adapter._name.c_str(),
                                                                Names::gpuAdapterType[to_base( adapter._type )],
                                                                to_F32( adapter._deviceLocalBytes / ( 1024u * 1024u ) ) / 1024.f,
                                                                i == selection._activeIndex ? LOCALE_TEXT( "EDITOR_MENU_GPU_ACTIVE_SUFFIX" ) : "" );
                const string label = Util::StringFormat( "{}##gpu{}", displayLabel.c_str(), i );
                if ( ImGui::MenuItem( label.c_str(), "", savedMatched && saved._index == i, adapter.supported() ) )
                {
                    GFXDevice::SetPreferredGPU( config, &adapter );
                }
                if ( !adapter.supported() && ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
                {
                    ImGui::SetTooltip( LOCALE_TEXT( "EDITOR_MENU_GPU_UNSUPPORTED" ),
                                       Names::gpuAdapterSupport[to_base( adapter._support )],
                                       adapter._supportDetail.empty() ? "" : " - ",
                                       adapter._supportDetail.c_str() );
                }
            }
        }

        I64 DefaultObjectIndex = 0u;
        SceneGraphNodeDescriptor g_nodeDescriptor;

        struct SaveSceneParams
        {
            moodycamel::ConcurrentQueue<string> _messages; // Filled by the save task
            string _saveMessage = "";
            U32 _saveElementCount = 0u;
            U32 _saveProgress = 0u;
            bool _closePopup = false;
        } g_saveSceneParams;

        [[nodiscard]] const char* SceneCopyNameBlockedReason( const Project& project, const std::string_view name )
        {
            if ( name.empty() )
            {
                return LOCALE_TEXT( "EDITOR_MENU_SCENE_MUST_BE_NAMED" );
            }
            const auto sameName = [name]( const Str<256>& other ) { return Util::CompareIgnoreCase( name, other.c_str() ); };
            const vector<Str<256>> codedScenes = project.scenePool().customCodeScenes( false );
            if ( sameName( Config::DEFAULT_SCENE_NAME ) || sameName( Config::DELETED_FOLDER_NAME ) || std::ranges::any_of( codedScenes, sameName ) )
            {
                return LOCALE_TEXT( "EDITOR_MENU_SCENE_NAME_RESERVED" );
            }
            if ( !Project::IsValidSceneName( name ) )
            {
                return LOCALE_TEXT( "EDITOR_MENU_SCENE_NAME_INVALID" );
            }
            if ( project.isSceneNameTaken( name ) )
            {
                return LOCALE_TEXT( "EDITOR_MENU_SCENE_NAME_TAKEN" );
            }
            return nullptr;
        }

        /// The code of a scene is found by the scene's name, so a copy goes without it
        [[nodiscard]] const char* SceneCopyWarning( const Project& project )
        {
            const Str<256>& name = project.getActiveScene()->entry()._name;
            const vector<Str<256>> codedScenes = project.scenePool().customCodeScenes( false );
            if ( std::ranges::find( codedScenes, name ) != codedScenes.end() )
            {
                return LOCALE_TEXT( "EDITOR_MENU_SCENE_COPY_CPP_WARNING" );
            }
            if ( std::ranges::any_of( project.getSceneEntries(), [&name]( const SceneEntry& entry )
                 {
                     return entry._scriptEnabled && entry._name == name;
                 } ) )
            {
                return LOCALE_TEXT( "EDITOR_MENU_SCENE_COPY_SCRIPT_WARNING" );
            }
            return nullptr;
        }

        const char* EdgeMethodName( const PreRenderBatch::EdgeDetectionMethod method )
        {
            switch ( method )
            {
                case PreRenderBatch::EdgeDetectionMethod::Depth:  return LOCALE_TEXT( "EDITOR_MENU_EDGE_DEPTH" );
                case PreRenderBatch::EdgeDetectionMethod::Luma:   return LOCALE_TEXT( "EDITOR_MENU_EDGE_LUMA" );
                case PreRenderBatch::EdgeDetectionMethod::Colour: return LOCALE_TEXT( "EDITOR_MENU_EDGE_COLOUR" );
                case PreRenderBatch::EdgeDetectionMethod::COUNT:  break;
                default: break;
            }
            return LOCALE_TEXT( "EDITOR_COMMON_UNKNOWN" );
        }
    }


    MenuBar::MenuBar( PlatformContext& context, const bool mainMenu )
        : PlatformContextComponent( context )
        , _isMainMenu( mainMenu )
    {
    }

    MenuBar::~MenuBar()
    {
        DestroyResource( _logoIcon );
    }

    void MenuBar::draw( const bool readOnly, const bool optionsOpen )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GUI );

        const ImGuiContext& imguiContext = Attorney::EditorGeneralWidget::getImGuiContext( _context.editor(), Editor::ImGuiContextType::Editor );
        const bool modifierPressed = imguiContext.IO.KeyShift;
        _titleDragArea = {};
        run( std::exchange( _queuedCommand, Command::NONE ) );

        if ( readOnly )
        {
            ImGui::BeginDisabled();
        }

        // The bar is a title band: BeginMainMenuBar sizes it from this padding, menu contents keep the normal padding.
        ImGui::PushStyleVar( ImGuiStyleVar_FramePadding, ImVec2( ImGui::GetStyle().FramePadding.x, ImGui::GetFontSize() * 1.2f ) );
        const bool menuBarOpen = ImGui::BeginMainMenuBar();
        ImGui::PopStyleVar();
        if ( menuBarOpen )
        {
            drawTitleBand();
            drawFileMenu( modifierPressed );
            drawEditMenu( modifierPressed );
            drawProjectMenu( modifierPressed );
            drawObjectMenu( modifierPressed );
            drawToolsMenu( modifierPressed );
            drawPostFXMenu( modifierPressed );
            drawDebugMenu( modifierPressed );
            drawWindowsMenu( modifierPressed );
            drawHelpMenu( modifierPressed );
            drawTitleBandControls( readOnly, optionsOpen );

            ImGui::EndMainMenuBar();

            for ( vector<Handle<Texture>>::iterator it = std::begin( _previewTextures ); it != std::end( _previewTextures ); )
            {
                if ( Get( *it ) == nullptr )
                {
                    // Its render target was resized or released
                    it = _previewTextures.erase( it );
                    continue;
                }
                if ( Attorney::EditorGeneralWidget::modalTextureView( _context.editor(), Util::StringFormat( LOCALE_TEXT( "EDITOR_POSTFX_IMAGE_PREVIEW_TITLE" ), Get(*it)->resourceName().c_str() ).c_str(), *it, float2( 512, 512 ), true, false ) )
                {
                    it = _previewTextures.erase( it );
                }
                else
                {
                    ++it;
                }
            }

            drawAboutDialog();

            if ( _closePopup )
            {
                const Str<256> popupTitle = ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_MENU_POPUP_CONFIRM_CLOSE" ), "Confirm Close" );
                Util::OpenCenteredPopup( popupTitle.c_str() );

                if ( ImGui::BeginPopupModal( popupTitle.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize ) )
                {
                    ImGui::TextUnformatted( LOCALE_TEXT( "EDITOR_MENU_CLOSE_CONFIRM_BODY" ) );
                    ImGui::Separator();

                    if ( Util::CancelButton( LOCALE_TEXT( "EDITOR_COMMON_CANCEL" ), ImVec2( 120, 0 ) ) )
                    {
                        ImGui::CloseCurrentPopup();
                        _closePopup = false;
                    }
                    ImGui::SetItemDefaultFocus();
                    ImGui::SameLine();
                    if ( Util::DangerButton( LOCALE_TEXT( "EDITOR_COMMON_YES" ), ImVec2( 120, 0 ) ) )
                    {

                        ImGui::CloseCurrentPopup();
                        _closePopup = false;
                        _context.editor().toggle( false );
                    }
                    ImGui::EndPopup();
                }
            }

            if ( !_errorMsg.empty() )
            {
                const Str<256> popupTitle = ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_MENU_POPUP_ERROR" ), "Error!" );
                Util::OpenCenteredPopup( popupTitle.c_str() );
                if ( ImGui::BeginPopupModal( popupTitle.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize ) )
                {
                    ImGui::TextUnformatted( _errorMsg.c_str() );
                    if ( ImGui::Button( LOCALE_TEXT( "EDITOR_COMMON_OK" ) ) )
                    {
                        ImGui::CloseCurrentPopup();
                        _errorMsg.clear();
                    }
                    ImGui::EndPopup();
                }
            }

            if ( _newScenePopup )
            {
                const Str<256> popupTitle = ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_MENU_POPUP_NEW_SCENE" ), "Create New Scene" );
                Util::OpenCenteredPopup( popupTitle.c_str() );
                if ( ImGui::BeginPopupModal( popupTitle.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize ) )
                {
                    static char buf[256];
                    ImGui::TextUnformatted( LOCALE_TEXT( "EDITOR_MENU_NEW_SCENE_WARNING" ) );
                    ImGui::TextUnformatted( LOCALE_TEXT( "EDITOR_MENU_NEW_SCENE_NAME" ) ); ImGui::SameLine();
                    if ( Util::InputText( "##New Scene Name:", &buf[0], 254 ) )
                    {

                    }
                    ImGui::Separator();
                    if ( Util::CancelButton( LOCALE_TEXT( "EDITOR_COMMON_CANCEL" ), ImVec2( 120, 0 ) ) )
                    {
                        ImGui::CloseCurrentPopup();
                        _newScenePopup = false;
                    }
                    ImGui::SetItemDefaultFocus();
                    ImGui::SameLine();
                    if ( Util::ConfirmButton( LOCALE_TEXT( "EDITOR_COMMON_CREATE" ), ImVec2( 120, 0 ) ) )
                    {
                        ImGui::CloseCurrentPopup();
                        _newScenePopup = false;
                        SceneEntry newScene;
                        newScene._name = buf;

                        if ( newScene._name.empty() )
                        {
                            _errorMsg.append( LOCALE_TEXT( "EDITOR_MENU_ERR_SCENE_UNNAMED" ) );
                            _errorMsg.push_back( '\n' );
                        }
                        else if ( !Util::CompareIgnoreCase( newScene._name.c_str(), Config::DEFAULT_SCENE_NAME ) )
                        {
                            if ( !Attorney::EditorGeneralWidget::switchScene( _context.editor(), newScene, true ) )
                            {
                                _errorMsg.append( LOCALE_TEXT( "EDITOR_MENU_ERR_SCENE_CREATE_FAILED" ) );
                                _errorMsg.push_back( '\n' );
                            }
                        }
                        else
                        {
                            _errorMsg.append( LOCALE_TEXT( "EDITOR_MENU_ERR_SCENE_NAME_RESERVED" ) );
                            _errorMsg.push_back( '\n' );
                        }
                    }
                    ImGui::EndPopup();
                }
            }

            if ( _saveSceneAsPopup )
            {
                const Str<256> popupTitle = ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_MENU_POPUP_SAVE_SCENE_AS" ), "Save Scene As ..." );
                Util::OpenCenteredPopup( popupTitle.c_str() );
                if ( ImGui::BeginPopupModal( popupTitle.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize ) )
                {
                    static char s_name[256];
                    static string s_warning{};
                    static string s_nameProblem{};

                    const Project& project = *_context.kernel().projectManager()->activeProject();
                    const bool appearing = ImGui::IsWindowAppearing();
                    if ( appearing )
                    {
                        s_name[0] = '\0';
                        const char* const warning = SceneCopyWarning( project );
                        s_warning = warning != nullptr ? warning : "";
                        ImGui::SetKeyboardFocusHere();
                    }
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted( LOCALE_TEXT( "EDITOR_COMMON_NAME" ) );
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth( ImGui::GetFontSize() * 25.f );
                    if ( Util::InputText( "##Name", s_name, sizeof( s_name ) ) || appearing )
                    {
                        const char* const problem = SceneCopyNameBlockedReason( project, s_name );
                        s_nameProblem = problem != nullptr ? problem : "";
                    }
                    ImGui::PushTextWrapPos( ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x );
                    if ( !s_nameProblem.empty() && s_name[0] != '\0' )
                    {
                        ImGui::TextColored( Util::ThemeColours::Current()._danger, "%s", s_nameProblem.c_str() );
                    }
                    const bool toggled = ImGui::Checkbox( LOCALE_TEXT( "EDITOR_MENU_OPEN_THE_COPY" ), &_openSceneCopy );
                    if ( !s_warning.empty() )
                    {
                        ImGui::TextUnformatted( s_warning.c_str() );
                    }
                    ImGui::PopTextWrapPos();
                    ImGui::Separator();

                    const bool cancelled = Util::CancelButton( LOCALE_TEXT( "EDITOR_COMMON_CANCEL" ), ImVec2( 120, 0 ) ) || ImGui::IsKeyPressed( ImGuiKey_Escape );
                    ImGui::SameLine();
                    ImGui::BeginDisabled( !s_nameProblem.empty() );
                    const bool pressedEnter = ImGui::IsKeyPressed( ImGuiKey_Enter, false ) || ImGui::IsKeyPressed( ImGuiKey_KeypadEnter, false );
                    const bool saveClicked = Util::ConfirmButton( LOCALE_TEXT( "EDITOR_COMMON_SAVE" ), ImVec2( 120, 0 ) );
                    const bool confirmed = ( saveClicked || ( pressedEnter && !toggled ) ) && s_nameProblem.empty() && !cancelled;
                    ImGui::EndDisabled();
                    if ( cancelled || confirmed )
                    {
                        ImGui::CloseCurrentPopup();
                        _saveSceneAsPopup = false;
                    }
                    if ( confirmed )
                    {
                        const SceneEntry copy{ ._name = s_name };
                        saveAndDrawModalPopup( &copy );
                    }

                    ImGui::EndPopup();
                }
            }

            if ( _quitPopup )
            {
                if ( readOnly )
                {
                    ImGui::EndDisabled();
                }

                const Str<256> popupTitle = ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_MENU_POPUP_CONFIRM_QUIT" ), "Confirm Quit" );
                Util::OpenCenteredPopup( popupTitle.c_str() );
                if ( ImGui::BeginPopupModal( popupTitle.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize ) )
                {
                    const bool unsaved = Attorney::EditorGeneralWidget::hasUnsavedSceneChanges( _context.editor() );
                    ImGui::TextUnformatted( unsaved ? LOCALE_TEXT( "EDITOR_MENU_QUIT_CONFIRM_UNSAVED" ) : LOCALE_TEXT( "EDITOR_MENU_QUIT_CONFIRM" ) );
                    ImGui::NewLine();
                    static bool clearCache = false;
                    // Quitting stays allowed while the editor is read-only; deleting the cache does not
                    ImGui::BeginDisabled( readOnly );
                    ImGui::Checkbox( LOCALE_TEXT( "EDITOR_MENU_CLEAR_CACHE" ), &clearCache );
                    ImGui::EndDisabled();
                    ImGui::NewLine();
                    ImGui::Separator();

                    if ( Util::CancelButton( LOCALE_TEXT( "EDITOR_COMMON_CANCEL" ), ImVec2( 120, 0 ) ) )
                    {
                        ImGui::CloseCurrentPopup();
                        _quitPopup = false;
                    }
                    ImGui::SetItemDefaultFocus();
                    ImGui::SameLine();
                    if ( unsaved ? Util::DangerButton( LOCALE_TEXT( "EDITOR_COMMON_YES" ), ImVec2( 120, 0 ) ) : Util::ConfirmButton( LOCALE_TEXT( "EDITOR_COMMON_YES" ), ImVec2( 120, 0 ) ) )
                    {
                        ImGui::CloseCurrentPopup();
                        _quitPopup = false;
                        RenderSmokeTest::RecordUserQuit();
                        context().app().RequestShutdown( clearCache && !readOnly );
                    }
                    ImGui::EndPopup();
                }

                if ( readOnly )
                {
                    ImGui::BeginDisabled();
                }
            }
            if ( _restartPopup )
            {
                const Str<256> popupTitle = ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_MENU_POPUP_CONFIRM_RESTART" ), "Confirm Restart" );
                Util::OpenCenteredPopup( popupTitle.c_str() );
                if ( ImGui::BeginPopupModal( popupTitle.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize ) )
                {
                    const bool unsaved = Attorney::EditorGeneralWidget::hasUnsavedSceneChanges( _context.editor() );
                    ImGui::TextUnformatted( unsaved ? LOCALE_TEXT( "EDITOR_MENU_RESTART_CONFIRM_UNSAVED" ) : LOCALE_TEXT( "EDITOR_MENU_RESTART_CONFIRM" ) );
                    ImGui::NewLine();
                    static bool clearCache = false;
                    ImGui::Checkbox( LOCALE_TEXT( "EDITOR_MENU_CLEAR_CACHE" ), &clearCache );
                    ImGui::NewLine();
                    ImGui::Separator();

                    if ( Util::CancelButton( LOCALE_TEXT( "EDITOR_COMMON_CANCEL" ), ImVec2( 120, 0 ) ) )
                    {
                        ImGui::CloseCurrentPopup();
                        _restartPopup = false;
                    }
                    ImGui::SetItemDefaultFocus();
                    ImGui::SameLine();
                    if ( unsaved ? Util::DangerButton( LOCALE_TEXT( "EDITOR_COMMON_YES" ), ImVec2( 120, 0 ) ) : Util::ConfirmButton( LOCALE_TEXT( "EDITOR_COMMON_YES" ), ImVec2( 120, 0 ) ) )
                    {
                        ImGui::CloseCurrentPopup();
                        _restartPopup = false;
                        context().app().RequestRestart(clearCache);
                    }
                    ImGui::EndPopup();
                }
            }
            if ( _savePopup )
            {
                const Str<256> popupTitle = ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_MENU_POPUP_SAVING_SCENE" ), "Saving Scene" );
                Util::OpenCenteredPopup( popupTitle.c_str() );
                if ( ImGui::BeginPopupModal( popupTitle.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize ) )
                {
                    while ( g_saveSceneParams._messages.try_dequeue( g_saveSceneParams._saveMessage ) )
                    {
                        ++g_saveSceneParams._saveProgress;
                    }

                    constexpr U32 maxSize = 40u;
                    const U32 ident = MAP( g_saveSceneParams._saveProgress, 0u, g_saveSceneParams._saveElementCount, 0u, maxSize - 5u /*overestimate a bit*/ );

                    const bool openingCopy = _context.kernel().projectManager()->activeProject()->sceneSwitchPending();
                    ImGui::Text( "%s\n\n%s", openingCopy ? LOCALE_TEXT( "EDITOR_MENU_OPENING_COPY" ) : LOCALE_TEXT( "EDITOR_MENU_SAVING_SCENE_HEADER" ), g_saveSceneParams._saveMessage.c_str() );
                    ImGui::Separator();

                    string progress;
                    for ( U32 i = 0u; i < maxSize; ++i )
                    {
                        progress.append( i < ident ? "~" : " " );
                    }
                    ImGui::Text( "[%s]", progress.c_str() );
                    ImGui::Separator();

                    if ( g_saveSceneParams._closePopup && !openingCopy )
                    {
                        _savePopup = false;
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::EndPopup();
                }
            }

            static F32 sphereRadius = 1.f;
            static U32 resolution = 16u;
            static float3 sides{ 1.f, 1.f, 1.f };
            static bool doubleSided = true;

            const auto createPrimitive = [&]()
            {
                Scene* activeScene = _context.kernel().projectManager()->activeProject()->getActiveScene();

                g_nodeDescriptor._componentMask = to_U32( ComponentType::TRANSFORM ) |
                    to_U32( ComponentType::BOUNDS ) |
                    to_U32( ComponentType::RIGID_BODY ) |
                    to_U32( ComponentType::RENDERING ) |
                    to_U32( ComponentType::SELECTION ) |
                    to_U32( ComponentType::NAVIGATION );
                g_nodeDescriptor._usageContext = NodeUsageContext::NODE_DYNAMIC;

                if ( g_nodeDescriptor._name.empty() )
                {
                    Util::StringFormatTo( g_nodeDescriptor._name, "Primitive_{}", DefaultObjectIndex++ );
                }

                SceneNodeHandle handle{};
                Handle<Material> materialHandle = INVALID_HANDLE<Material>;

                switch ( _newPrimitiveType )
                {
                    case SceneNodeType::TYPE_SPHERE_3D:
                    {
                        ResourceDescriptor<Sphere3D> nodeDescriptor( (g_nodeDescriptor._name + "_n").c_str() );
                        nodeDescriptor.ID( resolution );
                        nodeDescriptor.enumValue( Util::FLOAT_TO_UINT( sphereRadius ) );

                        Handle<Sphere3D> handleTmp = CreateResource( nodeDescriptor );
                        materialHandle = Get( handleTmp )->getMaterialTemplate();
                        handle = FromHandle(handleTmp);
                    } break;
                    case SceneNodeType::TYPE_BOX_3D:
                    {
                        ResourceDescriptor<Box3D> nodeDescriptor( (g_nodeDescriptor._name + "_n").c_str() );
                        nodeDescriptor.data(
                            {
                                Util::FLOAT_TO_UINT( sides.x ),
                                Util::FLOAT_TO_UINT( sides.y ),
                                Util::FLOAT_TO_UINT( sides.z )
                            }
                        );

                        const Handle<Box3D> handleTmp = CreateResource( nodeDescriptor );
                        materialHandle = Get( handleTmp )->getMaterialTemplate();
                        handle = FromHandle(handleTmp);
                    } break;
                    case SceneNodeType::TYPE_QUAD_3D:
                    {
                        ResourceDescriptor<Quad3D> nodeDescriptor( (g_nodeDescriptor._name + "_n").c_str() );

                        P32 quadMask;
                        quadMask.i = 0;
                        quadMask.b[0] = doubleSided ? 0 : 1;
                        nodeDescriptor.mask( quadMask );
                        const float3 halfSides = sides * 0.5f;
                        const Handle<Quad3D> handleTmp = CreateResource( nodeDescriptor );
                        materialHandle = Get( handleTmp )->getMaterialTemplate();
                        handle = FromHandle( handleTmp );

                        ResourcePtr<Quad3D> node = Get( handleTmp );
                        node->setCorner( Quad3D::CornerLocation::TOP_LEFT, float3( -halfSides.x, halfSides.y, 0 ) );
                        node->setCorner( Quad3D::CornerLocation::TOP_RIGHT, float3( halfSides.x, halfSides.y, 0 ) );
                        node->setCorner( Quad3D::CornerLocation::BOTTOM_LEFT, float3( -halfSides.x, -halfSides.y, 0 ) );
                        node->setCorner( Quad3D::CornerLocation::BOTTOM_RIGHT, float3( halfSides.x, -halfSides.y, 0 ) );
                    } break;

                    default:
                        DIVIDE_UNEXPECTED_CALL();
                }

                ResourcePtr<Material> mat = Get( materialHandle );
                mat->properties().shadingMode( ShadingMode::PBR_MR );
                mat->properties().baseColour( FColour4( 0.4f, 0.4f, 0.4f, 1.0f ) );
                mat->properties().roughness( 0.5f );
                mat->properties().metallic( 0.5f );
                g_nodeDescriptor._nodeHandle = handle;

                g_nodeDescriptor._persistOnReset = true;
                const SceneGraphNode* primitiveNode =
                    activeScene->sceneGraph()->getRoot()->addChildNode( g_nodeDescriptor );
                if ( primitiveNode != nullptr )
                {
                    Attorney::EditorGeneralWidget::OnNodeTransformEdited( _context.editor(),
                                                                          *primitiveNode,
                                                                          to_base( TransformType::ALL ) );
                }
                Attorney::EditorGeneralWidget::registerUnsavedSceneChanges( _context.editor() );

                _newPrimitiveType = SceneNodeType::COUNT;
            };

            if ( _newPrimitiveType != SceneNodeType::COUNT )
            {
                if ( modifierPressed )
                {
                    createPrimitive();
                }
                else
                {
                    const Str<256> popupTitle = ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_MENU_POPUP_CREATE_PRIMITIVE" ), "Create Primitive" );
                    Util::OpenCenteredPopup( popupTitle.c_str() );
                    if ( ImGui::BeginPopupModal( popupTitle.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize ) )
                    {
                        ImGui::Text( LOCALE_TEXT( "EDITOR_MENU_CREATE_PRIMITIVE_PROMPT" ), Names::sceneNodeType[to_base( _newPrimitiveType )] );
                        ImGui::Separator();

                        static char buf[64];
                        ImGui::TextUnformatted( LOCALE_TEXT( "EDITOR_COMMON_NAME_COLON" ) ); ImGui::SameLine();
                        if ( Util::InputText( "##Name:", &buf[0], 61 ) )
                        {
                            g_nodeDescriptor._name = buf;
                        }

                        switch ( _newPrimitiveType )
                        {
                            case SceneNodeType::TYPE_SPHERE_3D:
                                Util::InputFloat( LOCALE_TEXT( "EDITOR_MENU_PRIM_RADIUS" ), &sphereRadius );
                                Util::InputScalar( LOCALE_TEXT( "EDITOR_MENU_PRIM_RESOLUTION" ), ImGuiDataType_U32, &resolution );
                                break;
                            case SceneNodeType::TYPE_BOX_3D:
                                Util::DrawVec<F32, 3, false>( ImGuiDataType_Float, LOCALE_TEXT( "EDITOR_MENU_PRIM_SIDE_LENGTH" ), Util::FieldLabels, sides._v, false, false, 0.1f, 0.001f, 10000.f );
                                break;
                            case SceneNodeType::TYPE_QUAD_3D:
                                Util::DrawVec<F32, 2, false>( ImGuiDataType_Float, LOCALE_TEXT( "EDITOR_MENU_PRIM_SIDE_LENGTH" ), Util::FieldLabels, sides._v, false, false, 0.1f, 0.001f, 10000.f );
                                ImGui::Checkbox( LOCALE_TEXT( "EDITOR_MENU_PRIM_DOUBLE_SIDED" ), &doubleSided );
                                break;
                            default: break;
                        }
                        if ( Util::CancelButton( LOCALE_TEXT( "EDITOR_COMMON_CANCEL" ), ImVec2( 120, 0 ) ) )
                        {
                            ImGui::CloseCurrentPopup();
                            _newPrimitiveType = SceneNodeType::COUNT;
                        }
                        ImGui::SetItemDefaultFocus();
                        ImGui::SameLine();
                        const bool simulationPlaying = _context.editor().simulationState() == SimulationState::PLAYING;
                        ImGui::BeginDisabled( g_nodeDescriptor._name.empty() || simulationPlaying );
                        const bool confirmed = Util::ConfirmButton( LOCALE_TEXT( "EDITOR_COMMON_CREATE" ), ImVec2( 120, 0 ) );
                        ImGui::EndDisabled();
                        if ( simulationPlaying && ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
                        {
                            ImGui::SetTooltip( "%s", LOCALE_TEXT( "EDITOR_SE_TIP_ADD_SIM_PLAYING" ) );
                        }
                        if ( confirmed )
                        {
                            createPrimitive();
                            ImGui::CloseCurrentPopup();
                            _newPrimitiveType = SceneNodeType::COUNT;
                        }

                        std::memset( buf, 0, 64 * sizeof( char ) );
                        ImGui::EndPopup();
                    }
                }
            }

            if ( _debugObject != DebugObject::COUNT )
            {
                spawnDebugObject( _debugObject, modifierPressed );
                _debugObject = DebugObject::COUNT;
            }
        }

        if (readOnly)
        {
            ImGui::EndDisabled();
        }
    }

    void MenuBar::run( const Command command )
    {
        const bool unsavedChanges = Attorney::EditorGeneralWidget::hasUnsavedSceneChanges( _context.editor() );
        const bool isDefaultScene = Attorney::EditorGeneralWidget::isDefaultScene( _context.editor() );

        switch ( command )
        {
            case Command::NEW_SCENE:
            {
                if ( unsavedChanges && !isDefaultScene )
                {
                    saveAndDrawModalPopup();
                }
                _newScenePopup = true;
            } break;
            case Command::SAVE_SCENE:
            {
                if ( isDefaultScene )
                {
                    _saveSceneAsPopup = true;
                }
                else if ( unsavedChanges )
                {
                    saveAndDrawModalPopup();
                }
                else
                {
                    Attorney::EditorGeneralWidget::showStatusMessage( _context.editor(), LOCALE_TEXT( "EDITOR_MENU_NO_CHANGES_TO_SAVE" ), Time::SecondsToMilliseconds<F32>( 3.f ), false );
                }
            } break;
            case Command::SAVE_SCENE_AS: _saveSceneAsPopup = true; break;
            default: break;
        }
    }

    void MenuBar::saveAndDrawModalPopup( const SceneEntry* copy )
    {
        g_saveSceneParams._saveMessage.clear();
        g_saveSceneParams._closePopup = false;
        g_saveSceneParams._saveProgress = 0u;
        g_saveSceneParams._saveElementCount = Attorney::EditorGeneralWidget::saveItemCount( _context.editor() );

        const auto messageCbk = []( const std::string_view msg )
        {
            g_saveSceneParams._messages.enqueue( string{ msg } );
        };

        const auto showResult = [this]( const string& message, const bool success )
        {
            Attorney::EditorGeneralWidget::showStatusMessage( _context.editor(), message, Time::SecondsToMilliseconds<F32>( 6 ), !success );
            g_saveSceneParams._closePopup = true;
        };
        const auto closeDialog = [showResult]( const bool success )
        {
            showResult( success ? LOCALE_TEXT( "EDITOR_MENU_SAVE_SUCCESS" ) : LOCALE_TEXT( "EDITOR_MENU_SAVE_FAILED" ), success );
        };
        const auto closeCopyDialog = [showResult, closeDialog]( const SceneCopyResult result )
        {
            if ( result == SceneCopyResult::OUTDATED )
            {
                showResult( LOCALE_TEXT( "EDITOR_MENU_SAVE_COPY_OUTDATED" ), false );
            }
            else
            {
                closeDialog( result == SceneCopyResult::SAVED );
            }
        };

        _savePopup = copy != nullptr ? Attorney::EditorGeneralWidget::saveSceneCopy( _context.editor(), *copy, _openSceneCopy, messageCbk, closeCopyDialog )
                                     : Attorney::EditorGeneralWidget::saveSceneChanges( _context.editor(), messageCbk, closeDialog );
        if ( _savePopup )
        {
            Attorney::EditorGeneralWidget::showStatusMessage( _context.editor(), LOCALE_TEXT( "EDITOR_MENU_SAVE_WAIT" ), Time::SecondsToMilliseconds<F32>( 6 ), false );
        }
        else
        {
            _errorMsg.append( LOCALE_TEXT( "EDITOR_MENU_ERR_SAVING_SCENE" ) );
            _errorMsg.push_back( '\n' );
        }
    }


    // Draws the state-coloured gradient and the logo (an About shortcut), then places the menu labels on the band's top row.
    void MenuBar::drawTitleBand()
    {
        if ( _logoIcon == INVALID_HANDLE<Texture> )
        {
            ResourceDescriptor<Texture> logoResource( "EditorMenuLogo" );
            logoResource.assetName( "divide.png" );
            logoResource.assetLocation( Paths::g_iconsPath );
            logoResource._propertyDescriptor._textureOptions._outputFormat = ImageTools::ImageOutputFormat::UNCOMPRESSED;
            _logoIcon = CreateResource( logoResource );
        }

        ImGuiWindow* window = ImGui::GetCurrentWindow();
        const ImRect bar = window->MenuBarRect();
        const F32 barHeight = bar.GetHeight();
        const F32 fontSize = ImGui::GetFontSize();
        ImDrawList* drawList = window->DrawList;

        using EditorTheme::TitleState;
        const bool sceneStopped = _context.kernel().projectManager()->activeProject()->getActiveScene() == nullptr;
        const TitleState state  = sceneStopped ? TitleState::STOPPED :
                                  _context.editor().simulationPaused() ? TitleState::PAUSED : TitleState::PLAYING;
        EditorTheme::DrawTitleGradient( bar.Min, bar.Max, state );

        F32 contentStart = window->DC.CursorPos.x;
        const Texture* logo = Get( _logoIcon );
        if ( logo != nullptr && logo->width() > 0u && logo->height() > 0u )
        {
            const F32 logoHeight = barHeight * 0.84f;
            const ImVec2 logoSize( logoHeight * to_F32( logo->width() ) / to_F32( logo->height() ), logoHeight );
            const ImVec2 logoPos( bar.Min.x + fontSize * 0.6f, bar.Min.y + (barHeight - logoHeight) * 0.5f );

            ImGui::SetCursorScreenPos( logoPos );
            if ( ImGui::InvisibleButton( "##AboutLogo", logoSize, ImGuiButtonFlags_EnableNav ) )
            {
                _aboutPopup = true;
            }
            const ImGuiID logoID = ImGui::GetItemID();
            const bool hovered = ImGui::IsItemHovered();
            if ( hovered )
            {
                ImGui::SetMouseCursor( ImGuiMouseCursor_Hand );
                ImGui::SetTooltip( "%s", LOCALE_TEXT( "EDITOR_MENU_ABOUT_TITLE" ) );
            }

            const bool flipImage = !ImageTools::UseUpperLeftOrigin();
            drawList->AddImage( to_TexID( _logoIcon ),
                                logoPos,
                                logoPos + logoSize,
                                ImVec2( 0.f, flipImage ? 1.f : 0.f ),
                                ImVec2( 1.f, flipImage ? 0.f : 1.f ),
                                ImGui::GetColorU32( ImVec4( 1.f, 1.f, 1.f, hovered ? 1.f : 0.9f ) ) );
            // Compact keeps the focus frame inside the item, clear of the window edge's clip
            ImGui::RenderNavCursor( ImRect( logoPos, logoPos + logoSize ), logoID, ImGuiNavRenderCursorFlags_Compact );
            contentStart = logoPos.x + logoSize.x + fontSize * 0.8f;
        }

        const F32 labelTop = bar.Min.y + fontSize * 0.55f;

        // Menu labels go on the top row.
        window->DC.CursorPos = ImVec2( contentStart, bar.Min.y );
        window->DC.CursorPosPrevLine.y = bar.Min.y;
        window->DC.CurrLineTextBaseOffset = labelTop - bar.Min.y;

        // Dear ImGui opens a menu's dropdown just below the menu bar's clip rectangle. Ending that rectangle under the label row
        // while the menus are submitted opens the dropdowns there instead of under the whole band. drawTitleBandControls restores it.
        const ImGuiStyle& style = ImGui::GetStyle();
        _menuBarClipBottom = window->ClipRect.Max.y;
        window->ClipRect.Max.y = std::min( _menuBarClipBottom, labelTop + fontSize + std::max( style.FramePadding.y, style.ItemSpacing.y * 0.5f ) );
    }

    // Drawn after the menus: the status text centred on the top row, and on a borderless window the quit button and the drag area.
    void MenuBar::drawTitleBandControls( const bool readOnly, const bool optionsOpen )
    {
        ImGuiWindow* window = ImGui::GetCurrentWindow();
        const ImRect bar = window->MenuBarRect();
        const F32 barHeight = bar.GetHeight();
        const F32 fontSize = ImGui::GetFontSize();
        const F32 menusEnd = window->DC.CursorPos.x;
        ImDrawList* drawList = window->DrawList;
        window->ClipRect.Max.y = _menuBarClipBottom;

        DisplayWindow& mainWindow = _context.mainWindow();
        const bool customChrome = _isMainMenu && mainWindow.customChrome() && mainWindow.type() == WindowType::WINDOW;

        F32 controlsStart = bar.Max.x;

        if ( readOnly )
        {
            ImGui::EndDisabled();
        }

        const bool maximized = mainWindow.maximized();
        // A fixed-size window cannot maximise, but one that is maximised can still be restored
        const bool canMaximize = maximized || mainWindow.resizable();
        // Restored and resizable, the hit test turns the window's top and right edges into resize grips
        const F32 grip = mainWindow.resizable() && !maximized ? to_F32( Config::Window::CUSTOM_CHROME_RESIZE_BORDER ) : 0.f;
        const ImVec2 buttonSize( fontSize * 3.1f, barHeight - grip );
        const F32 roomAfterMenus = bar.Max.x - grip - menusEnd;
        // Without room past the menus the buttons would overlap them. Quit stays while it alone fits, since a
        // read-only editor disables the File menu and leaves the title band as the only on-screen way out.
        const bool showWindowButtons = roomAfterMenus >= buttonSize.x * (canMaximize ? 3.f : 2.f);
        if ( customChrome && roomAfterMenus >= buttonSize.x )
        {
            controlsStart -= grip;
            const auto chromeButton = [&]( const char* id, const char* glyph, const char* tooltip, const ImVec4& hoverColour, const bool danger = false )
            {
                controlsStart -= buttonSize.x;
                const ImVec2 buttonPos( controlsStart, bar.Min.y + grip );
                ImGui::SetCursorScreenPos( buttonPos );
                const bool pressed = ImGui::InvisibleButton( id, buttonSize, ImGuiButtonFlags_EnableNav );
                const ImGuiID buttonID = ImGui::GetItemID();
                const bool hovered = ImGui::IsItemHovered();
                if ( hovered )
                {
                    drawList->AddRectFilled( buttonPos, buttonPos + buttonSize, ImGui::GetColorU32( hoverColour ) );
                    ImGui::SetTooltip( "%s", tooltip );
                }
                // White on the danger fill keeps contrast in the light theme, where the text colour is dark.
                const ImU32 glyphColour = (hovered && danger) ? IM_COL32_WHITE : ImGui::GetColorU32( ImGuiCol_Text );
                const ImVec2 glyphSize = ImGui::CalcTextSize( glyph );
                drawList->AddText( buttonPos + (buttonSize - glyphSize) * 0.5f, glyphColour, glyph );
                ImGui::RenderNavCursor( ImRect( buttonPos, buttonPos + buttonSize ), buttonID, ImGuiNavRenderCursorFlags_Compact );
                return pressed;
            };

            if ( chromeButton( "##QuitButton", ICON_FK_TIMES, LOCALE_TEXT( "EDITOR_MENU_CHROME_QUIT" ), Util::ThemeColours::Current()._danger, true ) )
            {
                _quitPopup = true;
            }

            if ( showWindowButtons && canMaximize && chromeButton( "##MaximizeButton",
                                              maximized ? ICON_FK_WINDOW_RESTORE : ICON_FK_WINDOW_MAXIMIZE,
                                              maximized ? LOCALE_TEXT( "EDITOR_MENU_CHROME_RESTORE" ) : LOCALE_TEXT( "EDITOR_MENU_CHROME_MAXIMISE" ),
                                              ImGui::GetStyleColorVec4( ImGuiCol_ButtonHovered ) ) )
            {
                mainWindow.maximized( !maximized );
            }

            if ( showWindowButtons && chromeButton( "##MinimizeButton", ICON_FK_WINDOW_MINIMIZE, LOCALE_TEXT( "EDITOR_MENU_CHROME_MINIMISE" ), ImGui::GetStyleColorVec4( ImGuiCol_ButtonHovered ) ) )
            {
                mainWindow.minimized( true );
            }
        }

        const F32 chromeStart = controlsStart;

        // A number is right-aligned in a slot sized for `_minIntegerDigits` of the widest digit, so the line keeps its
        // width while the values change. Zero digits marks plain text, drawn at its own width.
        struct Segment
        {
            const char* _text;
            ImU32 _colour;
            U8 _minIntegerDigits;
        };

        F32 digitWidth = 0.f;
        for ( char digit[] = "0"; digit[0] <= '9'; ++digit[0] )
        {
            digitWidth = std::max( digitWidth, ImGui::CalcTextSize( digit ).x );
        }
        const F32 pointWidth = ImGui::CalcTextSize( "." ).x;

        const auto slotWidth = [digitWidth, pointWidth]( const Segment& segment )
        {
            if ( segment._minIntegerDigits == 0u )
            {
                return ImGui::CalcTextSize( segment._text ).x;
            }

            U8 digits = 0u;
            F32 width = 0.f;
            bool fractionalPart = false;
            for ( const char* character = segment._text; *character != '\0'; ++character )
            {
                if ( *character == '.' )
                {
                    width += pointWidth;
                    fractionalPart = true;
                }
                else if ( fractionalPart )
                {
                    width += digitWidth;
                }
                else
                {
                    ++digits;
                }
            }
            // Every numeric slot holds a two-decimal value; overflow text such as "999+" or "N/A" fits the same slot
            const F32 reserved = digitWidth * to_F32( segment._minIntegerDigits + 2u ) + pointWidth;
            return std::max( width + digitWidth * to_F32( digits ), reserved );
        };

        const auto groupWidth = [&slotWidth]( const std::span<const Segment> group )
        {
            F32 width = 0.f;
            for ( const Segment& segment : group )
            {
                width += slotWidth( segment );
            }
            return width;
        };

        // The GPU name and the live frame index are always shown: the optional controls give way to them first.
        const ImU32 neutral = ImGui::GetColorU32( ImGuiCol_TextDisabled );
        const ImU32 pinnedColour = ImGui::GetColorU32( ImGuiCol_Text );
        const Str<256>& deviceName = GFXDevice::GetDeviceInformation()._deviceName;
        char frameIndexText[24];
        FormatInto( frameIndexText, "{}", GFXDevice::FrameCount() );
        const Segment pinned[] = {
            { "[", neutral, 0u },
            { deviceName.empty() ? LOCALE_TEXT( "EDITOR_MENU_UNKNOWN_GPU" ) : deviceName.c_str(), pinnedColour, 0u },
            { LOCALE_TEXT( "EDITOR_MENU_TITLE_FRAME_PREFIX" ), neutral, 0u },
            { frameIndexText, pinnedColour, 0u },
            { "]", neutral, 0u }
        };
        const F32 pinnedWidth = groupWidth( pinned );
        const F32 textMin = menusEnd + fontSize * 1.5f;
        const F32 controlsLimit = textMin + pinnedWidth + fontSize;

        // Diagnostics takes priority over optional theme/scale controls on narrow title bands.
        const F32 diagnosticsReserve = _isMainMenu ? ImGui::CalcTextSize( ICON_FK_INFO_CIRCLE ).x +
                                                     ImGui::GetStyle().FramePadding.x * 2.f + fontSize : 0.f;
        ImGui::BeginDisabled( optionsOpen );
        controlsStart = drawThemeSelector( controlsLimit + diagnosticsReserve, controlsStart, customChrome );
        controlsStart = drawUIScaleControl( controlsLimit + diagnosticsReserve, controlsStart );
        ImGui::EndDisabled();
        controlsStart = drawDiagnosticsControl( controlsLimit, controlsStart );
        if ( readOnly )
        {
            ImGui::BeginDisabled();
        }

        const FrameStatus& status = _context.kernel().frameStatus();
        const I16 frameRateLimit = _context.config().runtime.frameRateLimit;
        const F32 frameBudgetMS = 1000.f / (frameRateLimit > 0 ? to_F32( frameRateLimit ) : to_F32( Config::TARGET_FRAME_RATE ));

        // Each timing keeps a fixed width up to its cap, past which it shows the cap and a '+'
        const auto formatBounded = []( char( &text )[16], const F32 value, const F32 cap )
        {
            // Compared after rounding to the two printed decimals, so 999.995 does not print as 1000.00
            if ( value < cap - 0.005f )
            {
                FormatInto( text, "{:.2f}", value );
            }
            else
            {
                FormatInto( text, "{:.0f}+", cap - 1.f );
            }
        };
        const F32 frameTimeMS = status._fps > 0.f ? 1000.f / status._fps : 0.f;
        // An OpenGL timing query that has not finished yet reports zero
        const bool gpuTimeValid = status._gpuTimeMS > 0.f;
        char fpsText[16], frameText[16], gpuText[16];
        formatBounded( fpsText, status._fps, 10000.f );
        formatBounded( frameText, frameTimeMS, 1000.f );
        if ( gpuTimeValid )
        {
            formatBounded( gpuText, status._gpuTimeMS, 1000.f );
        }
        else
        {
            FormatInto( gpuText, "{}", LOCALE_TEXT( "EDITOR_MENU_NA" ) );
        }

        const ImU32 fpsColour = ImGui::GetColorU32( FrameTimingColour( status._fps > 0.f ? frameTimeMS : frameBudgetMS, frameRateLimit ) );
        const ImU32 frameColour = ImGui::GetColorU32( FrameTimingColour( frameTimeMS, frameRateLimit ) );
        const ImU32 gpuColour = gpuTimeValid ? ImGui::GetColorU32( FrameTimingColour( status._gpuTimeMS, frameRateLimit ) ) : neutral;
        const Segment prefix[] = {
            { " - ", neutral, 0u },
            { status._prefix.c_str(), neutral, 0u }
        };
        const Segment timings[] = {
            { " - [", neutral, 0u },
            { fpsText, fpsColour, 4u },
            { LOCALE_TEXT( "EDITOR_MENU_TITLE_FPS_SUFFIX" ), fpsColour, 0u },
            { " | ", neutral, 0u },
            { LOCALE_TEXT( "EDITOR_MENU_TITLE_FRAME_LABEL" ), frameColour, 0u },
            { frameText, frameColour, 3u },
            { " ms", frameColour, 0u },
            { " | ", neutral, 0u },
            { LOCALE_TEXT( "EDITOR_MENU_TITLE_GPU_LABEL" ), gpuColour, 0u },
            { gpuText, gpuColour, 3u },
            { " ms", gpuColour, 0u },
            { "  ]", neutral, 0u }
        };

        // The status arrives a few frames after startup. Until then, and whenever space runs short, the project
        // prefix goes first, then the timings.
        const F32 textMax = controlsStart - fontSize;
        const F32 available = textMax - textMin;
        const bool hasStatus = !status._prefix.empty();
        const F32 prefixWidth = groupWidth( prefix );
        const F32 timingsWidth = groupWidth( timings );
        const bool showTimings = hasStatus && pinnedWidth + timingsWidth <= available;
        const bool showPrefix = showTimings && pinnedWidth + prefixWidth + timingsWidth <= available;
        const F32 textWidth = pinnedWidth + (showPrefix ? prefixWidth : 0.f) + (showTimings ? timingsWidth : 0.f);

        ImVec2 textPos( std::max( textMin, (bar.Min.x + bar.Max.x - textWidth) * 0.5f ), bar.Min.y + fontSize * 0.55f );
        if ( textPos.x + textWidth > textMax )
        {
            textPos.x = textMin;
        }
        const auto drawGroup = [&]( const std::span<const Segment> group )
        {
            for ( const Segment& segment : group )
            {
                const F32 width = slotWidth( segment );
                const F32 rightAlign = segment._minIntegerDigits > 0u ? width - ImGui::CalcTextSize( segment._text ).x : 0.f;
                drawList->AddText( ImVec2( textPos.x + rightAlign, textPos.y ), segment._colour, segment._text );
                textPos.x += width;
            }
        };
        // A Diagnostics button that did not fit sits on the row below the text, so only same-row controls clip it
        const F32 textClip = std::max( controlsStart, std::min( controlsLimit, chromeStart ) );
        drawList->PushClipRect( ImVec2( textMin, bar.Min.y ), ImVec2( textClip, bar.Max.y ), true );
        drawGroup( pinned );
        if ( showPrefix )
        {
            drawGroup( prefix );
        }
        if ( showTimings )
        {
            drawGroup( timings );
        }
        drawList->PopClipRect();

        if ( customChrome )
        {
            _titleDragArea = Rect<I32>{ to_I32( menusEnd - bar.Min.x ),
                                        0,
                                        to_I32( std::max( controlsStart - menusEnd, 0.f ) ),
                                        to_I32( barHeight ) };
        }
    }

    ImVec4 MenuBar::FrameTimingColour( const F32 elapsedMS, const I16 frameRateLimit )
    {
        if ( frameRateLimit <= 0 )
        {
            return Util::BudgetColour( elapsedMS, 1000.f / Config::TARGET_FRAME_RATE );
        }

        constexpr F32 pacingTolerance = 1.02f;
        constexpr F32 severeMiss = 1.25f;
        const F32 budgetMS = 1000.f / to_F32( frameRateLimit );
        const Util::ThemeColours::Palette& palette = Util::ThemeColours::Current();
        if ( elapsedMS <= budgetMS * pacingTolerance )
        {
            return palette._playing;
        }
        return elapsedMS < budgetMS * severeMiss ? palette._paused : palette._danger;
    }

    F32 MenuBar::drawDiagnosticsControl( const F32 leftLimit, const F32 rightLimit ) const
    {
        if ( !_isMainMenu )
        {
            return rightLimit;
        }

        const F32 fontSize = ImGui::GetFontSize();
        const ImGuiStyle& style = ImGui::GetStyle();
        const ImRect bar = ImGui::GetCurrentWindow()->MenuBarRect();
        const F32 height = ImGui::GetFrameHeight();
        const F32 gap = fontSize * 0.6f;
        const Str<256> fullLabel = ImGui::LocalisedIconLabel( ICON_FK_INFO_CIRCLE, LOCALE_TEXT( "EDITOR_MENU_FRAME_INFO" ), "FrameDiagnosticsButton" );
        const char* label = fullLabel.c_str();
        F32 width = ImGui::CalcTextSize( label, nullptr, true ).x + style.FramePadding.x * 2.f;
        if ( rightLimit - gap - width < leftLimit )
        {
            label = ICON_FK_INFO_CIRCLE "###FrameDiagnosticsButton";
            width = ImGui::CalcTextSize( label, nullptr, true ).x + style.FramePadding.x * 2.f;
        }

        const bool fits = rightLimit - gap - width >= leftLimit;
        // If even the compact button cannot fit, put it under the menu labels, left of the drag area.
        const F32 left = fits ? rightLimit - gap - width : std::max( bar.Min.x, std::min( leftLimit, rightLimit ) - width );
        const F32 menuBottom = bar.Min.y + fontSize * 1.55f + std::max( style.FramePadding.y, style.ItemSpacing.y * 0.5f );
        const F32 buttonHeight = fits ? height : std::max( 1.f, std::min( height, bar.Max.y - menuBottom ) );
        const F32 top = fits ? bar.Min.y + (bar.GetHeight() - height) * 0.5f : bar.Max.y - buttonHeight;
        ImGui::SetCursorScreenPos( ImVec2( left, top ) );
        if ( ImGui::Button( label, ImVec2( width, buttonHeight ) ) )
        {
            ImGui::OpenPopup( "Frame diagnostics" );
        }
        ImGui::SetItemTooltip( "%s", LOCALE_TEXT( "EDITOR_MENU_FRAME_INFO_TIP" ) );

        const F32 popupWidth = std::max( 1.f, std::min( fontSize * 36.f, ImGui::GetMainViewport()->WorkSize.x - fontSize * 2.f ) );
        ImGui::SetNextWindowSizeConstraints( ImVec2( 0.f, 0.f ), ImVec2( popupWidth, FLT_MAX ) );
        if ( ImGui::BeginPopup( "Frame diagnostics" ) )
        {
            ImGui::PushTextWrapPos( 0.f );
            const FrameStatus& status = _context.kernel().frameStatus();
            ImGui::TextUnformatted( LOCALE_TEXT( "EDITOR_MENU_FRAME_INFO" ) );
            ImGui::Separator();
            ImGui::Text( LOCALE_TEXT( "EDITOR_MENU_FRAME_RUNTIME" ), status._runtimeSeconds );
            ImGui::Text( LOCALE_TEXT( "EDITOR_MENU_FRAME_ALPHA" ), status._alpha );
            ImGui::Text( LOCALE_TEXT( "EDITOR_MENU_FRAME_SIM_UPDATES" ), to_U32( status._updateLoops ) );
            ImGui::Separator();
            ImGui::TextDisabled( "%s", LOCALE_TEXT( "EDITOR_MENU_FRAME_WAITS_NOTE" ) );
            const I16 frameRateLimit = _context.config().runtime.frameRateLimit;
            if ( frameRateLimit > 0 )
            {
                ImGui::Text( LOCALE_TEXT( "EDITOR_MENU_FRAME_LIMIT_INFO" ),
                             to_I32( frameRateLimit ), 1000.f / to_F32( frameRateLimit ) );
                ImGui::TextDisabled( "%s", LOCALE_TEXT( "EDITOR_MENU_FRAME_BUDGET_LEGEND" ) );
            }
            else
            {
                ImGui::TextDisabled( LOCALE_TEXT( "EDITOR_MENU_FRAME_UNCAPPED" ), 1000.f / Config::TARGET_FRAME_RATE );
            }
            ImGui::PopTextWrapPos();
            ImGui::EndPopup();
        }
        return std::min( left, rightLimit );
    }

    void MenuBar::updateTitleDragArea() const
    {
        DisplayWindow& mainWindow = _context.mainWindow();
        if ( !_isMainMenu || !mainWindow.customChrome() )
        {
            return;
        }

        if ( _titleDragArea.z > 0 )
        {
            const ImGuiViewport* viewport = ImGui::GetMainViewport();
            const ImGuiID menuBarId = ImHashStr( "##MainMenuBar" );
            const ImGuiID dockspaceHostId = ImHashStr( "Editor" );
            const ImRect dragArea( viewport->Pos.x + _titleDragArea.x,
                                   viewport->Pos.y,
                                   viewport->Pos.x + _titleDragArea.x + _titleDragArea.z,
                                   viewport->Pos.y + _titleDragArea.w );
            for ( const ImGuiWindow* window : ImGui::GetCurrentContext()->Windows )
            {
                if ( window->Active && !window->Hidden && window->Viewport == viewport &&
                     (window->Flags & ImGuiWindowFlags_NoMouseInputs) == 0 &&
                     window->ID != menuBarId &&
                     ((window->Flags & ImGuiWindowFlags_Popup) != 0 || window->RootWindowDockTree->ID != dockspaceHostId) &&
                     window->OuterRectClipped.Overlaps( dragArea ) )
                {
                    mainWindow.customChromeDragArea( {} );
                    return;
                }
            }
        }

        mainWindow.customChromeDragArea( _titleDragArea );
    }

    void MenuBar::drawAboutDialog()
    {
        if ( !_aboutPopup )
        {
            return;
        }

        const Str<256> popupName = ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_MENU_ABOUT_TITLE" ), "About Divide Framework" );
        Util::OpenCenteredPopup( popupName.c_str() );
        if ( ImGui::BeginPopupModal( popupName.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize ) )
        {
            const Texture* logo = Get( _logoIcon );
            if ( logo != nullptr && logo->width() > 0u && logo->height() > 0u )
            {
                const F32 logoWidth = ImGui::GetFontSize() * 14.f;
                const bool flipImage = !ImageTools::UseUpperLeftOrigin();
                ImGui::Image( to_TexID( _logoIcon ),
                              ImVec2( logoWidth, logoWidth * to_F32( logo->height() ) / to_F32( logo->width() ) ),
                              ImVec2( 0.f, flipImage ? 1.f : 0.f ),
                              ImVec2( 1.f, flipImage ? 0.f : 1.f ) );
            }

            Util::PushBoldFont();
            ImGui::TextUnformatted( "Divide Framework" );
            Util::PopBoldFont();
            ImGui::TextDisabled( "%s", LOCALE_TEXT( "EDITOR_MENU_ABOUT_TAGLINE" ) );
            ImGui::Spacing();
            ImGui::TextUnformatted( COPYRIGHT_TEXT );
            ImGui::TextUnformatted( "Copyright(c) 2009 Ionut Cava" );
            ImGui::TextLinkOpenURL( "github.com/IonutCava/Divide-Framework", "https://github.com/IonutCava/Divide-Framework" );
            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();

            const bool close = ImGui::Button( LOCALE_TEXT( "EDITOR_COMMON_CLOSE" ), ImVec2( ImGui::GetFontSize() * 8.f, 0.f ) ) || ImGui::IsKeyPressed( ImGuiKey_Escape );
            ImGui::SetItemDefaultFocus();
            if ( close )
            {
                ImGui::CloseCurrentPopup();
                _aboutPopup = false;
            }
            ImGui::EndPopup();
        }
    }

    // Draws the Light/Dark/System buttons before rightLimit. Returns their left edge, or rightLimit if they don't fit.
    F32 MenuBar::drawThemeSelector( const F32 leftLimit, const F32 rightLimit, const bool hasWindowControls ) const
    {
        const F32 fontSize = ImGui::GetFontSize();
        const F32 controlsSpacing = fontSize * ( hasWindowControls ? 2.4f : 0.8f );
        const F32 left = rightLimit - controlsSpacing - EditorTheme::SelectorWidth();
        if ( !_isMainMenu || left < leftLimit )
        {
            return rightLimit;
        }

        const ImRect bar = ImGui::GetCurrentWindow()->MenuBarRect();
        const F32 height = ImGui::GetFrameHeight();
        const F32 top = bar.Min.y + ( bar.GetHeight() - height ) * 0.5f;
        Editor& editor = _context.editor();
        const I32 selection = Attorney::EditorMenuBar::getTheme( editor );
        const I32 requested = EditorTheme::DrawSelector( ImVec2( left, top ), selection );
        if ( requested != selection )
        {
            static UndoEntry<I32> undo = {};
            undo._type = PushConstantType::INT;
            undo._name = LOCALE_TEXT( "EDITOR_MENU_UNDO_THEME" );
            undo._editsScene = false;
            undo._oldVal = selection;
            undo._newVal = requested;
            undo._dataSetter = [this]( const I32& data )
            {
                Attorney::EditorMenuBar::setTheme( _context.editor(), data );
            };
            editor.registerUndoEntry( undo );
            Attorney::EditorMenuBar::setTheme( editor, requested );
        }
        if ( hasWindowControls )
        {
            const F32 dividerX = rightLimit - controlsSpacing * 0.5f;
            const F32 dividerPad = height * 0.15f;
            ImGui::GetWindowDrawList()->AddLine( ImVec2( dividerX, top + dividerPad ),
                                                 ImVec2( dividerX, top + height - dividerPad ),
                                                 ImGui::GetColorU32( ImGuiCol_Separator ) );
        }
        return left;
    }

    F32 MenuBar::drawUIScaleControl( const F32 leftLimit, const F32 rightLimit ) const
    {
        const char* label = LOCALE_TEXT( "EDITOR_MENU_UI_SCALE" );
        const F32 fontSize = ImGui::GetFontSize();
        const F32 frameHeight = ImGui::GetFrameHeight();
        const ImGuiStyle& style = ImGui::GetStyle();
        const ImVec2 labelSize = ImGui::CalcTextSize( label );
        const F32 labelGap = fontSize * 0.6f;
        const F32 comboWidth = ImGui::CalcTextSize( "200%" ).x + style.FramePadding.x * 2.f + frameHeight;
        const F32 groupGap = fontSize * 2.4f;
        const F32 left = rightLimit - groupGap - labelSize.x - labelGap - comboWidth;
        if ( !_isMainMenu || left < leftLimit )
        {
            return rightLimit;
        }

        Editor& editor = _context.editor();
        const I32 current = Attorney::EditorMenuBar::getUIScalePercent( editor );
        const ImRect bar = ImGui::GetCurrentWindow()->MenuBarRect();
        const F32 top = bar.Min.y + (bar.GetHeight() - frameHeight) * 0.5f;
        const F32 labelTop = bar.Min.y + (bar.GetHeight() - labelSize.y) * 0.5f;
        ImDrawList* drawList = ImGui::GetWindowDrawList();

        drawList->AddText( ImVec2( left, labelTop ), ImGui::GetColorU32( ImGuiCol_Text ), label );

        char preview[16]{};
        FormatInto( preview, "{}%", current );

        ImGui::SetCursorScreenPos( ImVec2( left + labelSize.x + labelGap, top ) );
        ImGui::SetNextItemWidth( comboWidth );
        if ( Util::BeginCombo( "##UIScale", preview, ImGuiComboFlags_HeightLarge ) )
        {
            for ( size_t i = 0u; i < EditorUIScale::PRESETS.size(); ++i )
            {
                const bool selected = current == EditorUIScale::PRESETS[i];
                if ( ImGui::Selectable( EditorUIScale::PRESET_LABELS[i], selected ) )
                {
                    Attorney::EditorMenuBar::setUIScalePercent( editor, EditorUIScale::PRESETS[i] );
                }
                if ( selected )
                {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip( "%s", LOCALE_TEXT( "EDITOR_OPTIONS_UI_SCALE" ) );

        const F32 dividerX = rightLimit - groupGap * 0.5f;
        const F32 dividerPad = frameHeight * 0.15f;
        drawList->AddLine( ImVec2( dividerX, top + dividerPad ),
                           ImVec2( dividerX, top + frameHeight - dividerPad ),
                           ImGui::GetColorU32( ImGuiCol_Separator ) );
        return left;
    }

    void MenuBar::drawFileMenu( [[maybe_unused]] const bool modifierPressed )
    {
        if ( ImGui::BeginMenu( LOCALE_TEXT( "EDITOR_MENU_FILE" ) ) )
        {
            const bool hasUnsavedElements = Attorney::EditorGeneralWidget::hasUnsavedSceneChanges( _context.editor() );
            const bool isDefaultScene = Attorney::EditorGeneralWidget::isDefaultScene( _context.editor() );


            const auto& projectList = Attorney::EditorMenuBar::getProjectList( _context.editor() );
            if ( ImGui::BeginMenu( LOCALE_TEXT( "EDITOR_MENU_OPEN_PROJECT" ), !projectList.empty() ) )
            {
                bool success = true;
                for ( size_t i = 0u; i < projectList.size(); ++i )
                {
                    if ( ImGui::MenuItem( projectList[i]._name.c_str() ) )
                    {
                        if (!Attorney::EditorMenuBar::openProject( _context.editor(), projectList[i] ))
                        {
                            success = false;
                            _errorMsg.append( Util::StringFormat( LOCALE_TEXT( "EDITOR_MENU_ERR_OPEN_PROJECT" ), projectList[i]._name.c_str() ) );
                            _errorMsg.push_back( '\n' );

                            for (const auto& backup : projectList)
                            {
                                if (backup._name == Config::DEFAULT_PROJECT_NAME)
                                {
                                    if (Attorney::EditorMenuBar::openProject( _context.editor(), projectList.front() ))
                                    {
                                        success = true;
                                    }
                                    break;
                                }
                            }
                        }

                        DIVIDE_EXPECTED_CALL_MSG(success, Util::StringFormat(LOCALE_STR("ERROR_PROJECT_LOAD"), projectList[i]._name).c_str());
                    }
                }
                ImGui::EndMenu();
            }

            if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_NEW_SCENE" ), "Ctrl+N", false, true ) )
            {
                run( Command::NEW_SCENE );
            }

            const SceneEntries& sceneList = Attorney::EditorMenuBar::getSceneList( _context.editor() );
            if ( ImGui::BeginMenu( LOCALE_TEXT( "EDITOR_MENU_OPEN_SCENE" ), !sceneList.empty() ) )
            {
                for ( size_t i = 0u; i < sceneList.size(); ++i )
                {
                    if ( ImGui::MenuItem( sceneList[i]._name.c_str() ) )
                    {
                        Attorney::EditorGeneralWidget::switchScene( _context.editor(), sceneList[i], false );
                    }
                }

                ImGui::EndMenu();
            }

            const auto& recentSceneList = Attorney::EditorMenuBar::getRecentSceneList( _context.editor() );
            if ( ImGui::BeginMenu( LOCALE_TEXT( "EDITOR_MENU_OPEN_RECENT" ), !recentSceneList.empty() ) )
            {
                for ( size_t i = 0u; i < recentSceneList.size(); ++i )
                {
                    if ( ImGui::MenuItem( recentSceneList.get( i )._name.c_str() ) )
                    {
                        Attorney::EditorGeneralWidget::switchScene( _context.editor(), recentSceneList.get( i ), false );
                    }
                }

                ImGui::EndMenu();
            }

            if ( ImGui::MenuItem( ImGui::LocalisedIconLabel( ICON_FK_FLOPPY_O, modifierPressed ? LOCALE_TEXT( "EDITOR_MENU_SAVE_SCENE_FORCED" ) : LOCALE_TEXT( "EDITOR_MENU_SAVE_SCENE" ) ).c_str(), "Ctrl+S", false, hasUnsavedElements || isDefaultScene || modifierPressed ) )
            {
                if ( modifierPressed && !isDefaultScene )
                {
                    saveAndDrawModalPopup();
                }
                else
                {
                    run( Command::SAVE_SCENE );
                }
            }
            if ( modifierPressed )
            {
                Util::AddUnderLine();
            }

            if ( ImGui::MenuItem( ImGui::LocalisedIconLabel( ICON_FK_FLOPPY_O, LOCALE_TEXT( "EDITOR_MENU_SAVE_SCENE_AS" ) ).c_str(), "Ctrl+Shift+S" ) )
            {
                run( Command::SAVE_SCENE_AS );
            }

            ImGui::Separator();
            if ( ImGui::BeginMenu( LOCALE_TEXT( "EDITOR_MENU_OPTIONS" ) ) )
            {
                GFXDevice& gfx = _context.gfx();
                const Configuration& config = _context.config();

                bool musicEnabled = config.audio.enableMusic;
                if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_MUSIC" ), "", &musicEnabled ) )
                {
                    _context.sfx().setMusicEnabled( musicEnabled );
                }

                if ( ImGui::BeginMenu( LOCALE_TEXT( "EDITOR_MENU_MSAA" ) ) )
                {
                    for ( U8 i = 0; 1 << i <= DisplayManager::MaxMSAASamples(); ++i )
                    {
                        const U8 sampleCount = i == 0u ? 0u : 1 << i;
                        if ( sampleCount % 2 == 0 )
                        {
                            bool msaaEntryEnabled = config.rendering.MSAASamples == sampleCount;
                            if ( ImGui::MenuItem( Util::StringFormat( "{}x", to_U32( sampleCount ) ).c_str(), "", &msaaEntryEnabled ) )
                            {
                                gfx.setScreenMSAASampleCount( sampleCount );
                            }
                        }
                    }
                    ImGui::EndMenu();
                }

                if ( ImGui::BeginMenu( LOCALE_TEXT( "EDITOR_MENU_RENDER_GPU" ) ) )
                {
                    DrawRenderGPUMenu( _context.config() );
                    ImGui::EndMenu();
                }

                for ( U8 type = 0; type < to_U8( ShadowType::COUNT ); ++type )
                {
                    const ShadowType sType = static_cast<ShadowType>(type);
                    if ( sType != ShadowType::CUBEMAP &&
                         ImGui::BeginMenu( Util::StringFormat( LOCALE_TEXT( "EDITOR_MENU_SHADOWMAP_MSAA" ), Names::shadowType[type] ).c_str() ) )
                    {
                        const U8 currentCount = sType == ShadowType::CSM
                            ? config.rendering.shadowMapping.csm.MSAASamples
                            : config.rendering.shadowMapping.spot.MSAASamples;

                        for ( U8 i = 0; 1 << i <= DisplayManager::MaxMSAASamples(); ++i )
                        {
                            const U8 sampleCount = i == 0u ? 0u : 1 << i;
                            if ( sampleCount % 2 == 0 )
                            {
                                bool msaaEntryEnabled = currentCount == sampleCount;
                                if ( ImGui::MenuItem( Util::StringFormat( "{}x", to_U32( sampleCount ) ).c_str(), "", &msaaEntryEnabled ) )
                                {
                                    gfx.setShadowMSAASampleCount( sType, sampleCount );
                                }
                            }
                        }
                        ImGui::EndMenu();
                    }
                }

                bool softShadows = config.rendering.shadowMapping.csm.softShadows;
                if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_SOFT_DIR_SHADOWS" ), "", &softShadows ) )
                {
                    _context.config().rendering.shadowMapping.csm.softShadows = softShadows;
                    _context.config().changed( true );
                }
                if ( ImGui::BeginMenu( LOCALE_TEXT( "EDITOR_MENU_LOCAL_SHADOWS" ) ) )
                {
                    auto& shadows = _context.config().rendering.shadowMapping;
                    const bool soft = shadows.localSoftShadows;
                    const bool low = shadows.lowQualityLocalShadows;
                    if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_SHADOW_HARD" ), "", !soft ) )
                    {
                        shadows.localSoftShadows = false;
                        _context.config().changed( true );
                    }
                    if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_SHADOW_LOW" ), "", soft && low ) )
                    {
                        shadows.localSoftShadows = true;
                        shadows.lowQualityLocalShadows = true;
                        _context.config().changed( true );
                    }
                    if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_SHADOW_HIGH" ), "", soft && !low ) )
                    {
                        shadows.localSoftShadows = true;
                        shadows.lowQualityLocalShadows = false;
                        _context.config().changed( true );
                    }
                    ImGui::EndMenu();
                }

                ImGui::EndMenu();
            }

            bool& options = Attorney::EditorMenuBar::optionWindowEnabled( _context.editor() );
            ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_EDITOR_OPTIONS" ), "", &options );

            ImGui::Separator();
            if ( ImGui::BeginMenu( LOCALE_TEXT( "EDITOR_MENU_EXPORT_GAME" ) ) )
            {
                for ( auto platform : Editor::g_supportedExportPlatforms )
                {
                    ImGui::BeginDisabled();
                    if ( ImGui::MenuItem( platform, "", false, true ) )
                    {
                        if ( hasUnsavedElements )
                        {
                            saveAndDrawModalPopup();
                        }
                        Attorney::EditorGeneralWidget::showStatusMessage( _context.editor(), Util::StringFormat( LOCALE_TEXT( "EDITOR_MENU_EXPORTED_GAME" ), platform ), Time::SecondsToMilliseconds<F32>( 3.0f ), false );
                        break;
                    }
                    ImGui::EndDisabled();
                }

                ImGui::EndMenu();
            }
            ImGui::Separator();
            if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_CLOSE_EDITOR" ) ) )
            {
                if ( hasUnsavedElements )
                {
                    _closePopup = true;
                }
                else
                {
                    _context.editor().toggle( false );
                }
            }

            if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_RESTART" ) ) )
            {
                _restartPopup = true;
            }

            if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_QUIT" ), "Alt+F4" ) )
            {
                _quitPopup = true;
            }

            ImGui::EndMenu();
        }
    }

    void MenuBar::drawEditMenu( [[maybe_unused]] const bool modifierPressed ) const
    {
        if ( ImGui::BeginMenu( LOCALE_TEXT( "EDITOR_MENU_EDIT" ) ) )
        {
            const bool editing = _context.editor().simulationPaused();
            if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_UNDO" ), "Ctrl+Z", false, editing && _context.editor().UndoStackSize() > 0 ) )
            {
                if ( !_context.editor().Undo() )
                {
                    Attorney::EditorGeneralWidget::showStatusMessage( _context.editor(), LOCALE_TEXT( "EDITOR_MENU_ERR_UNDO_FAILED" ), Time::SecondsToMilliseconds<F32>( 3.0f ), true );
                }
            }

            if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_REDO" ), "Ctrl+Y", false, editing && _context.editor().RedoStackSize() > 0 ) )
            {
                if ( !_context.editor().Redo() )
                {
                    Attorney::EditorGeneralWidget::showStatusMessage( _context.editor(), LOCALE_TEXT( "EDITOR_MENU_ERR_REDO_FAILED" ), Time::SecondsToMilliseconds<F32>( 3.0f ), true );
                }
            }

            ImGui::Separator();

            if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_COMMON_CUT" ), "Ctrl+X", false, false ) )
            {
            }

            if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_COMMON_COPY" ), "Ctrl+C", false, false ) )
            {
            }

            if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_COMMON_PASTE" ), "Ctrl+V", false, false ) )
            {
            }

            ImGui::Separator();
            ImGui::EndMenu();
        }
    }

    void MenuBar::drawProjectMenu( [[maybe_unused]] const bool modifierPressed ) const
    {
        if ( ImGui::BeginMenu( LOCALE_TEXT( "EDITOR_MENU_PROJECT" ) ) )
        {
            if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_CONFIGURATION" ), "", false, false ) )
            {
            }

            ImGui::EndMenu();
        }
    }
    void MenuBar::drawObjectMenu( const bool modifierPressed )
    {
        if ( ImGui::BeginMenu( LOCALE_TEXT( "EDITOR_MENU_OBJECT" ) ) )
        {
            const bool canCreate = _context.editor().simulationState() != SimulationState::PLAYING;
            if ( ImGui::BeginMenu( LOCALE_TEXT( "EDITOR_MENU_NEW_PRIMITIVE" ), canCreate ) )
            {
                if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_PRIM_SPHERE" ) ) )
                {
                    g_nodeDescriptor = {};
                    _newPrimitiveType = SceneNodeType::TYPE_SPHERE_3D;
                }
                if ( modifierPressed )
                {
                    Util::AddUnderLine();
                }
                if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_PRIM_BOX" ) ) )
                {
                    g_nodeDescriptor = {};
                    _newPrimitiveType = SceneNodeType::TYPE_BOX_3D;
                }
                if ( modifierPressed )
                {
                    Util::AddUnderLine();
                }
                if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_PRIM_PLANE" ) ) )
                {
                    g_nodeDescriptor = {};
                    _newPrimitiveType = SceneNodeType::TYPE_QUAD_3D;
                }
                if ( modifierPressed )
                {
                    Util::AddUnderLine();
                }
                ImGui::EndMenu();
            }
            if ( ImGui::BeginMenu( LOCALE_TEXT( "EDITOR_MENU_DEBUG_OBJECTS" ), canCreate ) )
            {
                if ( ImGui::MenuItem( "Sponza" ) )
                {
                    g_nodeDescriptor = {};
                    _debugObject = DebugObject::SPONZA;
                }
                if ( modifierPressed )
                {
                    Util::AddUnderLine();
                }
                ImGui::EndMenu();
            }

            ImGui::EndMenu();
        }

    }
    void MenuBar::drawToolsMenu( [[maybe_unused]] const bool modifierPressed )
    {
        if ( ImGui::BeginMenu( LOCALE_TEXT( "EDITOR_MENU_TOOLS" ) ) )
        {
            const bool memEditorEnabled = Attorney::EditorMenuBar::memoryEditorEnabled( _context.editor() );
            if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_MEMORY_EDITOR" ), nullptr, memEditorEnabled ) )
            {
                Attorney::EditorMenuBar::toggleMemoryEditor( _context.editor(), !memEditorEnabled );
                if ( !_context.editor().saveToXML() )
                {
                    Attorney::EditorGeneralWidget::showStatusMessage( _context.editor(), LOCALE_TEXT( "EDITOR_MENU_ERR_SAVE_FAILED" ), Time::SecondsToMilliseconds<F32>( 3.0f ), true );
                }
            }

            if ( ImGui::BeginMenu( LOCALE_TEXT( "EDITOR_MENU_RENDER_TARGETS" ) ) )
            {
                const GFXRTPool& pool = _context.gfx().renderTargetPool();
                for ( auto& rt : pool.getRenderTargets() )
                {
                    if ( rt == nullptr )
                    {
                        // A released target leaves its place in the pool empty
                        continue;
                    }

                    if ( ImGui::BeginMenu( rt->name().c_str() ) )
                    {
                        for ( U8 j = 0u; j < 2u; ++j )
                        {
                            const RTAttachmentType type = j == 0 ? RTAttachmentType::COLOUR : RTAttachmentType::DEPTH;
                            const U8 count = rt->getAttachmentCount( type );

                            for ( U8 k = 0; k < count; ++k )
                            {
                                RTAttachment* attachment = rt->getAttachment( type, static_cast<RTColourAttachmentSlot>(k) );
                                if ( attachment == nullptr )
                                {
                                    continue;
                                }
                                const Handle<Texture> tex = attachment->texture();
                                if ( tex == INVALID_HANDLE<Texture> )
                                {
                                    continue;
                                }

                                if ( ImGui::MenuItem( Get(tex)->resourceName().c_str() ) )
                                {
                                    _previewTextures.push_back( tex );
                                }
                            }
                        }
                        ImGui::EndMenu();
                    }
                }
                ImGui::EndMenu();
            }
            ImGui::EndMenu();
        }
    }

    void MenuBar::drawWindowsMenu( [[maybe_unused]] const bool modifierPressed ) const
    {
        if ( ImGui::BeginMenu( LOCALE_TEXT( "EDITOR_MENU_WINDOW" ) ) )
        {
            for ( const auto& window : Attorney::EditorMenuBar::dockedWindows( _context.editor() ) )
            {
                const char* name = window->descriptor().name.c_str();
                if ( ImGui::MenuItem( name ) )
                {
                    ImGui::SetWindowFocus( name );
                }
            }
            ImGui::Separator();
            if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_RESET_LAYOUT" ) ) )
            {
                Attorney::EditorMenuBar::resetLayout( _context.editor() );
            }
            ImGui::EndMenu();
        }
    }

    void MenuBar::drawPostFXMenu( [[maybe_unused]] const bool modifierPressed ) const
    {
        if ( ImGui::BeginMenu( LOCALE_TEXT( "EDITOR_MENU_POSTFX" ) ) )
        {
            PostFX& postFX = _context.gfx().getRenderer().postFX();
            for ( U16 i = 0u; i < to_base( FilterType::FILTER_COUNT ); ++i )
            {
                const FilterType f = static_cast<FilterType>(i);

                bool filterEnabled = postFX.getFilterState( f );
                if ( ImGui::MenuItem( PostFX::FilterName( f ), nullptr, &filterEnabled ) )
                {
                    postFX.setFilterState( f, filterEnabled, true );
                }
            }
            ImGui::EndMenu();
        }
    }

    void MenuBar::drawDebugMenu( [[maybe_unused]] const bool modifierPressed )
    {
        if ( ImGui::BeginMenu( LOCALE_TEXT( "EDITOR_MENU_DEBUG" ) ) )
        {
            if ( ImGui::BeginMenu( LOCALE_TEXT( "EDITOR_MENU_BRDF_SETTINGS" ) ) )
            {
                const MaterialDebugFlag debugFlag = _context.gfx().materialDebugFlag();
                bool debug = false;
                for ( U8 i = 0u; i < to_U8( MaterialDebugFlag::COUNT ); ++i )
                {
                    const MaterialDebugFlag flag = static_cast<MaterialDebugFlag>(i);
                    debug = debugFlag == flag;
                    if ( ImGui::MenuItem( TypeUtil::MaterialDebugFlagToString( flag ), "", &debug ) )
                    {
                        _context.gfx().queueMaterialDebugFlag( debug ? flag : MaterialDebugFlag::COUNT );
                    }
                }
                ImGui::Separator();
                if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_CLEAR_SINGLE_MAT_VIEWS" ), "", false, Material::HasDebugViews() ) )
                {
                    Material::ClearDebugViews();
                }
                ImGui::EndMenu();
            }

            SceneEnvironmentProbePool* envProbPool = Attorney::EditorGeneralWidget::getActiveEnvProbePool( _context.editor() );
            LightPool& pool = Attorney::EditorGeneralWidget::getActiveLightPool( _context.editor() );

            if ( ImGui::BeginMenu( LOCALE_TEXT( "EDITOR_MENU_RENDER_FILTERS" ) ) )
            {
                Configuration::Debug::RenderFilter& renderFilters = _context.config().debug.renderFilter;
                bool configDirty = false;
                if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_FILTER_MESHES" ), "", &renderFilters.meshes ) )
                {
                    configDirty = true;
                }
                if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_FILTER_PARTICLES" ), "", &renderFilters.particles ) )
                {
                    configDirty = true;
                }
                if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_FILTER_PRIMITIVES" ), "", &renderFilters.primitives ) )
                {
                    configDirty = true;
                }
                if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_FILTER_SKY" ), "", &renderFilters.sky ) )
                {
                    configDirty = true;
                }
                if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_FILTER_TERRAIN" ), "", &renderFilters.terrain ) )
                {
                    configDirty = true;
                }
                if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_FILTER_VEGETATION" ), "", &renderFilters.vegetation ) )
                {
                    configDirty = true;
                }
                if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_FILTER_WATER" ), "", &renderFilters.water ) )
                {
                    configDirty = true;
                }
                if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_FILTER_DECALS" ), "", &renderFilters.decals ) )
                {
                    configDirty = true;
                }
                if ( configDirty )
                {
                    _context.config().changed( true );
                }
                ImGui::EndMenu();
            }

            if ( ImGui::BeginMenu( LOCALE_TEXT( "EDITOR_MENU_TOGGLE_LIGHT_TYPES" ) ) )
            {
                for ( U8 i = 0; i < to_U8( LightType::COUNT ); ++i )
                {
                    const LightType type = static_cast<LightType>(i);

                    bool state = pool.lightTypeEnabled( type );
                    if ( ImGui::MenuItem( TypeUtil::LightTypeToString( type ), "", &state ) )
                    {
                        pool.toggleLightType( type, state );
                    }
                }
                ImGui::EndMenu();
            }

            if ( ImGui::BeginMenu( LOCALE_TEXT( "EDITOR_MENU_SELECT_ENV_PROBE" ) ) )
            {
                constexpr U8 MaxProbesPerPage = 32;
                bool debuggingSkyLight = SceneEnvironmentProbePool::DebuggingSkyLight();

                const auto PrintProbeEntry = [&envProbPool, debuggingSkyLight]( const EnvironmentProbeList& probes, const size_t j )
                {
                    EnvironmentProbeComponent* crtProbe = probes[j];
                    bool selected = !debuggingSkyLight &&
                        envProbPool->debugProbe() == crtProbe;
                    if ( ImGui::MenuItem( crtProbe->parentSGN()->name().c_str(), "", &selected ) )
                    {
                        envProbPool->debugProbe( selected ? crtProbe : nullptr );
                        SceneEnvironmentProbePool::DebuggingSkyLight( false );
                    }
                };

                if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_SKY_LIGHT" ), "", &debuggingSkyLight ) )
                {
                    envProbPool->debugProbe( nullptr );
                    SceneEnvironmentProbePool::DebuggingSkyLight( debuggingSkyLight );
                }

                envProbPool->lockProbeList();
                const EnvironmentProbeList& probes = envProbPool->getLocked();
                const size_t probeCount = probes.size();
                if ( probeCount > MaxProbesPerPage )
                {
                    const size_t pageCount = probeCount > MaxProbesPerPage ? probeCount / MaxProbesPerPage : 1;
                    const size_t remainder = probeCount > MaxProbesPerPage ? probeCount - pageCount * MaxProbesPerPage : 0;
                    for ( U8 p = 0; p < pageCount + 1; ++p )
                    {
                        const size_t start = p * MaxProbesPerPage;
                        const size_t end = start + (p < pageCount ? MaxProbesPerPage : remainder);
                        if ( ImGui::BeginMenu( Util::StringFormat( "{} - {}", start, end ).c_str() ) )
                        {
                            for ( size_t j = start; j < end; ++j )
                            {
                                PrintProbeEntry( probes, j );
                            }
                            ImGui::EndMenu();
                        }
                    }
                }
                else
                {
                    for ( size_t j = 0; j < probeCount; ++j )
                    {
                        PrintProbeEntry( probes, j );
                    }
                }
                envProbPool->unlockProbeList();
                ImGui::EndMenu();
            }

            if ( ImGui::BeginMenu( LOCALE_TEXT( "EDITOR_MENU_SELECT_DEBUG_LIGHT" ) ) )
            {
                constexpr U8 MaxLightsPerPage = 32;
                // Copied so the pool's lock is not held while debugLight() takes it again.
                const auto SnapshotLights = [&pool]( const LightType type )
                {
                    LightPool::LightList lights;
                    pool.forEachLight( type, [&lights]( Light* light )
                    {
                        lights.push_back( light );
                    });
                    return lights;
                };
                const auto PrintLightEntry = [&pool]( const LightPool::LightList& lights, const size_t j )
                {
                    Light* crtLight = lights[j];
                    bool selected = pool.debugLight() == crtLight;
                    if ( ImGui::MenuItem( crtLight->sgn()->name().c_str(), "", &selected ) )
                    {
                        pool.debugLight( crtLight );
                    }
                };

                for ( U8 i = 0; i < to_U8( LightType::COUNT ); ++i )
                {
                    const LightType type = static_cast<LightType>(i);
                    const LightPool::LightList lights = SnapshotLights( type );
                    if ( !lights.empty() )
                    {
                        const size_t lightCount = lights.size();

                        if ( ImGui::BeginMenu( TypeUtil::LightTypeToString( type ) ) )
                        {
                            if ( lightCount > MaxLightsPerPage )
                            {
                                const size_t pageCount = lightCount > MaxLightsPerPage ? lightCount / MaxLightsPerPage : 1;
                                const size_t remainder = lightCount > MaxLightsPerPage ? lightCount - pageCount * MaxLightsPerPage : 0;
                                for ( U8 p = 0; p < pageCount + 1; ++p )
                                {
                                    const size_t start = p * MaxLightsPerPage;
                                    const size_t end = start + (p < pageCount ? MaxLightsPerPage : remainder);
                                    if ( ImGui::BeginMenu( Util::StringFormat( "{} - {}", start, end ).c_str() ) )
                                    {
                                        for ( size_t j = start; j < end; ++j )
                                        {
                                            PrintLightEntry( lights, j );
                                        }
                                        ImGui::EndMenu();
                                    }
                                }
                            }
                            else
                            {
                                for ( size_t j = 0; j < lightCount; ++j )
                                {
                                    PrintLightEntry( lights, j );
                                }
                            }

                            ImGui::EndMenu();
                        }
                    }
                    else
                    {
                        ImGui::TextUnformatted( TypeUtil::LightTypeToString( type ) );
                    }
                }
                if ( ImGui::BeginMenu( LOCALE_TEXT( "EDITOR_MENU_SHADOW_ENABLED" ) ) )
                {
                    for ( U8 i = 0; i < to_U8( LightType::COUNT ); ++i )
                    {
                        const LightType type = static_cast<LightType>(i);
                        const LightPool::LightList lights = SnapshotLights( type );
                        for ( Light* crtLight : lights )
                        {
                            if ( crtLight->castsShadows() )
                            {
                                bool selected = pool.debugLight() == crtLight;
                                if ( ImGui::MenuItem( crtLight->sgn()->name().c_str(), "", &selected ) )
                                {
                                    pool.debugLight( crtLight );
                                }
                            }
                        }
                    }
                    ImGui::EndMenu();
                }

                ImGui::EndMenu();
            }

            bool lightImpostors = pool.lightImpostorsEnabled();
            if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_DRAW_LIGHT_IMPOSTORS" ), "", &lightImpostors ) )
            {
                pool.lightImpostorsEnabled( lightImpostors );
            }

            const ECSManager& ecsManager = _context.kernel().projectManager()->activeProject()->getActiveScene()->sceneGraph()->GetECSManager();
            bool playAnimations = ecsManager.ecsEngine().GetSystemManager()->GetSystem<AnimationSystem>()->getAnimationState();

            if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_PLAY_ANIMATIONS" ), "", &playAnimations ) )
            {
                ecsManager.ecsEngine().GetSystemManager()->GetSystem<AnimationSystem>()->toggleAnimationState( playAnimations );
            }

            if ( ImGui::BeginMenu( LOCALE_TEXT( "EDITOR_MENU_DEBUG_GIZMOS" ) ) )
            {
                ProjectManager* projectManager = context().kernel().projectManager().get();
                SceneRenderState& renderState = projectManager->activeProject()->getActiveScene()->state()->renderState();

                bool temp = renderState.isEnabledOption( SceneRenderState::RenderOptions::RENDER_AABB );
                if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_SHOW_AABBS" ), "", &temp ) )
                {
                    Console::d_printfn( LOCALE_STR( "TOGGLE_SCENE_BOUNDING_BOXES" ), temp ? LOCALE_TEXT( "EDITOR_COMMON_ON" ) : LOCALE_TEXT( "EDITOR_COMMON_OFF" ) );
                    renderState.toggleOption( SceneRenderState::RenderOptions::RENDER_AABB, temp );
                }
                temp = renderState.isEnabledOption( SceneRenderState::RenderOptions::RENDER_OBB );
                if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_SHOW_OBBS" ), "", &temp ) )
                {
                    Console::d_printfn( LOCALE_STR( "TOGGLE_SCENE_ORIENTED_BOUNDING_BOXES" ), temp ? LOCALE_TEXT( "EDITOR_COMMON_ON" ) : LOCALE_TEXT( "EDITOR_COMMON_OFF" ) );
                    renderState.toggleOption( SceneRenderState::RenderOptions::RENDER_OBB, temp );
                }
                temp = renderState.isEnabledOption( SceneRenderState::RenderOptions::RENDER_BSPHERES );
                if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_SHOW_BSPHERES" ), "", &temp ) )
                {
                    Console::d_printfn( LOCALE_STR( "TOGGLE_SCENE_BOUNDING_SPHERES" ), temp ? LOCALE_TEXT( "EDITOR_COMMON_ON" ) : LOCALE_TEXT( "EDITOR_COMMON_OFF" ) );
                    renderState.toggleOption( SceneRenderState::RenderOptions::RENDER_BSPHERES, temp );
                }
                temp = renderState.isEnabledOption( SceneRenderState::RenderOptions::RENDER_COLLIDERS );
                if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_SHOW_COLLIDERS" ), "", &temp ) )
                {
                    Console::d_printfn( LOCALE_STR( "TOGGLE_SCENE_COLLIDERS" ), temp ? LOCALE_TEXT( "EDITOR_COMMON_ON" ) : LOCALE_TEXT( "EDITOR_COMMON_OFF" ) );
                    renderState.toggleOption( SceneRenderState::RenderOptions::RENDER_COLLIDERS, temp );
                }
                temp = renderState.isEnabledOption( SceneRenderState::RenderOptions::RENDER_SKELETONS );
                if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_SHOW_SKELETONS" ), "", &temp ) )
                {
                    Console::d_printfn( LOCALE_STR( "TOGGLE_SCENE_SKELETONS" ), temp ? LOCALE_TEXT( "EDITOR_COMMON_ON" ) : LOCALE_TEXT( "EDITOR_COMMON_OFF" ) );
                    renderState.toggleOption( SceneRenderState::RenderOptions::RENDER_SKELETONS, temp );
                }
                temp = Attorney::EditorGeneralWidget::getSceneGizmoEnabled( _context.editor() );
                if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_SHOW_SCENE_AXIS" ), "", &temp ) )
                {
                    Console::d_printfn( LOCALE_STR( "TOGGLE_SCENE_AXIS_GIZMO" ) );
                    Attorney::EditorGeneralWidget::setSceneGizmoEnabled( _context.editor(), temp );
                }
                temp = renderState.isEnabledOption( SceneRenderState::RenderOptions::SELECTION_GIZMO );
                if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_SHOW_SELECTION_AXIS" ), "", &temp ) )
                {
                    renderState.toggleOption( SceneRenderState::RenderOptions::SELECTION_GIZMO, temp );
                }
                temp = renderState.isEnabledOption( SceneRenderState::RenderOptions::ALL_GIZMOS );
                if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_SHOW_ALL_AXIS" ), "", &temp ) )
                {
                    renderState.toggleOption( SceneRenderState::RenderOptions::ALL_GIZMOS, temp );
                }
                temp = renderState.isEnabledOption( SceneRenderState::RenderOptions::RENDER_GEOMETRY );
                if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_RENDER_GEOMETRY" ), "", &temp ) )
                {
                    renderState.toggleOption( SceneRenderState::RenderOptions::RENDER_GEOMETRY, temp );
                }
                temp = renderState.isEnabledOption( SceneRenderState::RenderOptions::RENDER_WIREFRAME );
                if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_RENDER_WIREFRAME" ), "", &temp ) )
                {
                    renderState.toggleOption( SceneRenderState::RenderOptions::RENDER_WIREFRAME, temp );
                }
                temp = renderState.isEnabledOption( SceneRenderState::RenderOptions::RENDER_CUSTOM_PRIMITIVES );
                if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_RENDER_CUSTOM_GIZMOS" ), "", &temp ) )
                {
                    renderState.toggleOption( SceneRenderState::RenderOptions::RENDER_CUSTOM_PRIMITIVES, temp );
                }
                ImGui::EndMenu();
            }

            if ( ImGui::BeginMenu( LOCALE_TEXT( "EDITOR_MENU_EDGE_DETECTION" ) ) )
            {

                PreRenderBatch& batch = _context.gfx().getRenderer().postFX().getFilterBatch();
                bool noneSelected = batch.edgeDetectionMethod() == PreRenderBatch::EdgeDetectionMethod::COUNT;
                if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_COMMON_NONE" ), "", &noneSelected ) )
                {
                    batch.edgeDetectionMethod( PreRenderBatch::EdgeDetectionMethod::COUNT );
                }

                for ( U8 i = 0; i < to_U8( PreRenderBatch::EdgeDetectionMethod::COUNT ); ++i )
                {
                    const PreRenderBatch::EdgeDetectionMethod method = static_cast<PreRenderBatch::EdgeDetectionMethod>(i);

                    bool selected = batch.edgeDetectionMethod() == method;
                    if ( ImGui::MenuItem( EdgeMethodName( method ), "", &selected ) )
                    {
                        batch.edgeDetectionMethod( method );
                    }
                }

                ImGui::EndMenu();
            }

            if ( ImGui::BeginMenu( LOCALE_TEXT( "EDITOR_MENU_DEBUG_VIEWS" ) ) )
            {
                vector<std::tuple<string, I16, I16, bool>> viewNames = {};
                _context.gfx().getDebugViewNames( viewNames );

                eastl::set<I16> groups = {};
                for ( auto [name, groupID, index, enabled] : viewNames )
                {
                    if ( groupID != -1 )
                    {
                        groups.insert( groupID );
                    }

                    const string label = groupID == -1 ? name : Util::StringFormat( "({}) {}", groupID, name.c_str() );
                    if ( ImGui::MenuItem( label.c_str(), "", &enabled ) )
                    {
                        _context.gfx().toggleDebugView( index, enabled );
                    }
                }
                if ( !groups.empty() )
                {
                    ImGui::Separator();
                    for ( const I16 group : groups )
                    {
                        bool groupEnabled = _context.gfx().getDebugGroupState( group );
                        if ( ImGui::MenuItem( Util::StringFormat( LOCALE_TEXT( "EDITOR_MENU_ENABLE_GROUP" ), group ).c_str(), "", &groupEnabled ) )
                        {
                            _context.gfx().toggleDebugGroup( group, groupEnabled );
                        }
                    }
                }
                ImGui::EndMenu();
            }

            bool state = context().gui().showDebugCursor();
            if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_SHOW_CEGUI_CURSOR" ), "", &state ) )
            {
                context().gui().showDebugCursor( state );
            }

            ImGui::EndMenu();
        }
    }

    void MenuBar::drawHelpMenu( [[maybe_unused]] const bool modifierPressed )
    {
        if ( ImGui::BeginMenu( LOCALE_TEXT( "EDITOR_MENU_HELP" ) ) )
        {
            if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_ABOUT" ) ) )
            {
                _aboutPopup = true;
            }
            bool& sampleWindowEnabled = Attorney::EditorMenuBar::sampleWindowEnabled( _context.editor() );
            if ( ImGui::MenuItem( LOCALE_TEXT( "EDITOR_MENU_SAMPLE_WINDOW" ), nullptr, &sampleWindowEnabled ) )
            {

            }
            ImGui::Separator();

            ImGui::TextUnformatted( COPYRIGHT_TEXT );
            ImGui::Text( "Copyright(c) 2009 Ionut Cava" );
            ImGui::EndMenu();
        }
    }

    void MenuBar::spawnDebugObject( const DebugObject object, const bool modifierPressed ) const
    {
        if ( object == DebugObject::SPONZA)
        {
            ResourceDescriptor<Mesh> model( "Debug_Sponza" );
            model.assetLocation( Paths::g_modelsLocation );
            model.assetName( "glTF-Sample-Assets/Models/Sponza/glTF/Sponza.gltf" );
            model.flag( true );

            Handle<Mesh> spawnMesh = CreateResource( model );
            if ( spawnMesh == INVALID_HANDLE<Mesh> )
            {
                Attorney::EditorGeneralWidget::showStatusMessage( _context.editor(), LOCALE_TEXT( "EDITOR_MENU_ERR_LOAD_SPONZA" ), Time::SecondsToMilliseconds<F32>( 3 ), true );
            }

            if ( Attorney::EditorGeneralWidget::modalModelSpawn( _context.editor(), spawnMesh, !modifierPressed, float3{0.1f}, VECTOR3_ZERO ) )
            {
            }
        }
        else
        {
            Attorney::EditorGeneralWidget::showStatusMessage( _context.editor(), LOCALE_TEXT( "EDITOR_MENU_ERR_ONLY_SPONZA" ), Time::SecondsToMilliseconds<F32>( 3 ), true );
        }
    }
} //namespace Divide
