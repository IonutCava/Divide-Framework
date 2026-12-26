// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/MenuBar.h"
#include "Editor/Headers/Utils.h"

#include "Core/Headers/Kernel.h"
#include "Core/Headers/Application.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/DisplayManager.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"

#include "Editor/Headers/Editor.h"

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
#include "Rendering/Camera/Headers/Camera.h"
#include "Rendering/GlobalIllumination/Headers/VolumeGI.h"
#include "Rendering/Headers/Renderer.h"
#include "Rendering/PostFX/Headers/PostFX.h"
#include "Rendering/PostFX/Headers/PreRenderOperator.h"
#include "Rendering/Lighting/Headers/LightPool.h"

#include "GUI/Headers/GUI.h"

#include "Graphs/Headers/SceneGraph.h"
#include "Scenes/Headers/SceneEnvironmentProbePool.h"

#include "ECS/Components/Headers/BoundsComponent.h"
#include "ECS/Components/Headers/EnvironmentProbeComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"
#include "ECS/Systems/Headers/ECSManager.h"

#include "ECS/Systems/Headers/AnimationSystem.h"
#include "Geometry/Material/Headers/Material.h"
#include "Geometry/Material/Headers/MaterialEnums.h"

#include <imgui_internal.h>
#include <ImGuiMisc/imguifilesystem/imguifilesystem.h>
#include <IconsForkAwesome.h>
#include <ECS/SystemManager.h>

namespace Divide
{
    namespace
    {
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
                ImGui::MenuItem( "GPU selection requires the Vulkan renderer", "", false, false );
                return;
            }

            const std::span<const GPUAdapterInfo> adapters{ selection._adapters.data(), selection._adapters.size() };
            const GPUAdapterChoice saved = PickGPUAdapter( adapters,
                                                           std::string_view{ config.runtime.preferredGPU.c_str() },
                                                           std::string_view{ config.runtime.preferredGPUName.c_str() } );
            const bool automaticSaved = saved._outcome == GPUPreferenceOutcome::AUTOMATIC;
            const bool savedMatched = saved._outcome == GPUPreferenceOutcome::MATCHED_UUID || saved._outcome == GPUPreferenceOutcome::MATCHED_NAME;

            ImGui::TextDisabled( "Applies after restart" );
            const bool startupChoiceStillSaved = selection._preferredUUID == config.runtime.preferredGPU &&
                                                 selection._preferredName == config.runtime.preferredGPUName;
            if ( startupChoiceStillSaved && !GPUPreferenceHonoured( selection._outcome ) )
            {
                ImGui::TextColored( Util::ThemeColours::Current()._danger,
                                    "Saved GPU \"%s\" was not used (%s); running on the automatic choice.",
                                    selection._preferredName.empty() ? selection._preferredUUID.c_str() : selection._preferredName.c_str(),
                                    Names::gpuPreferenceOutcome[to_base( selection._outcome )] );
            }
            if ( saved._index != selection._activeIndex )
            {
                ImGui::TextColored( Util::ThemeColours::Current()._paused, "Restart to switch GPU." );
            }
            ImGui::Separator();

            const char* automaticName = selection._automaticIndex < adapters.size() ? adapters[selection._automaticIndex]._name.c_str() : "none";
            if ( ImGui::MenuItem( Util::StringFormat( "Automatic ({})", automaticName ).c_str(), "", automaticSaved ) )
            {
                GFXDevice::SetPreferredGPU( config, nullptr );
            }

            for ( size_t i = 0u; i < adapters.size(); ++i )
            {
                const GPUAdapterInfo& adapter = adapters[i];
                const string label = Util::StringFormat( "{} ({}, {:.1f} GiB){}##gpu{}",
                                                         adapter._name.c_str(),
                                                         Names::gpuAdapterType[to_base( adapter._type )],
                                                         to_F32( adapter._deviceLocalBytes / ( 1024u * 1024u ) ) / 1024.f,
                                                         i == selection._activeIndex ? " - active" : "",
                                                         i );
                if ( ImGui::MenuItem( label.c_str(), "", savedMatched && saved._index == i, adapter.supported() ) )
                {
                    GFXDevice::SetPreferredGPU( config, &adapter );
                }
                if ( !adapter.supported() && ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
                {
                    ImGui::SetTooltip( "Unsupported: %s%s%s",
                                       Names::gpuAdapterSupport[to_base( adapter._support )],
                                       adapter._supportDetail.empty() ? "" : " - ",
                                       adapter._supportDetail.c_str() );
                }
            }
        }

        I64 DefaultObjectIndex = 0u;
        SceneGraphNodeDescriptor g_nodeDescriptor;

        const string s_messages[] = {
            "Please wait while saving current scene! App may appear frozen or stuttery for up to 30 seconds ...",
            "Saved scene succesfully",
            "Failed to save all changes. See the log for details"
        };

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
                return "Scenes must be named!\n";
            }
            const auto sameName = [name]( const Str<256>& other ) { return Util::CompareIgnoreCase( name, other.c_str() ); };
            const vector<Str<256>> codedScenes = project.scenePool().customCodeScenes( false );
            if ( sameName( Config::DEFAULT_SCENE_NAME ) || sameName( Config::DELETED_FOLDER_NAME ) || std::ranges::any_of( codedScenes, sameName ) )
            {
                return "This scene name is reserved! Try a different name.\n";
            }
            if ( !Project::IsValidSceneName( name ) )
            {
                return "This scene name is too long, contains any of < > : \" / \\ | ? * or ends with a dot or a space!\n";
            }
            if ( project.isSceneNameTaken( name ) )
            {
                return "The project's Scenes folder already has a file or folder with this name! Try a different name.\n";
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
                return "This scene has its own C++ code. The copy will be a plain scene without it.";
            }
            if ( std::ranges::any_of( project.getSceneEntries(), [&name]( const SceneEntry& entry )
                 {
                     return entry._scriptEnabled && entry._name == name;
                 } ) )
            {
                return "The copy's scripts only run if \"sceneScripts\" in the project's config.xml lists its name. Restart the editor after adding it.";
            }
            return nullptr;
        }

        const char* EdgeMethodName( const PreRenderBatch::EdgeDetectionMethod method ) noexcept
        {
            switch ( method )
            {
                case PreRenderBatch::EdgeDetectionMethod::Depth: return "Depth";
                case PreRenderBatch::EdgeDetectionMethod::Luma: return "Luma";
                case PreRenderBatch::EdgeDetectionMethod::Colour: return "Colour";
                case PreRenderBatch::EdgeDetectionMethod::COUNT: break;
                default: break;
            }
            return "Unknown";
        }
    }


    MenuBar::MenuBar( PlatformContext& context, const bool mainMenu )
        : PlatformContextComponent( context )
        , _isMainMenu( mainMenu )
        , _sceneOpenDialog( true, true )
        , _sceneSaveDialog( true )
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
            drawHelpMenu( modifierPressed );
            drawTitleBandControls( readOnly, optionsOpen );

            ImGui::EndMainMenuBar();

            for ( vector<Handle<Texture>>::iterator it = std::begin( _previewTextures ); it != std::end( _previewTextures ); )
            {
                if ( Attorney::EditorGeneralWidget::modalTextureView( _context.editor(), Util::StringFormat( "Image Preview: {}", Get(*it)->resourceName().c_str() ).c_str(), *it, float2( 512, 512 ), true, false ) )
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
                Util::OpenCenteredPopup( "Confirm Close" );

                if ( ImGui::BeginPopupModal( "Confirm Close", nullptr, ImGuiWindowFlags_AlwaysAutoResize ) )
                {
                    ImGui::Text( "Are you sure you want to close the editor? You have unsaved items!" );
                    ImGui::Separator();

                    if ( Util::CancelButton( "Cancel", ImVec2( 120, 0 ) ) )
                    {
                        ImGui::CloseCurrentPopup();
                        _closePopup = false;
                    }
                    ImGui::SetItemDefaultFocus();
                    ImGui::SameLine();
                    if ( Util::ConfirmButton( "Yes", ImVec2( 120, 0 ) ) )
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
                Util::OpenCenteredPopup( "Error!" );
                if ( ImGui::BeginPopupModal( "Error!", nullptr, ImGuiWindowFlags_AlwaysAutoResize ) )
                {
                    ImGui::Text( _errorMsg.c_str() );
                    if ( ImGui::Button( "Ok" ) )
                    {
                        ImGui::CloseCurrentPopup();
                        _errorMsg.clear();
                    }
                    ImGui::EndPopup();
                }
            }

            if ( _newScenePopup )
            {
                Util::OpenCenteredPopup( "Create New Scene" );
                if ( ImGui::BeginPopupModal( "Create New Scene", nullptr, ImGuiWindowFlags_AlwaysAutoResize ) )
                {
                    static char buf[256];
                    ImGui::Text( "This will automatically load the newly created scene!\nWARNING: All unsaved changes will be lost!" );
                    ImGui::Text( "New Scene Name:" ); ImGui::SameLine();
                    if ( ImGui::InputText( "##New Scene Name:", &buf[0], 254 ) )
                    {

                    }
                    ImGui::Separator();
                    if ( Util::CancelButton( "Cancel", ImVec2( 120, 0 ) ) )
                    {
                        ImGui::CloseCurrentPopup();
                        _newScenePopup = false;
                    }
                    ImGui::SetItemDefaultFocus();
                    ImGui::SameLine();
                    if ( Util::ConfirmButton( "Create", ImVec2( 120, 0 ) ) )
                    {
                        ImGui::CloseCurrentPopup();
                        _newScenePopup = false;
                        SceneEntry newScene;
                        newScene._name = buf;

                        if ( newScene._name.empty() )
                        {
                            _errorMsg.append( "Scenes must be named!. \n" );
                        }
                        else if ( !Util::CompareIgnoreCase( newScene._name.c_str(), Config::DEFAULT_SCENE_NAME ) )
                        {
                            if ( !Attorney::EditorGeneralWidget::switchScene( _context.editor(), newScene, true ) )
                            {
                                _errorMsg.append( "Failed to create the scene! Check the logs for errors! \n" );
                            }
                        }
                        else
                        {
                            _errorMsg.append( "Tried to use a reserved name for a new scene! Try a different name. \n" );
                        }
                    }
                    ImGui::EndPopup();
                }
            }

            if ( _saveSceneAsPopup )
            {
                Util::OpenCenteredPopup( "Save Scene As ..." );
                if ( ImGui::BeginPopupModal( "Save Scene As ...", nullptr, ImGuiWindowFlags_AlwaysAutoResize ) )
                {
                    static char buf[256];
                    ImGui::Text( "Target Name:" ); ImGui::SameLine();
                    if ( ImGui::InputText( "##Target Name:", &buf[0], 254 ) )
                    {

                    }
                    static const char* warning = nullptr;
                    if ( ImGui::IsWindowAppearing() )
                    {
                        warning = SceneCopyWarning( *_context.kernel().projectManager()->activeProject() );
                    }
                    if ( warning != nullptr )
                    {
                        ImGui::TextUnformatted( warning );
                    }
                    ImGui::Separator();
                    if ( Util::CancelButton( "Cancel", ImVec2( 120, 0 ) ) )
                    {
                        ImGui::CloseCurrentPopup();
                        _saveSceneAsPopup = false;
                    }
                    ImGui::SetItemDefaultFocus();
                    ImGui::SameLine();
                    if ( Util::ConfirmButton( "Save", ImVec2( 120, 0 ) ) )
                    {
                        ImGui::CloseCurrentPopup();
                        _saveSceneAsPopup = false;

                        if ( const char* reason = SceneCopyNameBlockedReason( *_context.kernel().projectManager()->activeProject(), buf ) )
                        {
                            _errorMsg.append( reason );
                        }
                        else
                        {
                            const SceneEntry copy{ ._name = buf };
                            saveAndDrawModalPopup( &copy );
                        }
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

                Util::OpenCenteredPopup( "Confirm Quit" );
                if ( ImGui::BeginPopupModal( "Confirm Quit", nullptr, ImGuiWindowFlags_AlwaysAutoResize ) )
                {
                    ImGui::Text( "Are you sure you want to quit?" );
                    ImGui::NewLine();
                    static bool clearCache = false;
                    // Quitting stays allowed while the editor is read-only; deleting the cache does not
                    ImGui::BeginDisabled( readOnly );
                    ImGui::Checkbox( "Clear All Cache Items", &clearCache );
                    ImGui::EndDisabled();
                    ImGui::NewLine();
                    ImGui::Separator();

                    if ( Util::CancelButton( "Cancel", ImVec2( 120, 0 ) ) )
                    {
                        ImGui::CloseCurrentPopup();
                        _quitPopup = false;
                    }
                    ImGui::SetItemDefaultFocus();
                    ImGui::SameLine();
                    if ( Util::ConfirmButton( "Yes", ImVec2( 120, 0 ) ) )
                    {
                        ImGui::CloseCurrentPopup();
                        _quitPopup = false;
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
                Util::OpenCenteredPopup( "Confirm Restart" );
                if ( ImGui::BeginPopupModal( "Confirm Restart", nullptr, ImGuiWindowFlags_AlwaysAutoResize ) )
                {
                    ImGui::Text( "Are you sure you want to restart the application?" );
                    ImGui::NewLine();
                    static bool clearCache = false;
                    ImGui::Checkbox("Clear All Cache Items", &clearCache);
                    ImGui::NewLine();
                    ImGui::Separator();

                    if ( Util::CancelButton( "Cancel", ImVec2( 120, 0 ) ) )
                    {
                        ImGui::CloseCurrentPopup();
                        _restartPopup = false;
                    }
                    ImGui::SetItemDefaultFocus();
                    ImGui::SameLine();
                    if ( Util::ConfirmButton( "Yes", ImVec2( 120, 0 ) ) )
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
                Util::OpenCenteredPopup( "Saving Scene" );
                if ( ImGui::BeginPopupModal( "Saving Scene", nullptr, ImGuiWindowFlags_AlwaysAutoResize ) )
                {
                    while ( g_saveSceneParams._messages.try_dequeue( g_saveSceneParams._saveMessage ) )
                    {
                        ++g_saveSceneParams._saveProgress;
                    }

                    constexpr U32 maxSize = 40u;
                    const U32 ident = MAP( g_saveSceneParams._saveProgress, 0u, g_saveSceneParams._saveElementCount, 0u, maxSize - 5u /*overestimate a bit*/ );

                    ImGui::Text( "Saving Scene!\n\n%s", g_saveSceneParams._saveMessage.c_str() );
                    ImGui::Separator();

                    string progress;
                    for ( U32 i = 0u; i < maxSize; ++i )
                    {
                        progress.append( i < ident ? "~" : " " );
                    }
                    ImGui::Text( "[%s]", progress.c_str() );
                    ImGui::Separator();

                    if ( g_saveSceneParams._closePopup )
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
                    Util::OpenCenteredPopup( "Create Primitive" );
                    if ( ImGui::BeginPopupModal( "Create Primitive", nullptr, ImGuiWindowFlags_AlwaysAutoResize ) )
                    {
                        ImGui::Text( "Create a new [ %s ]?", Names::sceneNodeType[to_base( _newPrimitiveType )] );
                        ImGui::Separator();

                        static char buf[64];
                        ImGui::Text( "Name:" ); ImGui::SameLine();
                        if ( ImGui::InputText( "##Name:", &buf[0], 61 ) )
                        {
                            g_nodeDescriptor._name = buf;
                        }

                        switch ( _newPrimitiveType )
                        {
                            case SceneNodeType::TYPE_SPHERE_3D:
                                ImGui::InputFloat( "Radius", &sphereRadius );
                                ImGui::InputScalar( "Resolution", ImGuiDataType_U32, &resolution );
                                break;
                            case SceneNodeType::TYPE_BOX_3D:
                                Util::DrawVec<F32, 3, false>( ImGuiDataType_Float, "Side length", Util::FieldLabels, sides._v, false, false, 0.1f, 0.001f, 10000.f );
                                break;
                            case SceneNodeType::TYPE_QUAD_3D:
                                Util::DrawVec<F32, 2, false>( ImGuiDataType_Float, "Side length", Util::FieldLabels, sides._v, false, false, 0.1f, 0.001f, 10000.f );
                                ImGui::Checkbox( "Double Sided", &doubleSided );
                                break;
                            default: break;
                        }
                        if ( Util::CancelButton( "Cancel", ImVec2( 120, 0 ) ) )
                        {
                            ImGui::CloseCurrentPopup();
                            _newPrimitiveType = SceneNodeType::COUNT;
                        }
                        ImGui::SetItemDefaultFocus();
                        ImGui::SameLine();
                        const bool simulationPlaying = _context.editor().simulationState() == SimulationState::PLAYING;
                        ImGui::BeginDisabled( g_nodeDescriptor._name.empty() || simulationPlaying );
                        const bool confirmed = Util::ConfirmButton( "Create", ImVec2( 120, 0 ) );
                        ImGui::EndDisabled();
                        if ( simulationPlaying && ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
                        {
                            ImGui::SetTooltip( "Pause or stop the simulation to add nodes" );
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
            if ( _newLightingVolume )
            {
                createLightingVolume();
                _newLightingVolume = false;
            }
        }

        if (readOnly)
        {
            ImGui::EndDisabled();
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

        const auto closeDialog = [this]( const bool success )
        {
            Attorney::EditorGeneralWidget::showStatusMessage( _context.editor(), s_messages[success ? 1 : 2], Time::SecondsToMilliseconds<F32>( 6 ), !success );
            g_saveSceneParams._closePopup = true;
        };

        _savePopup = copy != nullptr ? _context.kernel().projectManager()->saveActiveSceneCopy( *copy, messageCbk, closeDialog )
                                     : Attorney::EditorGeneralWidget::saveSceneChanges( _context.editor(), messageCbk, closeDialog );
        if ( _savePopup )
        {
            Attorney::EditorGeneralWidget::showStatusMessage( _context.editor(), s_messages[0], Time::SecondsToMilliseconds<F32>( 6 ), false );
        }
        else
        {
            _errorMsg.append( "Error occurred while saving the current scene!\n Try again or check the logs for errors!\n" );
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

        const Util::ThemeColours::Palette& palette = Util::ThemeColours::Current();
        const bool sceneStopped = _context.kernel().projectManager()->activeProject()->getActiveScene() == nullptr;
        const ImVec4 background = ImGui::GetStyleColorVec4( ImGuiCol_WindowBg );
        const F32 backgroundLuminance = background.x * 0.2126f + background.y * 0.7152f + background.z * 0.0722f;
        const bool lightTheme = backgroundLuminance >= 0.5f;
        const ImVec4 lightGradientPaused( 1.f, 0.82f, 0.1f, 1.f );
        const ImVec4 lightGradientStopped( 0.878f, 0.302f, 0.302f, 1.f );
        const ImVec4 stateColour = sceneStopped ? (lightTheme ? lightGradientStopped : palette._danger) :
                                   _context.editor().simulationPaused() ? (lightTheme ? lightGradientPaused : palette._paused) :
                                                                         palette._playing;
        const F32 gradientAlpha = lightTheme ? 1.f : 0.14f;
        const ImU32 gradientStart = ImGui::GetColorU32( ImVec4( stateColour.x, stateColour.y, stateColour.z, gradientAlpha ) );
        const ImU32 gradientEnd = ImGui::GetColorU32( ImVec4( stateColour.x, stateColour.y, stateColour.z, 0.f ) );
        const F32 gradientWidth = std::max( fontSize * 30.f, bar.GetWidth() * 0.45f );
        const ImVec2 gradientMax( std::min( bar.Min.x + gradientWidth, bar.Max.x ), bar.Max.y );
        drawList->AddRectFilledMultiColor( bar.Min, gradientMax, gradientStart, gradientEnd, gradientEnd, gradientStart );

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
                ImGui::SetTooltip( "About Divide Framework" );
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

            if ( chromeButton( "##QuitButton", ICON_FK_TIMES, "Quit", Util::ThemeColours::Current()._danger, true ) )
            {
                _quitPopup = true;
            }

            if ( showWindowButtons && canMaximize && chromeButton( "##MaximizeButton",
                                              maximized ? ICON_FK_WINDOW_RESTORE : ICON_FK_WINDOW_MAXIMIZE,
                                              maximized ? "Restore" : "Maximise",
                                              ImGui::GetStyleColorVec4( ImGuiCol_ButtonHovered ) ) )
            {
                mainWindow.maximized( !maximized );
            }

            if ( showWindowButtons && chromeButton( "##MinimizeButton", ICON_FK_WINDOW_MINIMIZE, "Minimise", ImGui::GetStyleColorVec4( ImGuiCol_ButtonHovered ) ) )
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
            { deviceName.empty() ? "Unknown GPU" : deviceName.c_str(), pinnedColour, 0u },
            { "] - [Frame #", neutral, 0u },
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
            FormatInto( gpuText, "N/A" );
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
            { " FPS", fpsColour, 0u },
            { " | ", neutral, 0u },
            { "Frame: ", frameColour, 0u },
            { frameText, frameColour, 3u },
            { " ms", frameColour, 0u },
            { " | ", neutral, 0u },
            { "GPU: ", gpuColour, 0u },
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
        const char* label = ICON_FK_INFO_CIRCLE " Diagnostics###FrameDiagnosticsButton";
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
        ImGui::SetItemTooltip( "Frame diagnostics: runtime, interpolation alpha and simulation updates" );

        const F32 popupWidth = std::max( 1.f, std::min( fontSize * 36.f, ImGui::GetMainViewport()->WorkSize.x - fontSize * 2.f ) );
        ImGui::SetNextWindowSizeConstraints( ImVec2( 0.f, 0.f ), ImVec2( popupWidth, FLT_MAX ) );
        if ( ImGui::BeginPopup( "Frame diagnostics" ) )
        {
            ImGui::PushTextWrapPos( 0.f );
            const FrameStatus& status = _context.kernel().frameStatus();
            ImGui::TextUnformatted( "Frame diagnostics" );
            ImGui::Separator();
            ImGui::Text( "Runtime: %u s", status._runtimeSeconds );
            ImGui::Text( "Interpolation alpha: %.2f", status._alpha );
            ImGui::Text( "Simulation updates: %u", to_U32( status._updateLoops ) );
            ImGui::Separator();
            ImGui::TextDisabled( "Frame includes presentation, GPU and frame-cap waits." );
            const I16 frameRateLimit = _context.config().runtime.frameRateLimit;
            if ( frameRateLimit > 0 )
            {
                ImGui::Text( "Limit: %d FPS (%.2f ms budget, 2%% pacing tolerance)",
                             to_I32( frameRateLimit ), 1000.f / to_F32( frameRateLimit ) );
                ImGui::TextDisabled( "Amber: budget missed. Red: 25%% or more over budget." );
            }
            else
            {
                ImGui::TextDisabled( "Uncapped (%.2f ms target budget)", 1000.f / Config::TARGET_FRAME_RATE );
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

        constexpr const char* popupName = "About Divide Framework";
        Util::OpenCenteredPopup( popupName );
        if ( ImGui::BeginPopupModal( popupName, nullptr, ImGuiWindowFlags_AlwaysAutoResize ) )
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
            ImGui::TextDisabled( "A C++23 game engine and editor" );
            ImGui::Spacing();
            ImGui::TextUnformatted( "Copyright(c) 2018 DIVIDE - Studio" );
            ImGui::TextUnformatted( "Copyright(c) 2009 Ionut Cava" );
            ImGui::TextLinkOpenURL( "github.com/IonutCava/Divide-Framework", "https://github.com/IonutCava/Divide-Framework" );
            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();

            const bool close = ImGui::Button( "Close", ImVec2( ImGui::GetFontSize() * 8.f, 0.f ) ) || ImGui::IsKeyPressed( ImGuiKey_Escape );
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
        const ImVec2 size( fontSize * 1.95f, ImGui::GetFrameHeight() );
        const F32 buttonSpacing = fontSize * 0.55f;
        const F32 controlsSpacing = fontSize * (hasWindowControls ? 2.4f : 0.8f);
        const F32 left = rightLimit - controlsSpacing - size.x * 3.f - buttonSpacing * 2.f;
        if ( !_isMainMenu || left < leftLimit )
        {
            return rightLimit;
        }

        const ImRect bar = ImGui::GetCurrentWindow()->MenuBarRect();
        const F32 top = bar.Min.y + (bar.GetHeight() - size.y) * 0.5f;

        struct ThemeButton
        {
            I32 _selection;
            const char* _icon;
            const char* _id;
            const char* _tooltip;
        };
        constexpr ThemeButton buttons[] = {
            { EditorTheme::DIVIDE_LIGHT, ICON_FK_SUN_O, "##ThemeLight", "Light" },
            { EditorTheme::DIVIDE_DARK, ICON_FK_MOON_O, "##ThemeDark", "Dark" },
            { EditorTheme::SYSTEM, ICON_FK_DESKTOP, "##ThemeSystem", "Follow system appearance" },
        };

        Editor& editor = _context.editor();
        const I32 selection = Attorney::EditorMenuBar::getTheme( editor );
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        F32 buttonX = left;
        for ( const ThemeButton& theme : buttons )
        {
            const ImVec2 buttonPos( buttonX, top );
            ImGui::SetCursorScreenPos( buttonPos );
            const bool pressed = ImGui::InvisibleButton( theme._id, size, ImGuiButtonFlags_EnableNav );
            const ImGuiID buttonID = ImGui::GetItemID();
            const bool hovered = ImGui::IsItemHovered();
            const bool selected = selection == theme._selection;
            const ImGuiCol buttonColour = selected ? ImGuiCol_ButtonActive : ImGuiCol_ButtonHovered;
            if ( selected || hovered )
            {
                drawList->AddRectFilled( buttonPos,
                                         buttonPos + size,
                                         ImGui::GetColorU32( buttonColour ),
                                         ImGui::GetStyle().FrameRounding );
            }

            const ImVec2 iconSize = ImGui::CalcTextSize( theme._icon );
            const ImVec2 iconPos( buttonPos.x + (size.x - iconSize.x) * 0.5f,
                                  buttonPos.y + (size.y - iconSize.y) * 0.5f );
            drawList->AddText( iconPos, ImGui::GetColorU32( ImGuiCol_Text ), theme._icon );
            ImGui::RenderNavCursor( ImRect( buttonPos, buttonPos + size ), buttonID, ImGuiNavRenderCursorFlags_Compact );

            if ( pressed )
            {
                if ( selection != theme._selection )
                {
                    static UndoEntry<I32> undo = {};
                    undo._type = PushConstantType::INT;
                    undo._name = "Theme Selection";
                    undo._editsScene = false;
                    undo._oldVal = selection;
                    undo._newVal = theme._selection;
                    undo._dataSetter = [this]( const I32& data )
                    {
                        Attorney::EditorMenuBar::setTheme( _context.editor(), data );
                    };
                    editor.registerUndoEntry( undo );
                }
                Attorney::EditorMenuBar::setTheme( editor, theme._selection );
            }
            ImGui::SetItemTooltip( "%s", theme._tooltip );
            buttonX += size.x + buttonSpacing;
        }
        if ( hasWindowControls )
        {
            const F32 dividerX = rightLimit - controlsSpacing * 0.5f;
            const F32 dividerPad = size.y * 0.15f;
            drawList->AddLine( ImVec2( dividerX, top + dividerPad ),
                               ImVec2( dividerX, top + size.y - dividerPad ),
                               ImGui::GetColorU32( ImGuiCol_Separator ) );
        }
        return left;
    }

    F32 MenuBar::drawUIScaleControl( const F32 leftLimit, const F32 rightLimit ) const
    {
        constexpr const char* label = "Scale";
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
        if ( ImGui::BeginCombo( "##UIScale", preview, ImGuiComboFlags_HeightLarge ) )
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
        ImGui::SetItemTooltip( "UI scale" );

        const F32 dividerX = rightLimit - groupGap * 0.5f;
        const F32 dividerPad = frameHeight * 0.15f;
        drawList->AddLine( ImVec2( dividerX, top + dividerPad ),
                           ImVec2( dividerX, top + frameHeight - dividerPad ),
                           ImGui::GetColorU32( ImGuiCol_Separator ) );
        return left;
    }

    void MenuBar::drawFileMenu( [[maybe_unused]] const bool modifierPressed )
    {
        if ( ImGui::BeginMenu( "File" ) )
        {
            const bool hasUnsavedElements = Attorney::EditorGeneralWidget::hasUnsavedSceneChanges( _context.editor() );
            const bool isDefaultScene = Attorney::EditorGeneralWidget::isDefaultScene( _context.editor() );


            const auto& projectList = Attorney::EditorMenuBar::getProjectList( _context.editor() );
            if ( ImGui::BeginMenu( "Open Project", !projectList.empty() ) )
            {
                bool success = true;
                for ( size_t i = 0u; i < projectList.size(); ++i )
                {
                    if ( ImGui::MenuItem( projectList[i]._name.c_str() ) )
                    {
                        if (!Attorney::EditorMenuBar::openProject( _context.editor(), projectList[i] ))
                        {
                            success = false;
                            _errorMsg.append( Util::StringFormat( "Error occurred while trying to open project [ {} ]\n Try again or check the logs for errors!\n", projectList[i]._name.c_str()) );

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

            if ( ImGui::MenuItem( "New Scene", "Ctrl+N", false, true ) )
            {
                if ( hasUnsavedElements && !isDefaultScene )
                {
                    saveAndDrawModalPopup();
                }
                _newScenePopup = true;
            }

            const SceneEntries& sceneList = Attorney::EditorMenuBar::getSceneList( _context.editor() );
            if ( ImGui::BeginMenu("Open Scene", !sceneList.empty()) )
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
            if ( ImGui::BeginMenu( "Open Recent", !recentSceneList.empty() ) )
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

            if ( ImGui::MenuItem( modifierPressed ? (ICON_FK_FLOPPY_O" Save Scene (Forced)") : (ICON_FK_FLOPPY_O" Save Scene"), "", false, hasUnsavedElements || isDefaultScene || modifierPressed ) )
            {
                if ( isDefaultScene )
                {
                    _saveSceneAsPopup = true;
                }
                else
                {
                    saveAndDrawModalPopup();
                }
            }
            if ( modifierPressed )
            {
                Util::AddUnderLine();
            }

            if ( ImGui::MenuItem( ICON_FK_FLOPPY_O" Save Scene As" ) )
            {
                _saveSceneAsPopup = true;
            }

            ImGui::Separator();
            if ( ImGui::BeginMenu( "Options" ) )
            {
                GFXDevice& gfx = _context.gfx();
                const Configuration& config = _context.config();

                bool musicEnabled = config.audio.enableMusic;
                if ( ImGui::MenuItem( "Music", "", &musicEnabled ) )
                {
                    _context.sfx().setMusicEnabled( musicEnabled );
                }

                if ( ImGui::BeginMenu( "MSAA" ) )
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

                if ( ImGui::BeginMenu( "Render GPU" ) )
                {
                    DrawRenderGPUMenu( _context.config() );
                    ImGui::EndMenu();
                }

                for ( U8 type = 0; type < to_U8( ShadowType::COUNT ); ++type )
                {
                    const ShadowType sType = static_cast<ShadowType>(type);
                    if ( sType != ShadowType::CUBEMAP &&
                         ImGui::BeginMenu( Util::StringFormat( "{} ShadowMap MSAA", Names::shadowType[type] ).c_str() ) )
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
                if ( ImGui::MenuItem( "Soft Directional Shadows", "", &softShadows ) )
                {
                    _context.config().rendering.shadowMapping.csm.softShadows = softShadows;
                    _context.config().changed( true );
                }
                if ( ImGui::BeginMenu( "Local Shadows" ) )
                {
                    auto& shadows = _context.config().rendering.shadowMapping;
                    const bool soft = shadows.localSoftShadows;
                    const bool low = shadows.lowQualityLocalShadows;
                    if ( ImGui::MenuItem( "Hard", "", !soft ) )
                    {
                        shadows.localSoftShadows = false;
                        _context.config().changed( true );
                    }
                    if ( ImGui::MenuItem( "Low (16 samples)", "", soft && low ) )
                    {
                        shadows.localSoftShadows = true;
                        shadows.lowQualityLocalShadows = true;
                        _context.config().changed( true );
                    }
                    if ( ImGui::MenuItem( "High (32 samples)", "", soft && !low ) )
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
            ImGui::MenuItem( "Editor options", "", &options );

            ImGui::Separator();
            if ( ImGui::BeginMenu( "Export Game" ) )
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
                        Attorney::EditorGeneralWidget::showStatusMessage( _context.editor(), Util::StringFormat( "Exported game for [ {} ]!", platform ), Time::SecondsToMilliseconds<F32>( 3.0f ), false );
                        break;
                    }
                    ImGui::EndDisabled();
                }

                ImGui::EndMenu();
            }
            ImGui::Separator();
            if ( ImGui::MenuItem( "Close Editor" ) )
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

            if ( ImGui::MenuItem( "Restart" ) )
            {
                _restartPopup = true;
            }

            if ( ImGui::MenuItem( "Quit", "Alt+F4" ) )
            {
                _quitPopup = true;
            }

            ImGui::EndMenu();
        }
    }

    void MenuBar::drawEditMenu( [[maybe_unused]] const bool modifierPressed ) const
    {
        if ( ImGui::BeginMenu( "Edit" ) )
        {
            const bool editing = _context.editor().simulationPaused();
            if ( ImGui::MenuItem( "Undo", "CTRL+Z", false, editing && _context.editor().UndoStackSize() > 0 ) )
            {
                if ( !_context.editor().Undo() )
                {
                    Attorney::EditorGeneralWidget::showStatusMessage( _context.editor(), "ERROR: Undo failed!", Time::SecondsToMilliseconds<F32>( 3.0f ), true );
                }
            }

            if ( ImGui::MenuItem( "Redo", "CTRL+Y", false, editing && _context.editor().RedoStackSize() > 0 ) )
            {
                if ( !_context.editor().Redo() )
                {
                    Attorney::EditorGeneralWidget::showStatusMessage( _context.editor(), "ERROR: Redo failed!", Time::SecondsToMilliseconds<F32>( 3.0f ), true );
                }
            }

            ImGui::Separator();

            if ( ImGui::MenuItem( "Cut", "CTRL+X", false, false ) )
            {
            }

            if ( ImGui::MenuItem( "Copy", "CTRL+C", false, false ) )
            {
            }

            if ( ImGui::MenuItem( "Paste", "CTRL+V", false, false ) )
            {
            }

            ImGui::Separator();
            ImGui::EndMenu();
        }
    }

    void MenuBar::drawProjectMenu( [[maybe_unused]] const bool modifierPressed ) const
    {
        if ( ImGui::BeginMenu( "Project" ) )
        {
            if ( ImGui::MenuItem( "Configuration", "", false, false ) )
            {
            }

            ImGui::EndMenu();
        }
    }
    void MenuBar::drawObjectMenu( const bool modifierPressed )
    {
        if ( ImGui::BeginMenu( "Object" ) )
        {
            const bool canCreate = _context.editor().simulationState() != SimulationState::PLAYING;
            if ( ImGui::BeginMenu( "New Primitive", canCreate ) )
            {
                if ( ImGui::MenuItem( "Sphere" ) )
                {
                    g_nodeDescriptor = {};
                    _newPrimitiveType = SceneNodeType::TYPE_SPHERE_3D;
                }
                if ( modifierPressed )
                {
                    Util::AddUnderLine();
                }
                if ( ImGui::MenuItem( "Box" ) )
                {
                    g_nodeDescriptor = {};
                    _newPrimitiveType = SceneNodeType::TYPE_BOX_3D;
                }
                if ( modifierPressed )
                {
                    Util::AddUnderLine();
                }
                if ( ImGui::MenuItem( "Plane" ) )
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
            if ( ImGui::MenuItem( "New Lighting Volume", nullptr, false, canCreate ) )
            {
                _newLightingVolume = true;
            }
            if ( ImGui::IsItemHovered() )
            {
                ImGui::SetTooltip( "A box with its own indirect light. Fits the selected objects, if there are any." );
            }
            if ( ImGui::BeginMenu( "Debug Objects", canCreate ) )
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
        if ( ImGui::BeginMenu( "Tools" ) )
        {
            const bool memEditorEnabled = Attorney::EditorMenuBar::memoryEditorEnabled( _context.editor() );
            if ( ImGui::MenuItem( "Memory Editor", nullptr, memEditorEnabled ) )
            {
                Attorney::EditorMenuBar::toggleMemoryEditor( _context.editor(), !memEditorEnabled );
                if ( !_context.editor().saveToXML() )
                {
                    Attorney::EditorGeneralWidget::showStatusMessage( _context.editor(), "ERROR: Save failed!", Time::SecondsToMilliseconds<F32>( 3.0f ), true );
                }
            }

            if ( ImGui::BeginMenu( "Render Targets" ) )
            {
                const GFXRTPool& pool = _context.gfx().renderTargetPool();
                for ( auto& rt : pool.getRenderTargets() )
                {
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
        if ( ImGui::BeginMenu( "Window" ) )
        {
            bool& sampleWindowEnabled = Attorney::EditorMenuBar::sampleWindowEnabled( _context.editor() );
            if ( ImGui::MenuItem( "Sample Window", nullptr, &sampleWindowEnabled ) )
            {

            }
            ImGui::EndMenu();
        }
    }

    void MenuBar::drawPostFXMenu( [[maybe_unused]] const bool modifierPressed ) const
    {
        if ( ImGui::BeginMenu( "PostFX" ) )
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
        if ( ImGui::BeginMenu( "Debug" ) )
        {
            if ( ImGui::BeginMenu( "BRDF Settings" ) )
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
                ImGui::EndMenu();
            }

            SceneEnvironmentProbePool* envProbPool = Attorney::EditorGeneralWidget::getActiveEnvProbePool( _context.editor() );
            LightPool& pool = Attorney::EditorGeneralWidget::getActiveLightPool( _context.editor() );

            if ( ImGui::BeginMenu( "Render Filters" ) )
            {
                Configuration::Debug::RenderFilter& renderFilters = _context.config().debug.renderFilter;
                bool configDirty = false;
                if ( ImGui::MenuItem( "MESHES", "", &renderFilters.meshes ) )
                {
                    configDirty = true;
                }
                if ( ImGui::MenuItem( "PARTICLES", "", &renderFilters.particles ) )
                {
                    configDirty = true;
                }
                if ( ImGui::MenuItem( "PRIMITIVES", "", &renderFilters.primitives ) )
                {
                    configDirty = true;
                }
                if ( ImGui::MenuItem( "SKY", "", &renderFilters.sky ) )
                {
                    configDirty = true;
                }
                if ( ImGui::MenuItem( "TERRAIN", "", &renderFilters.terrain ) )
                {
                    configDirty = true;
                }
                if ( ImGui::MenuItem( "VEGETATION", "", &renderFilters.vegetation ) )
                {
                    configDirty = true;
                }
                if ( ImGui::MenuItem( "WATER", "", &renderFilters.water ) )
                {
                    configDirty = true;
                }
                if ( ImGui::MenuItem( "DECALS", "", &renderFilters.decals ) )
                {
                    configDirty = true;
                }
                if ( configDirty )
                {
                    _context.config().changed( true );
                }
                ImGui::EndMenu();
            }

            if ( ImGui::BeginMenu( "Toggle Light Types" ) )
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

            if ( ImGui::BeginMenu( "Global Illumination" ) )
            {
                VolumeGI& volumeGI = _context.gfx().getRenderer().volumeGI();
                const auto viewEntry = [&volumeGI]( const char* name, const VolumeGI::DebugView view )
                {
                    if ( ImGui::MenuItem( name, "", volumeGI.debugView() == view, volumeGI.probeBuffer() != nullptr ) )
                    {
                        volumeGI.debugView( view );
                    }
                };
                viewEntry( "Normal View", VolumeGI::DebugView::NONE );
                viewEntry( "What the Probes See", VolumeGI::DebugView::WORLD );
                viewEntry( "Light in the Probes", VolumeGI::DebugView::PROBES );
                ImGui::EndMenu();
            }

            if ( ImGui::BeginMenu( "Select Env Probe" ) )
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

                if ( ImGui::MenuItem( "Sky Light", "", &debuggingSkyLight ) )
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

            if ( ImGui::BeginMenu( "Select Debug light" ) )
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
                        ImGui::Text( TypeUtil::LightTypeToString( type ) );
                    }
                }
                if ( ImGui::BeginMenu( "Shadow enabled" ) )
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
            if ( ImGui::MenuItem( "Draw Light Impostors", "", &lightImpostors ) )
            {
                pool.lightImpostorsEnabled( lightImpostors );
            }

            const ECSManager& ecsManager = _context.kernel().projectManager()->activeProject()->getActiveScene()->sceneGraph()->GetECSManager();
            bool playAnimations = ecsManager.ecsEngine().GetSystemManager()->GetSystem<AnimationSystem>()->getAnimationState();

            if ( ImGui::MenuItem( "Play animations", "", &playAnimations ) )
            {
                ecsManager.ecsEngine().GetSystemManager()->GetSystem<AnimationSystem>()->toggleAnimationState( playAnimations );
            }

            if ( ImGui::BeginMenu( "Debug Gizmos" ) )
            {
                ProjectManager* projectManager = context().kernel().projectManager().get();
                SceneRenderState& renderState = projectManager->activeProject()->getActiveScene()->state()->renderState();

                bool temp = renderState.isEnabledOption( SceneRenderState::RenderOptions::RENDER_AABB );
                if ( ImGui::MenuItem( "Show AABBs", "", &temp ) )
                {
                    Console::d_printfn( LOCALE_STR( "TOGGLE_SCENE_BOUNDING_BOXES" ), temp ? "On" : "Off" );
                    renderState.toggleOption( SceneRenderState::RenderOptions::RENDER_AABB, temp );
                }
                temp = renderState.isEnabledOption( SceneRenderState::RenderOptions::RENDER_OBB );
                if ( ImGui::MenuItem( "Show OBBs", "", &temp ) )
                {
                    Console::d_printfn( LOCALE_STR( "TOGGLE_SCENE_ORIENTED_BOUNDING_BOXES" ), temp ? "On" : "Off" );
                    renderState.toggleOption( SceneRenderState::RenderOptions::RENDER_OBB, temp );
                }
                temp = renderState.isEnabledOption( SceneRenderState::RenderOptions::RENDER_BSPHERES );
                if ( ImGui::MenuItem( "Show bounding spheres", "", &temp ) )
                {
                    Console::d_printfn( LOCALE_STR( "TOGGLE_SCENE_BOUNDING_SPHERES" ), temp ? "On" : "Off" );
                    renderState.toggleOption( SceneRenderState::RenderOptions::RENDER_BSPHERES, temp );
                }
                temp = renderState.isEnabledOption( SceneRenderState::RenderOptions::RENDER_SKELETONS );
                if ( ImGui::MenuItem( "Show skeletons", "", &temp ) )
                {
                    Console::d_printfn( LOCALE_STR( "TOGGLE_SCENE_SKELETONS" ), temp ? "On" : "Off" );
                    renderState.toggleOption( SceneRenderState::RenderOptions::RENDER_SKELETONS, temp );
                }
                temp = Attorney::EditorGeneralWidget::getSceneGizmoEnabled( _context.editor() );
                if ( ImGui::MenuItem( "Show scene axis", "", &temp ) )
                {
                    Console::d_printfn( LOCALE_STR( "TOGGLE_SCENE_AXIS_GIZMO" ) );
                    Attorney::EditorGeneralWidget::setSceneGizmoEnabled( _context.editor(), temp );
                }
                temp = renderState.isEnabledOption( SceneRenderState::RenderOptions::SELECTION_GIZMO );
                if ( ImGui::MenuItem( "Show selection axis", "", &temp ) )
                {
                    renderState.toggleOption( SceneRenderState::RenderOptions::SELECTION_GIZMO, temp );
                }
                temp = renderState.isEnabledOption( SceneRenderState::RenderOptions::ALL_GIZMOS );
                if ( ImGui::MenuItem( "Show all axis", "", &temp ) )
                {
                    renderState.toggleOption( SceneRenderState::RenderOptions::ALL_GIZMOS, temp );
                }
                temp = renderState.isEnabledOption( SceneRenderState::RenderOptions::RENDER_GEOMETRY );
                if ( ImGui::MenuItem( "Render geometry", "", &temp ) )
                {
                    renderState.toggleOption( SceneRenderState::RenderOptions::RENDER_GEOMETRY, temp );
                }
                temp = renderState.isEnabledOption( SceneRenderState::RenderOptions::RENDER_WIREFRAME );
                if ( ImGui::MenuItem( "Render wireframe", "", &temp ) )
                {
                    renderState.toggleOption( SceneRenderState::RenderOptions::RENDER_WIREFRAME, temp );
                }
                temp = renderState.isEnabledOption( SceneRenderState::RenderOptions::RENDER_CUSTOM_PRIMITIVES );
                if ( ImGui::MenuItem( "Render custom gismos", "", &temp ) )
                {
                    renderState.toggleOption( SceneRenderState::RenderOptions::RENDER_CUSTOM_PRIMITIVES, temp );
                }
                ImGui::EndMenu();
            }

            if ( ImGui::BeginMenu( "Edge Detection Method" ) )
            {

                PreRenderBatch& batch = _context.gfx().getRenderer().postFX().getFilterBatch();
                bool noneSelected = batch.edgeDetectionMethod() == PreRenderBatch::EdgeDetectionMethod::COUNT;
                if ( ImGui::MenuItem( "None", "", &noneSelected ) )
                {
                    batch.edgeDetectionMethod( PreRenderBatch::EdgeDetectionMethod::COUNT );
                }

                for ( U8 i = 0; i < to_U8( PreRenderBatch::EdgeDetectionMethod::COUNT ) + 1; ++i )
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

            if ( ImGui::BeginMenu( "Debug Views" ) )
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
                        if ( ImGui::MenuItem( Util::StringFormat( "Enable Group [ {} ]", group ).c_str(), "", &groupEnabled ) )
                        {
                            _context.gfx().toggleDebugGroup( group, groupEnabled );
                        }
                    }
                }
                ImGui::EndMenu();
            }

            bool state = context().gui().showDebugCursor();
            if ( ImGui::MenuItem( "Show CEGUI Debug Cursor", "", &state ) )
            {
                context().gui().showDebugCursor( state );
            }

            ImGui::EndMenu();
        }
    }

    void MenuBar::drawHelpMenu( [[maybe_unused]] const bool modifierPressed )
    {
        if ( ImGui::BeginMenu( "Help" ) )
        {
            if ( ImGui::MenuItem( "About" ) )
            {
                _aboutPopup = true;
            }
            bool& sampleWindowEnabled = Attorney::EditorMenuBar::sampleWindowEnabled( _context.editor() );
            if ( ImGui::MenuItem( "Sample Window", nullptr, &sampleWindowEnabled ) )
            {

            }
            ImGui::Separator();

            ImGui::Text( "Copyright(c) 2018 DIVIDE - Studio" );
            ImGui::Text( "Copyright(c) 2009 Ionut Cava" );
            ImGui::EndMenu();
        }
    }

    void MenuBar::createLightingVolume() const
    {
        constexpr F32 MARGIN = 0.5f; // Metres
        constexpr F32 SPAWN_DISTANCE = 10.f; // Metres

        ProjectManager& projectManager = *_context.kernel().projectManager();
        Scene& scene = *projectManager.activeProject()->getActiveScene();
        SceneGraph& graph = *scene.sceneGraph();

        BoundingBox bounds{};
        bounds.reset();
        bool fitsSelection = false;
        const Selections& selections = scene.getCurrentSelection();
        for ( U8 i = 0u; i < selections._selectionCount; ++i )
        {
            const SceneGraphNode* node = graph.findNode( selections._selections[i] );
            const BoundsComponent* nodeBounds = node != nullptr ? node->get<BoundsComponent>() : nullptr;
            if ( nodeBounds != nullptr && !node->HasComponents( ComponentType::ENVIRONMENT_PROBE ) )
            {
                bounds.add( nodeBounds->getBoundingBox() );
                fitsSelection = true;
            }
        }

        SceneGraphNodeDescriptor descriptor;
        for ( U32 i = 1u; descriptor._name.empty() || graph.findNode( Str<128>( descriptor._name.c_str() ) ) != nullptr; ++i )
        {
            Util::StringFormatTo( descriptor._name, "Lighting Volume {}", i );
        }
        descriptor._nodeHandle = FromHandle( CreateResource( ResourceDescriptor<TransformNode>{ descriptor._name } ) );
        descriptor._usageContext = NodeUsageContext::NODE_STATIC;
        descriptor._componentMask = to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::BOUNDS ) | to_base( ComponentType::ENVIRONMENT_PROBE );
        SceneGraphNode* node = graph.getRoot()->addChildNode( descriptor );
        node->get<BoundsComponent>()->collisionsEnabled( false );

        if ( fitsSelection )
        {
            node->get<TransformComponent>()->setPosition( bounds.getCenter() );
            node->get<EnvironmentProbeComponent>()->size( bounds.getExtent() + float3( 2.f * MARGIN ) );
        }
        else
        {
            const CameraSnapshot& camera = Attorney::EditorMenuBar::editorCamera( _context.editor() ).snapshot();
            node->get<TransformComponent>()->setPosition( camera._eye + camera._orientation * WORLD_Z_NEG_AXIS * SPAWN_DISTANCE );
        }

        if ( projectManager.resetSelection( 0u, false ) )
        {
            projectManager.setSelected( 0u, { node }, false );
        }
        Attorney::EditorGeneralWidget::registerUnsavedSceneChanges( _context.editor() );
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
                Attorney::EditorGeneralWidget::showStatusMessage( _context.editor(), "ERROR: Couldn't load Sponza model!", Time::SecondsToMilliseconds<F32>( 3 ), true );
            }

            if ( Attorney::EditorGeneralWidget::modalModelSpawn( _context.editor(), spawnMesh, !modifierPressed, float3{0.1f}, VECTOR3_ZERO ) )
            {
            }
        }
        else
        {
            Attorney::EditorGeneralWidget::showStatusMessage( _context.editor(), "ERROR: Only Sponza model supported for nowl!", Time::SecondsToMilliseconds<F32>( 3 ), true );
        }
    }
} //namespace Divide
