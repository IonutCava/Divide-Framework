// Copyright (c) 2026 DIVIDE-Studio

#include "Core/Headers/RenderResolution.h"
#include "Headers/Editor.h"

#include "Headers/Utils.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/Application.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Headers/RenderSmokeTest.h"
#include "Core/Resources/Headers/ResourceCache.h"

#include "ECS/Components/Headers/BoundsComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"
#include "ECS/Systems/Headers/ECSManager.h"
#include "Editor/Widgets/DockedWindows/Headers/ContentExplorerWindow.h"
#include "Editor/Widgets/DockedWindows/Headers/NodePreviewWindow.h"
#include "Editor/Widgets/DockedWindows/Headers/OutputWindow.h"
#include "Editor/Widgets/DockedWindows/Headers/PostFXWindow.h"
#include "Editor/Widgets/DockedWindows/Headers/MaterialWindow.h"
#include "Editor/Widgets/DockedWindows/Headers/PropertyWindow.h"
#include "Editor/Widgets/DockedWindows/Headers/SceneViewWindow.h"
#include "Editor/Widgets/DockedWindows/Headers/SolutionExplorerWindow.h"
#include "Editor/Widgets/Headers/EditorOptionsWindow.h"
#include "Editor/Widgets/Headers/ImGuiExtensions.h"
#include "Editor/Widgets/Headers/MenuBar.h"
#include "Editor/Widgets/Headers/StatusBar.h"
#include "GUI/Headers/GUI.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "Rendering/Camera/Headers/CameraAnimator.h"
#include "Platform/Audio/Headers/SFXDevice.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Video/Headers/CommandBufferPool.h"
#include "Platform/Video/Headers/IMPrimitive.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/GFXRTPool.h"
#include "Platform/Video/Textures/Headers/Texture.h"
#include "Scenes/Headers/SceneInput.h"

#include "Utility/Headers/XMLParser.h"

#include <IconsForkAwesome.h>
#include <imgui_memory_editor/imgui_memory_editor.h>
#include <imgui_internal.h>
#include "Utility/Headers/Localization.h"

namespace Divide
{
    namespace
    {
        const string g_editorFontFile{ EditorFonts::REGULAR };
        const string g_editorFontFileBold{ EditorFonts::BOLD };
        const string g_editorLogFontFile{ "Cousine-Regular.ttf" };
        const string g_editorIconFile{ FONT_ICON_FILE_NAME_FK };
        const string g_editorSaveFile{ EditorTheme::SETTINGS_FILE_NAME };

        WindowManager* g_windowManager = nullptr;

        [[nodiscard]] bool HasArea( const Rect<I32>& rect ) noexcept
        {
            return rect.z > 0 && rect.w > 0;
        }

        struct ImGuiViewportData
        {
            DisplayWindow* _window = nullptr;
            bool _windowOwned = false;
        };

        IMGUICallbackData g_modalTextureData;

        /// True while recording ImGui draw lists that go straight to a screen that doesn't perform sRGB encoding on write.
        /// In that case, ImGui's sRGB authored colours must be written out as-is instead of being linearised.
        bool g_imguiTargetIsLinearScreen = false;

        /// Last push constants sent to the IMGUI shader. Lets us update the per-texture linearisation flag without overriding callback provided state.
        PushConstantsStruct g_lastImguiPushConstants{};

        /// Textures that are sampled as linear values (render targets, sRGB formats with hardware decode, float and depth formats) must not be linearised again.
        /// Only plain UNORM images (e.g. icons, fonts, non-sRGB assets) hold sRGB authored data that needs to be converted in the shader.
        [[nodiscard]] bool ImguiTextureNeedsLinearisation( const Handle<Texture> texture )
        {
            const Texture* tex = texture != INVALID_HANDLE<Texture> ? Get( texture ) : nullptr;
            if ( tex == nullptr )
            {
                return true;
            }

            const TextureDescriptor& descriptor = tex->descriptor();
            return descriptor._packing == GFXImagePacking::NORMALIZED && !IsRenderTargetAttachment( descriptor );
        }

        [[nodiscard]] bool IsLayeredTexture( const TextureType type ) noexcept
        {
            return type == TextureType::TEXTURE_2D_ARRAY || IsCubeTexture( type );
        }

        [[nodiscard]] bool HasPreview( const TextureType type ) noexcept
        {
            return type == TextureType::TEXTURE_2D || IsLayeredTexture( type );
        }

        /// The flat sampler of the UI shader. An array shows its first layer there
        void SetImGuiTexture( DescriptorSetBindingData& data, const Handle<Texture> texture, const SamplerDescriptor& sampler )
        {
            const Texture* tex = texture != INVALID_HANDLE<Texture> ? Get( texture ) : nullptr;
            const TextureType type = tex != nullptr ? tex->descriptor()._texType : TextureType::COUNT;
            if ( type == TextureType::TEXTURE_2D_ARRAY )
            {
                Set( data, tex->getView( TextureType::TEXTURE_2D, { 0u, tex->mipCount() }, { 0u, 1u } ), sampler );
            }
            else
            {
                Set( data, type == TextureType::TEXTURE_2D ? texture : Texture::DefaultTexture2D(), sampler );
            }
        }

        [[nodiscard]] F32 SRGBToLinear( const F32 value ) noexcept
        {
            return value <= 0.04045f ? value / 12.92f : std::pow( (value + 0.055f) / 1.055f, 2.4f );
        }

        inline void Reset( Editor::FocusedWindowState& state ) noexcept
        {
            state = {};
        }

        [[nodiscard]] inline bool SetFocus( Editor::FocusedWindowState& state ) noexcept
        {
            if ( state._hoveredScenePreview != state._focusedScenePreview )
            {
                state._focusedScenePreview = state._hoveredScenePreview;
                return true;
            }

            return false;
        }

        [[nodiscard]] inline bool Focused( const Editor::FocusedWindowState& state ) noexcept
        {
            return state._focusedScenePreview;
        }

        /// Select, move, rotate and scale, in the order of the toolbar
        constexpr std::array TOOL_KEYS{ Input::KeyCode::KC_Q, Input::KeyCode::KC_W, Input::KeyCode::KC_E, Input::KeyCode::KC_R };

        constexpr U16 CTRL_MODIFIERS    = to_base( Input::KeyModifier::LCTRL )  | to_base( Input::KeyModifier::RCTRL );
        constexpr U16 SHIFT_MODIFIERS   = to_base( Input::KeyModifier::LSHIFT ) | to_base( Input::KeyModifier::RSHIFT );
        constexpr U16 COMMAND_MODIFIERS = CTRL_MODIFIERS |
                                          to_base( Input::KeyModifier::LALT )  | to_base( Input::KeyModifier::RALT )  |
                                          to_base( Input::KeyModifier::LGUI )  | to_base( Input::KeyModifier::RGUI );

        [[nodiscard]] MenuBar::Command MenuCommandForKey( const Input::KeyEvent& key ) noexcept
        {
            const U16 modifiers = key._modMask & COMMAND_MODIFIERS;
            if ( modifiers == 0u || ( modifiers & ~CTRL_MODIFIERS ) != 0u )
            {
                return MenuBar::Command::NONE;
            }
            const bool shift = ( key._modMask & SHIFT_MODIFIERS ) != 0u;
            switch ( key._key )
            {
                case Input::KeyCode::KC_S: return shift ? MenuBar::Command::SAVE_SCENE_AS : MenuBar::Command::SAVE_SCENE;
                case Input::KeyCode::KC_N: return shift ? MenuBar::Command::NONE : MenuBar::Command::NEW_SCENE;
                default:                   return MenuBar::Command::NONE;
            }
        }

        [[nodiscard]] EditorCameraControl::Drag CameraDragForButton( const Input::MouseButton button, const bool altHeld ) noexcept
        {
            switch ( button )
            {
                case Input::MouseButton::MB_Right:  return EditorCameraControl::Drag::LOOK;
                case Input::MouseButton::MB_Middle: return EditorCameraControl::Drag::PAN;
                case Input::MouseButton::MB_Left:   return altHeld ? EditorCameraControl::Drag::ORBIT : EditorCameraControl::Drag::NONE;
                default:                            return EditorCameraControl::Drag::NONE;
            }
        }

        /// The sky and infinite planes surround the camera, so they have no part in it
        [[nodiscard]] BoundingSphere SceneBounds( const SceneGraph& graph )
        {
            vector<SceneGraphNode*> nodes;
            graph.getNodesByType( { SceneNodeType::TYPE_SPHERE_3D, SceneNodeType::TYPE_BOX_3D, SceneNodeType::TYPE_QUAD_3D, SceneNodeType::TYPE_SUBMESH, SceneNodeType::TYPE_TERRAIN, SceneNodeType::TYPE_WATER }, nodes );

            vector<BoundingBox> objects;
            objects.reserve( nodes.size() );
            for ( const SceneGraphNode* node : nodes )
            {
                if ( const BoundsComponent* bounds = node->get<BoundsComponent>() )
                {
                    objects.push_back( bounds->getBoundingBox() );
                }
            }
            return OverviewBounds( objects );
        }
    } // namespace

    namespace ImGuiCustom
    {
        struct ImGuiAllocatorUserData
        {
            PlatformContext* _context = nullptr;
        };
#if defined(ENABLE_MIMALLOC)
        FORCE_INLINE void* MallocWrapper( const size_t size, [[maybe_unused]] void* user_data ) noexcept
        {
            return mi_new( size );
        }

        FORCE_INLINE void FreeWrapper( void* ptr, [[maybe_unused]] void* user_data ) noexcept
        {
            mi_free( ptr );
        }

        static ImGuiMemAllocFunc g_ImAllocatorAllocFunc = MallocWrapper;
        static ImGuiMemFreeFunc g_ImAllocatorFreeFunc = FreeWrapper;
#endif //ENABLE_MIMALLOC

        static ImGuiAllocatorUserData g_ImAllocatorUserData{};
    }; // namespace ImGuiCustom

    ImGui::ImTextureID to_TexID( Handle<Texture> handle )
    {
        return ImGui::ImTextureID(intptr_t(to_U32(handle)));
    }

    Handle<Texture> from_TexID( ImTextureID texID )
    {
        const intptr_t texData = intptr_t(texID);
        return from_U32<Texture>(to_U32(texData));
    }

    namespace
    {
        constexpr std::array<Input::MouseButton, ImGuiMouseButton_COUNT> EDITOR_BUTTONS =
        {
            Input::MouseButton::MB_Left,
            Input::MouseButton::MB_Right,
            Input::MouseButton::MB_Middle,
            Input::MouseButton::MB_Button3,
            Input::MouseButton::MB_Button4,
        };

        [[nodiscard]] ImVec2 MouseEventPosition( const Input::MouseEvent& event )
        {
            if ( event._sourceWindow != nullptr )
            {
                const int2 origin = event._sourceWindow->getPosition();
                return { to_F32( origin.x ) + event.state().X.abs, to_F32( origin.y ) + event.state().Y.abs };
            }
            float2 position{};
            WindowManager::GetMouseState( position, true );
            return { position.x, position.y };
        }

        void SendMouseButton( ImGuiContext& context, const Input::MouseButton button, const bool pressed )
        {
            for ( size_t i = 0; i < EDITOR_BUTTONS.size(); ++i )
            {
                if ( button == EDITOR_BUTTONS[i] )
                {
                    context.IO.AddMouseButtonEvent( to_I32( i ), pressed );
                    break;
                }
            }
        }
    }

    std::array<const char*, 3> Editor::g_supportedExportPlatforms = { "Windows",
                                                                        "Linux",
                                                                        "macOS" };

    PushConstantsStruct IMGUICallbackToPushConstants( const IMGUICallbackData& data, const bool isArrayTexture )
    {
        PushConstantsStruct pushConstants{};
        pushConstants.data[0]._vec[0]    = data._colourData;
        pushConstants.data[0]._vec[1].xy = data._depthRange;
        pushConstants.data[0]._vec[1].z  = to_F32( data._arrayLayer );
        pushConstants.data[0]._vec[1].w  = to_F32( data._mip );
        pushConstants.data[0]._vec[2].x  = isArrayTexture ? 1.f : 0.f;
        pushConstants.data[0]._vec[2].y  = data._isDepthTexture ? 1.f : 0.f;
        pushConstants.data[0]._vec[2].z  = data._flip ? 1.f : 0.f;
        pushConstants.data[0]._vec[2].w  = g_imguiTargetIsLinearScreen ? 1.f : 0.f;
        // If the callback doesn't specify a texture, keep the flag of the currently bound one. The draw loop updates it on texture changes.
        pushConstants.data[0]._vec[3].x  = data._texture != INVALID_HANDLE<Texture>
                                                          ? (ImguiTextureNeedsLinearisation( data._texture ) ? 1.f : 0.f)
                                                          : g_lastImguiPushConstants.data[0]._vec[3].x;
        g_lastImguiPushConstants = pushConstants;
        return pushConstants;
    }

    Editor::Editor( PlatformContext& context, const I32 theme )
        : PlatformContextComponent( context )
        , FrameListener( "Editor", context.kernel().frameListenerMgr(), 9999 )
        , _editorUpdateTimer( Time::ADD_TIMER( "Editor Update Timer" ) )
        , _editorRenderTimer( Time::ADD_TIMER( "Editor Render Timer" ) )
        , _currentTheme( theme >= 0 && theme < EditorTheme::COUNT ? theme : EditorTheme::SYSTEM )
    {
#if defined(ENABLE_MIMALLOC)
        ImGui::SetAllocatorFunctions( ImGuiCustom::g_ImAllocatorAllocFunc,
                                      ImGuiCustom::g_ImAllocatorFreeFunc,
                                      &ImGuiCustom::g_ImAllocatorUserData );
#endif //ENABLE_MIMALLOC

        _menuBar = std::make_unique<MenuBar>( context, true );
        _statusBar = std::make_unique<StatusBar>( context );
        _optionsWindow = std::make_unique<EditorOptionsWindow>( context );

        _undoManager         = std::make_unique<UndoManager>( 25 );
        g_windowManager      = &context.app().windowManager();
        _memoryEditorData    = std::make_pair( nullptr, 0 );
        _nodePreviewBGColour = { 0.22f, 0.23f, 0.25f };

        processInput(false);
    }

    Editor::~Editor()
    {
        close();
        g_windowManager = nullptr;
        Time::ProfileTimer::removeTimer( _editorUpdateTimer );
        Time::ProfileTimer::removeTimer( _editorRenderTimer );
    }

    void Editor::idle() noexcept
    {
        if (_queueToggle.has_value())
        {
            toggleInternal(_queueToggle.value());
            _queueToggle = {};
        }
    }

    void Editor::createFontTexture(ImGuiIO& io)
    {
        constexpr F32 LOG_FONT_SIZE = 12.f;
        const string textFontPath     = ( Paths::g_fontsPath / g_editorFontFile ).string();
        const string textFontBoldPath = ( Paths::g_fontsPath / g_editorFontFileBold ).string();
        const string logFontPath      = ( Paths::g_fontsPath / g_editorLogFontFile ).string();
        const string iconFontPath     = ( Paths::g_fontsPath / g_editorIconFile ).string();

        ImFontConfig fontConfig;
        fontConfig.OversampleH   = fontConfig.OversampleV = 1;
        fontConfig.PixelSnapH    = true;
        fontConfig.SizePixels    = EditorFonts::TEXT_SIZE;
        fontConfig.EllipsisChar  = static_cast<ImWchar>( 0x0085 );
        fontConfig.GlyphOffset.y = 1.f;
        ImFormatString( fontConfig.Name,
                        IM_ARRAYSIZE( fontConfig.Name ),
                        "%s, %dpx",
                        g_editorFontFile.c_str(),
                        to_I32( fontConfig.SizePixels ) );

        io.Fonts->Clear();
        io.Fonts->AddFontFromFileTTF( textFontPath.c_str(), EditorFonts::TEXT_SIZE, &fontConfig );

        fontConfig.MergeMode     = true;
        fontConfig.SizePixels    = EditorFonts::ICON_SIZE;
        fontConfig.GlyphOffset.y = 1.f;

        static constexpr ImWchar ICON_RANGES[] = { ICON_MIN_FK, ICON_MAX_FK, 0 };
        io.Fonts->AddFontFromFileTTF( iconFontPath.c_str(), EditorFonts::ICON_SIZE, &fontConfig, ICON_RANGES );

        fontConfig.MergeMode     = false;
        fontConfig.SizePixels    = EditorFonts::HEADING_SIZE;
        fontConfig.GlyphOffset.y = 0.f;
        io.Fonts->AddFontFromFileTTF( textFontBoldPath.c_str(), EditorFonts::HEADING_SIZE, &fontConfig );

        // Append the log font without changing the regular or bold font slots.
        DIVIDE_ASSERT( io.Fonts->Fonts.Size == OutputWindow::LOG_FONT_INDEX );
        ImFontConfig logFontConfig;
        logFontConfig.OversampleH = logFontConfig.OversampleV = 1;
        logFontConfig.PixelSnapH = true;
        ImFormatString( logFontConfig.Name, IM_ARRAYSIZE( logFontConfig.Name ), "%s, %dpx",
                        g_editorLogFontFile.c_str(), to_I32( LOG_FONT_SIZE ) );
        io.Fonts->AddFontFromFileTTF( logFontPath.c_str(), LOG_FONT_SIZE, &logFontConfig );

        io.Fonts->TexDesiredFormat = ImTextureFormat_RGBA32;
    }

    void Editor::updateFontTextures( ImDrawData* drawData )
    {
        if ( drawData == nullptr || drawData->Textures == nullptr )
        {
            return;
        }

        for ( ImTextureData* textureData : *drawData->Textures )
        {
            auto it = std::find_if( _fontTextures.begin(), _fontTextures.end(),
                                    [textureData]( const auto& entry ) { return entry.first == textureData; } );

            if ( textureData->Status == ImTextureStatus_WantDestroy && textureData->UnusedFrames > 0 )
            {
                if ( it != _fontTextures.end() )
                {
                    DestroyResource( it->second );
                    _fontTextures.erase( it );
                }
                textureData->SetTexID( ImTextureID_Invalid );
                textureData->SetStatus( ImTextureStatus_Destroyed );
            }
            else if ( textureData->Status == ImTextureStatus_WantCreate )
            {
                ResourceDescriptor<Texture> resDescriptor( Util::StringFormat( "IMGUI_font_texture_{}", textureData->UniqueID ).c_str() );
                resDescriptor._propertyDescriptor._mipMappingState = MipMappingState::OFF;
                resDescriptor._propertyDescriptor._allowRegionUpdates = true;

                const Handle<Texture> texture = CreateResource( resDescriptor );
                DIVIDE_ASSERT( texture != INVALID_HANDLE<Texture> && textureData->Format == ImTextureFormat_RGBA32 );
                Get( texture )->createWithData( { reinterpret_cast<const Byte*>( textureData->GetPixels() ), to_size( textureData->GetSizeInBytes() ) },
                                               vec3<U16>( to_U16( textureData->Width ), to_U16( textureData->Height ), 1u ), {} );
                _fontTextures.emplace_back( textureData, texture );
                textureData->SetTexID( to_TexID( texture ) );
                textureData->SetStatus( ImTextureStatus_OK );
            }
            else if ( textureData->Status == ImTextureStatus_WantUpdates )
            {
                DIVIDE_ASSERT( it != _fontTextures.end() && textureData->Format == ImTextureFormat_RGBA32 );
                Texture* texture = Get( it->second );
                for ( const ImTextureRect& rect : textureData->Updates )
                {
                    const size_t rowBytes = size_t( rect.w ) * 4u;
                    vector<Byte> pixels( rowBytes * rect.h );
                    for ( U16 y = 0u; y < rect.h; ++y )
                    {
                        memcpy( pixels.data() + y * rowBytes, textureData->GetPixelsAt( rect.x, rect.y + y ), rowBytes );
                    }
                    texture->replaceData( pixels, vec3<U16>( rect.x, rect.y, 0u ), vec3<U16>( rect.w, rect.h, 1u ), 0u, { ._alignment = 1u } );
                }
                textureData->SetStatus( ImTextureStatus_OK );
            }
        }
    }

    void Editor::prepareSimulation( const bool openEditor )
    {
        const bool paused = RenderSmokeTest::InitialSimulationPaused( RenderSmokeTest::Enabled(),
                                                                      simulationPaused(),
                                                                      RenderSmokeTest::PausedEditorRequested() );
        // Paused, not Stopped, so a closed editor still captures the scene's defaults
        _simulationState =
            !paused ? SimulationState::PLAYING : ( openEditor ? SimulationState::STOPPED : SimulationState::PAUSED );
        _context.sfx().setSimulationPaused( openEditor && paused );
    }

    bool Editor::init( const vec2<U16> renderResolution )
    {
        if ( isInit() )
        {
            return false;
        }


        _mainWindow = &_context.app().windowManager().getWindow( 0u );
        _render2DSnapshot = Camera::GetUtilityCamera( Camera::UtilityCamera::_2D_FLIP_Y )->snapshot();
        _editorCamera = Camera::CreateCamera( "Editor Camera", Camera::Mode::FREE_FLY );
        _editorCamera->fromCamera( *Camera::GetUtilityCamera( Camera::UtilityCamera::DEFAULT ) );
        _editorCamera->setGlobalAxis( true, false, false );
        _editorCamera->speedFactor().move = Config::EditorCamera::DEFAULT_SPEED;
        _editorCamera->speedFactor().turn = Config::EditorCamera::KEY_TURN_SPEED;
        _editorCamera->followsSimulationPause( false );

        _nodePreviewCamera = Camera::CreateCamera( "Node Preview Camera", Camera::Mode::ORBIT );
        _nodePreviewCamera->fromCamera( *Camera::GetUtilityCamera( Camera::UtilityCamera::DEFAULT ) );
        _nodePreviewCamera->followsSimulationPause( false );
        _nodePreviewCamera->setGlobalAxis(true, false, false);
        _nodePreviewCamera->setRotation( 0.f, 15.f, 0.f );
        _nodePreviewCamera->speedFactor().turn = 125.f;
        _nodePreviewCamera->speedFactor().zoom = 175.f;

        IMGUI_CHECKVERSION();
        DIVIDE_ASSERT( _imguiContexts[to_base( ImGuiContextType::Editor )] == nullptr );

        ImGuiCustom::g_ImAllocatorUserData._context = &context();

        {
            ShaderModuleDescriptor vertModule = {};
            vertModule._moduleType = ShaderType::VERTEX;
            vertModule._sourceFile = "IMGUI.glsl";

            ShaderModuleDescriptor fragModule = {};
            fragModule._moduleType = ShaderType::FRAGMENT;
            fragModule._sourceFile = "IMGUI.glsl";

            ResourceDescriptor<ShaderProgram> shaderResDescriptor( "IMGUI" );
            ShaderProgramDescriptor& shaderDescriptor = shaderResDescriptor._propertyDescriptor;
            shaderDescriptor._modules.push_back( vertModule );
            shaderDescriptor._modules.push_back( fragModule );
            shaderDescriptor._globalDefines.emplace_back("toggleChannel ivec4(PushData0[0])");
            shaderDescriptor._globalDefines.emplace_back("depthRange PushData0[1].xy");
            shaderDescriptor._globalDefines.emplace_back("layer uint(PushData0[1].z)");
            shaderDescriptor._globalDefines.emplace_back("mip uint(PushData0[1].w)");
            shaderDescriptor._globalDefines.emplace_back("textureType uint(PushData0[2].x)");
            shaderDescriptor._globalDefines.emplace_back("depthTexture uint(PushData0[2].y)");
            shaderDescriptor._globalDefines.emplace_back("flip uint(PushData0[2].z)");
            shaderDescriptor._globalDefines.emplace_back("convertToSRGB (uint(PushData0[2].w) == 1)");
            shaderDescriptor._globalDefines.emplace_back("lineariseTexture (uint(PushData0[3].x) == 1)");

            _imguiProgram = CreateResource( shaderResDescriptor );

            ResourceDescriptor<ShaderProgram> previewDescriptor( "IMGUI_Preview" );
            previewDescriptor._propertyDescriptor = shaderDescriptor;
            previewDescriptor._propertyDescriptor._globalDefines.emplace_back( "IMGUI_OPAQUE_PREVIEW" );
            _imguiPreviewProgram = CreateResource( previewDescriptor );
        }
        {
            _infiniteGridPipelineDesc._primitiveTopology = PrimitiveTopology::TRIANGLES;
            _infiniteGridPipelineDesc._stateBlock._cullMode = CullMode::NONE;
            _infiniteGridPipelineDesc._stateBlock._depthWriteEnabled = false;

            ShaderModuleDescriptor vertModule = {};
            vertModule._moduleType = ShaderType::VERTEX;
            vertModule._sourceFile = "InfiniteGrid.glsl";

            ShaderModuleDescriptor fragModule = {};
            fragModule._moduleType = ShaderType::FRAGMENT;
            fragModule._sourceFile = "InfiniteGrid.glsl";
            fragModule._defines.emplace_back( "axisWidth PushData0[0].x" );
            fragModule._defines.emplace_back( "gridScale PushData0[0].y" );


            ResourceDescriptor<ShaderProgram> shaderResDescriptor( "InfiniteGrid.Colour" );
            ShaderProgramDescriptor& shaderDescriptor = shaderResDescriptor._propertyDescriptor;
            shaderDescriptor._modules.push_back( vertModule );
            shaderDescriptor._modules.push_back( fragModule );

            _infiniteGridProgram = CreateResource( shaderResDescriptor );
            _infiniteGridPipelineDesc._shaderProgramHandle = _infiniteGridProgram;
            BlendingSettings& blend = _infiniteGridPipelineDesc._blendStates._settings[to_U8( GFXDevice::ScreenTargets::ALBEDO )];
            blend.enabled( true );
            blend.blendSrc( BlendProperty::SRC_ALPHA );
            blend.blendDest( BlendProperty::INV_SRC_ALPHA );
            blend.blendOp( BlendOperation::ADD );
            // Adds to the alpha: see overlayAlpha.cmn
            blend.blendSrcAlpha( BlendProperty::ONE );
            blend.blendDestAlpha( BlendProperty::ONE );
            blend.blendOpAlpha( BlendOperation::ADD );

            _axisGizmoPipelineDesc._stateBlock = _context.gfx().getNoDepthTestBlock();
            _axisGizmoPipelineDesc._shaderProgramHandle = _context.gfx().imShaders()->imOverlayShaderNoTexture();
        }

        _infiniteGridPrimitive = _context.gfx().newIMP( "Editor Infinite Grid" );
        _infiniteGridPrimitive->setPipelineDescriptor( _infiniteGridPipelineDesc );

        _infiniteGridPrimitive->beginBatch( true, 6, 0 );
        _infiniteGridPrimitive->begin( PrimitiveTopology::TRIANGLES );
        _infiniteGridPrimitive->vertex( 1.f, 1.f, 0.f );
        _infiniteGridPrimitive->vertex( -1.f, -1.f, 0.f );
        _infiniteGridPrimitive->vertex( -1.f, 1.f, 0.f );
        _infiniteGridPrimitive->vertex( -1.f, -1.f, 0.f );
        _infiniteGridPrimitive->vertex( 1.f, 1.f, 0.f );
        _infiniteGridPrimitive->vertex( 1.f, -1.f, 0.f );
        _infiniteGridPrimitive->end();
        _infiniteGridPrimitive->endBatch();

        PipelineDescriptor pipelineDesc = {};
        pipelineDesc._stateBlock._cullMode = CullMode::NONE;
        pipelineDesc._stateBlock._depthTestEnabled = false;
        pipelineDesc._stateBlock._depthWriteEnabled = false;
        pipelineDesc._stateBlock._scissorTestEnabled = true;
        pipelineDesc._primitiveTopology = PrimitiveTopology::TRIANGLES;
        pipelineDesc._vertexFormat._vertexBindings.emplace_back()._strideInBytes = sizeof( ImDrawVert );
        AttributeDescriptor& descPos = pipelineDesc._vertexFormat._attributes[to_base( AttribLocation::GENERIC )];
        AttributeDescriptor& descUV = pipelineDesc._vertexFormat._attributes[to_base( AttribLocation::TEXCOORD )];
        AttributeDescriptor& descColour = pipelineDesc._vertexFormat._attributes[to_base( AttribLocation::COLOR )];

        descPos._vertexBindingIndex = descUV._vertexBindingIndex = descColour._vertexBindingIndex = 0u;
        descPos._componentsPerElement = descUV._componentsPerElement = 2u;
        descPos._dataType = descUV._dataType = GFXDataFormat::FLOAT_32;

        descColour._componentsPerElement = 4u;
        descColour._dataType = GFXDataFormat::UNSIGNED_BYTE;
        descColour._normalized = true;

        descPos._strideInBytes = to_U32( offsetof( ImDrawVert, pos ) );
        descUV._strideInBytes = to_U32( offsetof( ImDrawVert, uv ) );
        descColour._strideInBytes = to_U32( offsetof( ImDrawVert, col ) );

        pipelineDesc._shaderProgramHandle = _imguiProgram;

        BlendingSettings& blend = pipelineDesc._blendStates._settings[to_U8( GFXDevice::ScreenTargets::ALBEDO )];
        blend.enabled( true );
        blend.blendSrc( BlendProperty::SRC_ALPHA );
        blend.blendDest( BlendProperty::INV_SRC_ALPHA );
        blend.blendOp( BlendOperation::ADD );
        _editorPipeline = _context.gfx().newPipeline( pipelineDesc );

        descColour = {};
        pipelineDesc._shaderProgramHandle = _imguiPreviewProgram;
        _previewPipeline = _context.gfx().newPipeline( pipelineDesc );

        const vector<WindowManager::MonitorData>& monitors = g_windowManager->monitorData();
        const WindowManager::MonitorData& mainMonitor = monitors[_mainWindow->initialDisplay()];

        ImGuiContext*& editorContext = _imguiContexts[to_base(ImGuiContextType::Editor)];
        editorContext = ImGui::CreateContext();
        _monitorDPIScale = mainMonitor.dpi / PlatformDefaultDPI();
        editorContext->Style.FontScaleDpi = _monitorDPIScale;

        ImGuiPlatformIO& platform_io = editorContext->PlatformIO;
        ImGuiIO& io = _imguiContexts[to_base(ImGuiContextType::Editor)]->IO;
        io.IniFilename = nullptr;
        if ( _context.kernel().userDataEnabled() )
        {
            const ResourcePath editorPath = Paths::g_userDataLocation / Paths::Editor::g_saveLocation;
            if ( createDirectory( editorPath ) == FileError::NONE )
            {
                _layoutFile = (editorPath / "ImGui.ini").string();
                io.IniFilename = _layoutFile.c_str();
            }
        }
        createFontTexture(io);
        initBasicImGUIState( io, platform_io, true, _imguiStringBuffers[to_base(ImGuiContextType::Editor)] );
        editorContext->Viewports[0]->PlatformHandle = _mainWindow;

        platform_io.Platform_CreateWindow = []( ImGuiViewport* viewport )
        {
            if ( g_windowManager != nullptr )
            {
                const DisplayWindow& window = g_windowManager->getWindow( 0u );
                WindowDescriptor winDescriptor = {};
                winDescriptor.title = "No Title Yet";
                winDescriptor.parentWindow = g_windowManager->mainWindow();
                winDescriptor.targetDisplay = to_U16( window.currentDisplayIndex() );
                winDescriptor.flags = to_U16( WindowDescriptor::Flags::HIDDEN );

                winDescriptor.flags |= viewport->Flags & ImGuiViewportFlags_NoDecoration
                                                       ? 0
                                                       : to_U16( WindowDescriptor::Flags::DECORATED );
                winDescriptor.flags |= viewport->Flags & ImGuiViewportFlags_NoDecoration
                                                       ? 0
                                                       : to_U16( WindowDescriptor::Flags::RESIZABLE );
                winDescriptor.flags |= viewport->Flags & ImGuiViewportFlags_TopMost
                                                       ? to_U16( WindowDescriptor::Flags::ALWAYS_ON_TOP )
                                                       : 0;
                winDescriptor.flags |= viewport->Flags & ImGuiViewportFlags_NoTaskBarIcon
                                                       ? to_U16( WindowDescriptor::Flags::NO_TASKBAR_ICON)
                                                       : 0;

                winDescriptor.dimensions.set( viewport->Size.x, viewport->Size.y );
                winDescriptor.position.set( viewport->Pos.x, viewport->Pos.y );
                winDescriptor.externalClose = true;
                winDescriptor.targetAPI = window.context().gfx().renderAPI();

                ErrorCode err = ErrorCode::NO_ERR;
                DisplayWindow* newWindow = g_windowManager->createWindow( winDescriptor, err );
                if ( err == ErrorCode::NO_ERR )
                {
                    DIVIDE_ASSERT( newWindow != nullptr );

                    newWindow->hidden( false );
                    newWindow->bringToFront();

                    newWindow->addEventListener(WindowEvent::CLOSE_REQUESTED,
                    {
                        ._cbk = [viewport]( [[maybe_unused]] const DisplayWindow::WindowEventArgs& args ) noexcept
                        {
                            viewport->PlatformRequestClose = true;
                            return true;
                        },
                        ._name = "Editor::CLOSE_REQUESTED"
                    });

                    newWindow->addEventListener(WindowEvent::MOVED,
                    {
                        ._cbk = [viewport]( [[maybe_unused]] const DisplayWindow::WindowEventArgs& args ) noexcept
                        {
                            viewport->PlatformRequestMove = true;
                            return true;
                        },
                        ._name = "Editor::MOVED"
                    });

                    newWindow->addEventListener(WindowEvent::SIZE_CHANGED,
                    {
                        ._cbk = [viewport]( [[maybe_unused]] const DisplayWindow::WindowEventArgs& args ) noexcept
                        {
                            viewport->PlatformRequestResize = true;
                            return true;
                        },
                        ._name = "Editor::SIZE_CHANGED"
                    });

                    newWindow->addEventListener(WindowEvent::LOST_FOCUS,
                    {
                        ._cbk = [editor = &g_windowManager->mainWindow()->context().editor()]( [[maybe_unused]] const DisplayWindow::WindowEventArgs& args )
                        {
                            editor->onWindowFocusLost();
                            return true;
                        },
                        ._name = "Editor::LOST_FOCUS"
                    });

                    viewport->PlatformHandle = (void*)newWindow;
                    viewport->PlatformUserData = IM_NEW( ImGuiViewportData )
                    {
                        newWindow, true
                    };
                }
                else
                {
                    DIVIDE_ASSERT( false, "Editor::Platform_CreateWindow failed!" );
                    g_windowManager->destroyWindow( newWindow );
                }
            }
        };

        platform_io.Platform_DestroyWindow = []( ImGuiViewport* viewport )
        {
            if ( g_windowManager != nullptr )
            {
                if ( ImGuiViewportData* data = (ImGuiViewportData*)viewport->PlatformUserData )
                {
                    if ( data->_window && data->_windowOwned )
                    {
                        g_windowManager->destroyWindow( data->_window );
                    }
                    data->_window = nullptr;
                    IM_DELETE( data );
                }
                viewport->PlatformUserData = viewport->PlatformHandle = nullptr;
            }
        };

        platform_io.Platform_ShowWindow = []( ImGuiViewport* viewport )
        {
            if ( ImGuiViewportData* data = (ImGuiViewportData*)viewport->PlatformUserData )
            {
                data->_window->hidden( false );
            }
        };

        platform_io.Platform_SetWindowPos = []( ImGuiViewport* viewport,
                                                const ImVec2 pos )
        {
            if ( ImGuiViewportData* data = (ImGuiViewportData*)viewport->PlatformUserData )
            {
                data->_window->setPosition( (I32)pos.x, (I32)pos.y );
            }
        };

        platform_io.Platform_GetWindowPos = []( ImGuiViewport* viewport ) -> ImVec2
        {
            if ( const ImGuiViewportData* data = (ImGuiViewportData*)viewport->PlatformUserData )
            {
                const int2 pos = data->_window->getPosition();
                return ImVec2( (F32)pos.x, (F32)pos.y );
            }
            DIVIDE_ASSERT( false, "Editor::Platform_GetWindowPos failed!" );
            return {};
        };

        platform_io.Platform_GetWindowSize = []( ImGuiViewport* viewport ) -> ImVec2
        {
            if ( const ImGuiViewportData* data = (ImGuiViewportData*)viewport->PlatformUserData )
            {
                const vec2<U16> dim = data->_window->getDimensions();
                return ImVec2( (F32)dim.width, (F32)dim.height );
            }
            DIVIDE_ASSERT( false, "Editor::Platform_GetWindowSize failed!" );
            return {};
        };

        platform_io.Platform_GetWindowFocus = []( ImGuiViewport* viewport ) -> bool
        {
            if ( const ImGuiViewportData* data = (ImGuiViewportData*)viewport->PlatformUserData )
            {
                return data->_window->hasFocus();
            }
            DIVIDE_ASSERT( false, "Editor::Platform_GetWindowFocus failed!" );
            return false;
        };

        platform_io.Platform_SetWindowAlpha = []( ImGuiViewport* viewport,
                                                  const float alpha )
        {
            if ( ImGuiViewportData* data = (ImGuiViewportData*)viewport->PlatformUserData )
            {
                data->_window->opacity( to_U8( alpha * 255 ) );
            }
        };

        platform_io.Platform_SetWindowSize = []( ImGuiViewport* viewport,
                                                 ImVec2 size )
        {
            if ( ImGuiViewportData* data = (ImGuiViewportData*)viewport->PlatformUserData )
            {
                WAIT_FOR_CONDITION( data->_window->setDimensions( to_U16( size.x ), to_U16( size.y ) ) );
            }
        };

        platform_io.Platform_SetWindowFocus = []( ImGuiViewport* viewport )
        {
            if ( const ImGuiViewportData* data = (ImGuiViewportData*)viewport->PlatformUserData )
            {
                data->_window->bringToFront();
            }
        };

        platform_io.Platform_SetWindowTitle = []( ImGuiViewport* viewport,
                                                  const char* title )
        {
            if ( const ImGuiViewportData* data = (ImGuiViewportData*)viewport->PlatformUserData )
            {
                data->_window->title( title );
            }
        };

        platform_io.Platform_RenderWindow = []( ImGuiViewport* viewport,
                                                void* platformContext )
        {
            if ( PlatformContext* context = (PlatformContext*)platformContext )
            {
                DisplayWindow* targetWindow = (DisplayWindow*)viewport->PlatformHandle;

                DIVIDE_ASSERT(targetWindow != nullptr);

                context->app().windowManager().drawToWindow( *targetWindow );
            }
        };

        platform_io.Renderer_RenderWindow = []( ImGuiViewport* viewport,
                                                void* platformContext )
        {
            if ( PlatformContext* context = (PlatformContext*)platformContext )
            {
                PROFILE_SCOPE("Editor:: Render Platform Window", Profiler::Category::GUI);

                DisplayWindow* targetWindow = (DisplayWindow*)viewport->PlatformHandle;
                DIVIDE_ASSERT( targetWindow != nullptr );

                Editor* editor = &context->editor();

                ImGuiContext* ctx = editor->_imguiContexts[to_base(ImGuiContextType::Editor)];
                ScopedImGuiContext ctxChange(ctx);

                ImDrawData* pDrawData = viewport->DrawData;
                const I32 fb_width = to_I32( pDrawData->DisplaySize.x * ctx->IO.DisplayFramebufferScale.x );
                const I32 fb_height = to_I32( pDrawData->DisplaySize.y * ctx->IO.DisplayFramebufferScale.y );
                const Rect<I32> targetViewport{0, 0, fb_width, fb_height};

                Handle<GFX::CommandBuffer> buffer = GFX::AllocateCommandBuffer("IMGUI Render Window");

                GFX::CommandBuffer& buf = *GFX::Get( buffer );

                GFX::MemoryBarrierCommand memCmd;
                editor->renderDrawList(pDrawData,
                                       2 + targetWindow->getGUID(),
                                       targetViewport,
                                       true,
                                       buf,
                                       memCmd);
                GFX::EnqueueCommand( buf, memCmd );

                context->gfx().flushCommandBuffer( MOV(buffer) );
            }
        };

        platform_io.Platform_SwapBuffers = []( ImGuiViewport* viewport,
                                               void* platformContext )
        {
            if ( g_windowManager != nullptr )
            {
                PlatformContext* context = (PlatformContext*)platformContext;
                DIVIDE_ASSERT( context != nullptr );
                DisplayWindow* targetWindow = (DisplayWindow*)viewport->PlatformHandle;
                DIVIDE_ASSERT( targetWindow != nullptr  );

                context->app().windowManager().flushWindow();
            }
        };

        platform_io.Platform_OnChangedViewport = []( ImGuiViewport* viewport )
        {
            if ( viewport == ImGui::GetMainViewport() && viewport->DpiScale > 0.f )
            {
                if ( const auto* data = static_cast<ImGuiViewportData*>( viewport->PlatformUserData ) )
                {
                    data->_window->context().editor()._queuedDPIValue = viewport->DpiScale;
                }
            }
        };

        const I32 monitorCount = to_I32( monitors.size() );

        platform_io.Monitors.resize( monitorCount );

        for ( I32 i = 0; i < monitorCount; ++i )
        {
            const WindowManager::MonitorData& monitor = monitors[i];
            ImGuiPlatformMonitor& imguiMonitor = platform_io.Monitors[i];

            // Warning: the validity of monitor DPI information on Windows depends on
            // the application DPI awareness settings, which generally needs to be set
            // in the manifest or at runtime.
            imguiMonitor.MainPos = ImVec2( to_F32( monitor.viewport.x ), to_F32( monitor.viewport.y ) );
            imguiMonitor.WorkPos = ImVec2( to_F32( monitor.drawableArea.x ), to_F32( monitor.drawableArea.y ) );

            imguiMonitor.MainSize = ImVec2( to_F32( monitor.viewport.z ), to_F32( monitor.viewport.w ) );
            imguiMonitor.WorkSize = ImVec2( to_F32( monitor.drawableArea.z ), to_F32( monitor.drawableArea.w ) );
            imguiMonitor.DpiScale = monitor.dpi / PlatformDefaultDPI();
        }

        ImGuiViewportData* data = IM_NEW( ImGuiViewportData )();
        data->_window = _mainWindow;
        data->_windowOwned = false;
        editorContext->Viewports[0]->PlatformUserData = data;

        ImGuiContext*& gizmoContext = _imguiContexts[to_base( ImGuiContextType::Gizmo )];
        gizmoContext = ImGui::CreateContext( io.Fonts );
        gizmoContext->Style.FontScaleDpi = editorContext->Style.FontScaleDpi;
        gizmoContext->IO.IniFilename = nullptr;
        initBasicImGUIState( gizmoContext->IO, gizmoContext->PlatformIO, false, _imguiStringBuffers[to_base(ImGuiContextType::Gizmo)]);
        gizmoContext->Viewports[0]->PlatformHandle = _mainWindow;

        _gizmo = std::make_unique<Gizmo>( *this, gizmoContext, 0.3f );
        _gizmo->thickness( _gizmoThickness );

        SDL_SetHint( SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1" );

        DockedWindow::Descriptor descriptor = {};
        descriptor.position = ImVec2( 0, 0 );
        descriptor.size = ImVec2( 300, 550 );
        descriptor.minSize = ImVec2( 200, 200 );
        descriptor.name = ImGui::LocalisedIconLabel( ICON_FK_HUBZILLA, LOCALE_TEXT( "EDITOR_WIN_SOLUTION_EXPLORER" ), ICON_FK_HUBZILLA " Solution Explorer" ).c_str();
        descriptor.showCornerButton = true;
        _dockedWindows[to_base( WindowType::SolutionExplorer )] = std::make_unique<SolutionExplorerWindow>( *this, _context, descriptor );

        descriptor.position = ImVec2( 0, 550 );
        descriptor.size = ImVec2( 300, 400 );
        descriptor.name = ImGui::LocalisedIconLabel( ICON_FK_TACHOMETER, LOCALE_TEXT( "EDITOR_WIN_DIAGNOSTICS" ), ICON_FK_TACHOMETER " Diagnostics" ).c_str();
        _dockedWindows[to_base( WindowType::Diagnostics )] = std::make_unique<SolutionExplorerWindow>( *this, _context, descriptor, SolutionExplorerWindow::Content::Diagnostics );

        descriptor.position = ImVec2( 0, 0 );
        descriptor.size = ImVec2( 300, 550 );
        descriptor.name = ImGui::LocalisedIconLabel( ICON_FK_SUN_O, LOCALE_TEXT( "EDITOR_WIN_DAY_NIGHT" ), ICON_FK_SUN_O " Day/Night" ).c_str();
        _dockedWindows[to_base( WindowType::DayNight )] = std::make_unique<SolutionExplorerWindow>( *this, _context, descriptor, SolutionExplorerWindow::Content::DayNight );

        descriptor.name = ImGui::LocalisedIconLabel( ICON_FK_PICTURE_O, LOCALE_TEXT( "EDITOR_WIN_POSTFX" ), ICON_FK_PICTURE_O " PostFX Settings" ).c_str();
        _dockedWindows[to_base( WindowType::PostFX )] = std::make_unique<PostFXWindow>( *this, _context, descriptor );

        descriptor.showCornerButton = false;
        descriptor.position = ImVec2( to_F32( renderResolution.width ) - 300, 0 );
        descriptor.name = ImGui::LocalisedIconLabel( ICON_FK_PENCIL_SQUARE_O, LOCALE_TEXT( "EDITOR_WIN_PROPERTIES" ), ICON_FK_PENCIL_SQUARE_O " Property Explorer" ).c_str();
        _dockedWindows[to_base( WindowType::Properties )] = std::make_unique<PropertyWindow>( *this, _context, descriptor );

        descriptor.name = ImGui::LocalisedIconLabel( ICON_FK_PAINT_BRUSH, LOCALE_TEXT( "EDITOR_WIN_MATERIAL" ), ICON_FK_PAINT_BRUSH " Material" ).c_str();
        _dockedWindows[to_base( WindowType::Material )] = std::make_unique<MaterialWindow>( *this, _context, descriptor );

        const F32 bottomHeight = std::max( 120.f, (to_F32( renderResolution.height ) - 550.f - 3.f) * 0.5f );
        descriptor.position = ImVec2( 0, to_F32( renderResolution.height ) - bottomHeight - 3.f );
        descriptor.size = ImVec2( to_F32( renderResolution.width * 0.5f ), bottomHeight );
        descriptor.minSize = ImVec2( 200, 120 );
        descriptor.name = ImGui::LocalisedIconLabel( ICON_FK_FOLDER_OPEN, LOCALE_TEXT( "EDITOR_WIN_CONTENT_EXPLORER" ), ICON_FK_FOLDER_OPEN " Content Explorer" ).c_str();
        descriptor.flags |= ImGuiWindowFlags_NoTitleBar;
        _dockedWindows[to_base( WindowType::ContentExplorer )] = std::make_unique<ContentExplorerWindow>( *this, descriptor );

        descriptor.position = ImVec2( to_F32( renderResolution.width * 0.5f ), to_F32( renderResolution.height ) - bottomHeight - 3.f );
        descriptor.size = ImVec2( to_F32( renderResolution.width * 0.5f ), bottomHeight );
        descriptor.minSize = ImVec2( 200, 120 );
        descriptor.name = ImGui::LocalisedIconLabel( ICON_FK_PRINT, LOCALE_TEXT( "EDITOR_WIN_OUTPUT" ), ICON_FK_PRINT " Application Output" ).c_str();
        _dockedWindows[to_base( WindowType::Output )] = std::make_unique<OutputWindow>( *this, descriptor );

        descriptor.position = ImVec2( 150, 150 );
        descriptor.size = ImVec2( 640, 480 );
        descriptor.name = ImGui::LocalisedIconLabel( ICON_FK_EYE, LOCALE_TEXT( "EDITOR_WIN_NODE_PREVIEW" ), ICON_FK_EYE " Node Preview" ).c_str();
        descriptor.minSize = ImVec2( 100, 100 );
        descriptor.flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
        _dockedWindows[to_base( WindowType::NodePreview )] = std::make_unique<NodePreviewWindow>( *this, descriptor );

        descriptor.name = Util::StringFormat( "{} ###AnimatedTitlePlayState", LOCALE_TEXT( "EDITOR_WIN_SCENE_VIEW" ) );
        descriptor.focusOnFirstDraw = true;
        _dockedWindows[to_base( WindowType::SceneView )] = std::make_unique<SceneViewWindow>( *this, descriptor );

        _editorSampler._wrapU = TextureWrap::CLAMP_TO_EDGE;
        _editorSampler._wrapV = TextureWrap::CLAMP_TO_EDGE;
        _editorSampler._wrapW = TextureWrap::CLAMP_TO_EDGE;
        _editorSampler._anisotropyLevel = 0u;

        _nodePreviewRTHandle = createPreviewTarget( "Node_Preview" );

        PushImGuiContext(editorContext);
        _systemTheme.store( SDL_GetSystemTheme(), std::memory_order_relaxed );
        _appliedTheme = EditorTheme::Resolve( _currentTheme, _systemTheme.load( std::memory_order_relaxed ) );
        applyUIScale();
        
        if ( loadFromXML() )
        {
            processInput(true);
            return true;
        }

        return false;
    }

    std::optional<FColour4> Editor::splashBackgroundColour() const
    {
        ImGuiContext* const editorContext = _imguiContexts[to_base( ImGuiContextType::Editor )];
        if ( editorContext == nullptr )
        {
            return std::nullopt;
        }

        const ImVec4& backgroundColour = editorContext->Style.Colors[ImGuiCol_WindowBg];
        return FColour4{ backgroundColour.x, backgroundColour.y, backgroundColour.z, 1.f };
    }

    RenderTargetHandle Editor::createPreviewTarget( const std::string_view name ) const
    {
        TextureDescriptor colour
        {
            ._mipMappingState = MipMappingState::OFF
        };
        TextureDescriptor depth
        {
            ._dataType = GFXDataFormat::FLOAT_32,
            ._packing = GFXImagePacking::DEPTH,
            ._baseFormat = GFXImageFormat::RED,
            ._mipMappingState = MipMappingState::OFF
        };

        RenderTargetDescriptor descriptor{};
        descriptor._attachments.emplace_back( InternalRTAttachmentDescriptor{ colour, _editorSampler, RTAttachmentType::COLOUR, GFXDevice::ScreenTargets::ALBEDO } );
        descriptor._attachments.emplace_back( InternalRTAttachmentDescriptor{ depth, _editorSampler, RTAttachmentType::DEPTH, RTColourAttachmentSlot::SLOT_0 } );
        descriptor._name = name;
        return _context.gfx().renderTargetPool().allocateRT( descriptor );
    }

    void Editor::close()
    {
        _cameraLinkEnabled = false;
        processInput(false);
        releaseIsolatedMouseButtons();
        onUnloadActiveScene();
        for ( resolveModelSpawns(); !_modelSpawns.empty(); resolveModelSpawns() )
        {
            PlatformContextIdleCall();
            std::this_thread::yield();
        }

        if ( _context.kernel().userDataEnabled() )
        {
            if ( _canSaveSettings && !saveToXML() )
            {
                Console::errorfn( LOCALE_STR( "ERROR_EDITOR_FAILED_SAVE_PERSONAL_EDITOR_SETTINGS" ) );
            }
            _context.config().save();
        }
        if ( _infiniteGridPrimitive && !_context.gfx().destroyIMP( _infiniteGridPrimitive ) )
        {
            DebugBreak();
        }
        if ( _axisGizmo && !_context.gfx().destroyIMP( _axisGizmo ) )
        {
            DebugBreak();
        }
        DestroyResource(_infiniteGridProgram);
        for ( auto& entry : _fontTextures )
        {
            DestroyResource( entry.second );
        }
        _fontTextures.clear();
        DestroyResource(_imguiProgram);
        DestroyResource(_imguiPreviewProgram);

        _gizmo.reset();
        _imguiBuffers.clear();

        for ( ImGuiContext* context : _imguiContexts )
        {
            if ( context == nullptr )
            {
                continue;
            }

            ImGui::SetCurrentContext( context );
            ImGui::DestroyPlatformWindows();
            ImGui::DestroyContext( context );
        }
        _imguiContexts.fill( nullptr );

        for ( auto& window : _dockedWindows)
        {
            window.reset();
        }

        // The preview target only exists after init(); a never-initialised editor must not touch the (possibly null) pool
        if ( _nodePreviewRTHandle._rt != nullptr )
        {
            DIVIDE_EXPECTED_CALL( _context.gfx().renderTargetPool().deallocateRT( _nodePreviewRTHandle ) );
        }

        Camera::DestroyCamera( _editorCamera );
        Camera::DestroyCamera( _nodePreviewCamera );
    }

    void Editor::applyUIScale()
    {
        const F32 scale = EditorUIScale::EffectiveScale( _monitorDPIScale, _uiScalePercent );
        _imguiContexts[to_base( ImGuiContextType::Editor )]->Style.FontScaleDpi = scale;
        _imguiContexts[to_base( ImGuiContextType::Gizmo )]->Style.FontScaleDpi = scale;
        // ApplyEditorTheme starts from the unscaled theme and scales it once by FontScaleDpi, so this never compounds.
        // It styles the current ImGui context, which is the editor's.
        Util::ApplyEditorTheme( _appliedTheme );
        _appliedEffectiveScale = scale;
    }

    SceneViewCamera::PoseAccess SceneViewCamera::CameraPair::access( const bool toEditor ) const noexcept
    {
        if ( _gameplay == nullptr || _editor == nullptr )
        {
            return PoseAccess::NO_CAMERA;
        }

        if ( !toEditor && _isOverridden )
        {
            return PoseAccess::OVERRIDDEN;
        }

        const Camera* destination = toEditor ? _editor : _gameplay;
        switch ( destination->mode() )
        {
            case Camera::Mode::SCRIPTED:
            case Camera::Mode::ORBIT:
            case Camera::Mode::THIRD_PERSON:
                return PoseAccess::DRIVEN;
            default: break;
        }

        return CameraAnimator::IsDriving( *destination ) ? PoseAccess::DRIVEN : PoseAccess::WRITABLE;
    }

    SceneViewCamera::CopyResult SceneViewCamera::CameraPair::copy( const bool toEditor ) const
    {
        if ( access( toEditor ) != PoseAccess::WRITABLE )
        {
            return CopyResult::REFUSED;
        }

        const Camera&         source      = toEditor ? *_gameplay : *_editor;
        Camera&               destination = toEditor ? *_editor : *_gameplay;
        const CameraSnapshot& from        = source.snapshot();
        const CameraSnapshot& to          = destination.snapshot();

        if ( from._eye == to._eye && from._orientation._elements == to._orientation._elements )
        {
            return CopyResult::UNCHANGED;
        }

        ApplyCameraPose( destination, CaptureCameraPose( source ), CameraTrackChannel::EYE | CameraTrackChannel::ROTATION );
        destination.updateLookAt();
        return CopyResult::CHANGED;
    }

    SceneViewCamera::CopyResult SceneViewCamera::CameraPair::syncFrom( const Camera& view ) const
    {
        if ( &view == _editor || &view == _gameplay )
        {
            return copy( &view == _gameplay );
        }
        return CopyResult::REFUSED;
    }

    PlayerIndex Editor::firstPlayer() const noexcept
    {
        return activeSceneOrNull() != nullptr ? _context.kernel().projectManager()->playerSlot( 0u ) : Config::MAX_LOCAL_PLAYER_COUNT;
    }

    SceneViewCamera::CameraPair Editor::sceneViewCameras() const noexcept
    {
        const PlayerIndex player = firstPlayer();
        if ( player == Config::MAX_LOCAL_PLAYER_COUNT )
        {
            return { ._editor = _editorCamera };
        }

        return
        {
            _editorCamera,
            Attorney::ProjectManagerEditor::playerCamera( _context.kernel().projectManager().get(), player, false ),
            activeSceneOrNull()->state()->playerState( player ).overrideCamera() != nullptr
        };
    }

    void Editor::syncLinkedCameras( const Camera& view )
    {
        if ( !_cameraLinkEnabled || !running() )
        {
            return;
        }

        const SceneViewCamera::CameraPair cameras = sceneViewCameras();
        if ( cameras._gameplay == nullptr || activeSceneOrNull()->simulationResetPending() )
        {
            return;
        }

        const SceneViewCamera::CopyResult result = cameras.syncFrom( view );
        if ( result == SceneViewCamera::CopyResult::CHANGED &&
             &view == cameras._editor && _simulationState == SimulationState::STOPPED )
        {
            unsavedSceneChanges( true );
        }
    }

    void Editor::copySceneViewCamera( const bool toEditor )
    {
        _frameSceneSeconds = 0.f;
        const SceneViewCamera::CameraPair cameras = sceneViewCameras();
        const CameraPose previousPose = cameras._gameplay != nullptr ? CaptureCameraPose( *cameras._gameplay ) : CameraPose{};
        if ( cameras.copy( toEditor ) != SceneViewCamera::CopyResult::CHANGED || toEditor || simulationBaselineActive() )
        {
            return;
        }

        const PlayerIndex player = firstPlayer();
        UndoEntry<CameraPose> undo{};
        undo._name       = LOCALE_TEXT( "EDITOR_UNDO_COPY_CAMERA_TO_PLAYER" );
        undo._ownerGUID  = Attorney::ProjectManagerEditor::playerNodeGUID( _context.kernel().projectManager().get(), player );
        undo._oldVal     = previousPose;
        undo._newVal     = CaptureCameraPose( *cameras._gameplay );
        undo._dataSetter = [this, player]( const CameraPose& pose )
        {
            restorePlayerCameraPose( player, pose );
        };
        undo._canApply   = [this, player]
        {
            return canRestorePlayerCameraPose( player );
        };
        registerUndoEntry( undo );
        unsavedSceneChanges( true );
    }

    void Editor::restorePlayerCameraPose( const PlayerIndex player, const CameraPose& pose )
    {
        Scene* scene = activeSceneOrNull();
        if ( scene == nullptr )
        {
            return;
        }

        _cameraLinkEnabled = false; // Link would overwrite the restored pose
        if ( scene->simulationBaseline().active() )
        {
            scene->simulationBaseline().rebasePlayerCamera( player, pose._eye, pose._orientation );
        }
        else if ( Camera* camera = Attorney::ProjectManagerEditor::playerCamera( _context.kernel().projectManager().get(), player, true ) )
        {
            ApplyCameraPose( *camera, pose, CameraTrackChannel::EYE | CameraTrackChannel::ROTATION );
            camera->updateLookAt();
        }
        unsavedSceneChanges( true );
    }

    bool Editor::canRestorePlayerCameraPose( const PlayerIndex player ) const noexcept
    {
        if ( activeSceneOrNull() == nullptr )
        {
            return false;
        }

        const SceneViewCamera::CameraPair cameras
        {
            _editorCamera,
            Attorney::ProjectManagerEditor::playerCamera( _context.kernel().projectManager().get(), player, true )
        };
        const SceneViewCamera::PoseAccess access = cameras.access( false );
        // A simulation restores its baseline when it ends, whatever drives the camera now
        return access == SceneViewCamera::PoseAccess::WRITABLE ||
               ( access == SceneViewCamera::PoseAccess::DRIVEN && simulationBaselineActive() );
    }

    void Editor::onPlayerAdded( const PlayerIndex idx ) noexcept
    {
        // Link must not move on to the player who is first now
        if ( idx == firstPlayer() )
        {
            _cameraLinkEnabled = false;
        }
    }

    void Editor::onPlayerRemoved( const PlayerIndex idx, const I64 nodeGUID )
    {
        // The next player in this slot must not get the camera pose of the one who left
        _undoManager->removeEntriesForOwner( nodeGUID );
        if ( idx == firstPlayer() )
        {
            _cameraLinkEnabled = false;
        }
    }

    const Camera* Editor::effectiveSceneViewCamera() const noexcept
    {
        const auto& projectManager = _context.kernel().projectManager();
        if ( projectManager == nullptr || projectManager->activeProject() == nullptr || projectManager->activeProject()->getActiveScene() == nullptr )
        {
            return nullptr;
        }

        return projectManager->activePlayerCount() > 0u ? activeSceneOrNull()->displayCamera() : nullptr;
    }

    void Editor::updateEditorFocus()
    {
        const bool editorHasFocus = hasFocus();
        _imguiContexts[to_base(ImGuiContextType::Editor)]->IO.ConfigNavCaptureKeyboard = editorHasFocus;

        _context.kernel().projectManager()->onChangeFocus( !editorHasFocus );
        Attorney::GizmoEditor::onSceneFocus( _gizmo.get(), !editorHasFocus );
    }

    void Editor::toggle( const bool state )
    {
        if ( running() == state )
        {
            return;
        }
        if ( isInit() )
        {
            toggleInternal(state);
        }
        else
        {
            _queueToggle = state;
        }
    }

    Scene* Editor::activeSceneOrNull() const noexcept
    {
        const auto& projectManager = _context.kernel().projectManager();
        const bool hasProject = projectManager != nullptr && projectManager->activeProject() != nullptr;
        return hasProject ? projectManager->activeProject()->getActiveScene() : nullptr;
    }

    void Editor::setSimulationPaused( const bool paused )
    {
        if ( !paused )
        {
            setSimulationState( SimulationState::PLAYING );
        }
        else if ( _simulationState == SimulationState::PLAYING )
        {
            setSimulationState( SimulationState::PAUSED );
        }
    }

    void Editor::setSimulationState( const SimulationState state )
    {
        Scene* scene = activeSceneOrNull();

        switch ( state )
        {
            case SimulationState::PLAYING:
            {
                if ( _simulationState == SimulationState::STOPPED && scene != nullptr )
                {
                    scene->beginSimulation();
                }
                _stepQueue       = 0u;
                _simulationState = SimulationState::PLAYING;
            }
            break;
            case SimulationState::PAUSED:
            {
                if ( _simulationState == SimulationState::PLAYING )
                {
                    _simulationState = SimulationState::PAUSED;
                }
            }
            break;
            case SimulationState::STOPPED:
            {
                if ( _simulationState != SimulationState::STOPPED )
                {
                    if ( scene != nullptr )
                    {
                        scene->requestSimulationStop();
                    }
                    _stepQueue                   = 0u;
                    _cameraLinkEnabled           = false;
                    _simulationStopStatusPending = scene != nullptr && scene->simulationBaseline().active();
                    _simulationState             = SimulationState::STOPPED;
                }
            }
            break;
            default:
                DIVIDE_UNEXPECTED_CALL();
        }

        _context.sfx().setSimulationPaused( inEditMode() );
    }

    void Editor::queueSimulationSteps( const U32 steps )
    {
        if ( _simulationState == SimulationState::PLAYING )
        {
            return;
        }

        if ( _simulationState == SimulationState::STOPPED )
        {
            Scene* scene = activeSceneOrNull();
            if ( scene != nullptr )
            {
                scene->beginSimulation();
            }
            _simulationState = SimulationState::PAUSED;
            _context.sfx().setSimulationPaused( inEditMode() );
        }

        _stepQueue = steps;
    }

    void Editor::onSimulationStepTicked() noexcept
    {
        if ( _stepQueue > 0u )
        {
            --_stepQueue;
        }
    }

    void Editor::onNodeTransformEdited( const SceneGraphNode& node, const U32 partsMask ) const
    {
        // Values written while playing are simulated and must not become defaults
        if ( _simulationState == SimulationState::PLAYING )
        {
            return;
        }

        Scene* scene = activeSceneOrNull();
        if ( scene != nullptr )
        {
            scene->rebaseSimulationDefault( node, partsMask );
        }

        if ( TransformComponent* transform = node.get<TransformComponent>() )
        {
            Attorney::TransformComponentEditor::onEdited( *transform, authoredTransform( node )._default, partsMask );
        }
    }

    void Editor::onNodeTransformRestored( const SceneGraphNode&    node,
                                          const U32                partsMask,
                                          const AuthoredTransform& authored ) const
    {
        if ( _simulationState == SimulationState::PLAYING )
        {
            return;
        }

        Scene* scene = activeSceneOrNull();
        if ( scene != nullptr )
        {
            scene->rebaseSimulationDefault( node, partsMask, authored._default );
        }

        if ( TransformComponent* transform = node.get<TransformComponent>() )
        {
            TransformValues edit = authoredTransform( node )._edit;
            CopyTransformParts( edit, authored._edit, partsMask );
            Attorney::TransformComponentEditor::onEdited( *transform, edit, partsMask );
        }
    }

    AuthoredTransform Editor::authoredTransform( const SceneGraphNode& node ) const
    {
        const Scene* scene = activeSceneOrNull();
        if ( scene != nullptr )
        {
            return scene->authoredTransform( node );
        }

        const TransformValues values =
            Attorney::TransformComponentEditor::pendingLocalValues( *node.get<TransformComponent>() );
        return { ._default = values, ._edit = values };
    }

    U32 Editor::simulationRun() const noexcept
    {
        const Scene* scene = activeSceneOrNull();
        return scene != nullptr ? scene->simulationRun() : 0u;
    }

    bool Editor::simulationBaselineActive() const noexcept
    {
        const Scene* scene = activeSceneOrNull();
        return scene != nullptr && scene->simulationBaseline().active();
    }

    bool Editor::modalDialogOpen() const
    {
        const ScopedImGuiContext ctx( _imguiContexts[to_base( ImGuiContextType::Editor )] );
        return ImGui::GetTopMostPopupModal() != nullptr;
    }

    SceneGraphNode* Editor::findSceneNode( const I64 guid ) const
    {
        const Scene* scene = activeSceneOrNull();
        return scene != nullptr && guid != -1 ? scene->sceneGraph()->findNode( guid ) : nullptr;
    }

    void Editor::onSceneDefaultEdited( const SceneDefaultsField field )
    {
        if ( _simulationState == SimulationState::PLAYING )
        {
            return;
        }

        Scene* scene = activeSceneOrNull();
        if ( scene != nullptr )
        {
            scene->rebaseSimulationSceneDefault( field );
        }
        unsavedSceneChanges( true );
    }

    void Editor::toggleInternal( const bool state )
    {
        DIVIDE_ASSERT(state != running());

        if ( state && !_context.gfx().canRender() )
        {
            Console::printfn( LOCALE_STR( "EDITOR_CLOSED_WITHOUT_RENDERING" ) );
            return;
        }

        auto& sMgr = _context.kernel().projectManager();
        Scene* activeScene = sMgr->activeProject()->getActiveScene();

        Reset( _windowFocusState );
        releaseIsolatedMouseButtons();
        updateEditorFocus();

        if ( !state )
        {
            stopCameraDrag();
            _modelSpawns.cancel();
            _cameraDragButtons = 0u;
            // The menu bar is the drag area of a borderless window, and it is gone while the editor is closed
            _context.mainWindow().customChromeDragArea( {} );
            static_cast<ContentExplorerWindow*>( _dockedWindows[to_base( WindowType::ContentExplorer )].get() )->clearPreview();
            _context.kernel().applyMainWindowChrome( false );
            // Held keys keep their owner; the Kernel routes a closed editor's key events to settle them
            _keyRouting.suspend();
            _context.app().windowManager().requestTextInput( InputConsumerType::Editor, false );
            for ( ImGuiContext* imguiContext : _imguiContexts )
            {
                if ( imguiContext != nullptr )
                {
                    ClearImGuiInput( imguiContext->IO );
                    // The text field that had focus is gone: don't let the reopened editor's first update act on it
                    imguiContext->WantTextInputNextFrame = -1;
                }
            }

            if ( _simulationState == SimulationState::STOPPED )
            {
                activeScene->beginSimulation();
                _simulationState = SimulationState::PAUSED;
            }

            _context.config().save();
            _cameraLinkEnabled = false;
            activeScene->state()->renderState().disableOption( SceneRenderState::RenderOptions::SELECTION_GIZMO );
            activeScene->state()->renderState().disableOption( SceneRenderState::RenderOptions::ALL_GIZMOS );
            if ( !_context.kernel().projectManager()->resetSelection( 0, true ) )
            {
                NOP();
            }
        }
        else
        {
            sMgr->dropSavedTransformEdits( *activeScene );
            _context.kernel().applyMainWindowChrome( true );
            // The editor ignores the mouse while a player looks around with it
            activeScene->unlockAllCameraLook();
            _stepQueue = 0;
            if ( _context.kernel().paused() )
            {
                _context.kernel().paused( false );
                setSimulationPaused( true );
            }
            activeScene->state()->renderState().toggleOption( SceneRenderState::RenderOptions::SELECTION_GIZMO, simulationPaused() );
            static_cast<ContentExplorerWindow*>( _dockedWindows[to_base( WindowType::ContentExplorer )].get() )->init();
      
            if ( !_axisGizmo )
            {
                _axisGizmo = _context.gfx().newIMP( "Editor Scene Axis Gizmo" );
                _axisGizmo->setPipelineDescriptor( _axisGizmoPipelineDesc );

                const auto addValAnd10Percent = []( const F32 val )
                {
                    return val + ((val * 10) / 100.f);
                };
                const auto addValMinus20Percent = []( const F32 val )
                {
                    return val - ((val * 20) / 100.f);
                };

                std::array<IM::ConeDescriptor, 6> descriptors;
                for ( IM::ConeDescriptor& descriptor : descriptors )
                {
                    descriptor.slices = 4u;
                    descriptor.noCull = true;
                }

                // Shafts
                descriptors[0].direction = WORLD_X_NEG_AXIS;
                descriptors[1].direction = WORLD_Y_NEG_AXIS;
                descriptors[2].direction = WORLD_Z_NEG_AXIS;

                descriptors[0].length = 2.0f;
                descriptors[1].length = 1.5f;
                descriptors[2].length = 2.0f;

                descriptors[0].root = VECTOR3_ZERO + float3( addValAnd10Percent( descriptors[0].length ), 0.f, 0.f );
                descriptors[1].root = VECTOR3_ZERO + float3( 0.f, addValAnd10Percent( descriptors[1].length ), 0.f );
                descriptors[2].root = VECTOR3_ZERO + float3( 0.f, 0.f, addValAnd10Percent( descriptors[2].length ) );

                descriptors[0].radius = 0.05f;
                descriptors[1].radius = 0.05f;
                descriptors[2].radius = 0.05f;

                descriptors[0].colour = UColour4( 255, 0, 0, 255 );
                descriptors[1].colour = UColour4( 0, 255, 0, 255 );
                descriptors[2].colour = UColour4( 0, 0, 255, 255 );

                // Arrow heads
                descriptors[3].direction = WORLD_X_NEG_AXIS;
                descriptors[4].direction = WORLD_Y_NEG_AXIS;
                descriptors[5].direction = WORLD_Z_NEG_AXIS;

                descriptors[3].length = 0.5f;
                descriptors[4].length = 0.5f;
                descriptors[5].length = 0.5f;

                descriptors[3].root = VECTOR3_ZERO + float3( addValMinus20Percent( descriptors[0].length ) + 0.50f, 0.f, 0.f );
                descriptors[4].root = VECTOR3_ZERO + float3( 0.f, addValMinus20Percent( descriptors[1].length ) + 0.50f, 0.f );
                descriptors[5].root = VECTOR3_ZERO + float3( 0.f, 0.f, addValMinus20Percent( descriptors[2].length ) + 0.50f );

                descriptors[3].radius = 0.15f;
                descriptors[4].radius = 0.15f;
                descriptors[5].radius = 0.15f;

                descriptors[3].colour = UColour4( 255, 0, 0, 255 );
                descriptors[4].colour = UColour4( 0, 255, 0, 255 );
                descriptors[5].colour = UColour4( 0, 0, 255, 255 );

                _axisGizmo->fromCones( descriptors );
            }
        }

        running(state);
        _context.sfx().setSimulationPaused( inEditMode() );
        processInput(state);
    }

    void Editor::update( const U64 deltaTimeUS )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GUI );

        static bool allGizmosEnabled = false;

        Time::ScopedTimer timer( _editorUpdateTimer );

        for ( ImGuiContext* context : _imguiContexts )
        {
            context->IO.DeltaTime = Time::MicrosecondsToSeconds<F32>( deltaTimeUS );

            ToggleCursor( !context->IO.MouseDrawCursor );

            if (context->IO.MouseDrawCursor || context->MouseCursor == ImGuiMouseCursor_None )
            {
                WindowManager::SetCursorStyle( CursorStyle::NONE );
            }
            else if ( !COMPARE(context->IO.MousePos.x, -1.f ) && !COMPARE(context->IO.MousePos.y, -1.f ) )
            {
                switch (context->MouseCursor )
                {
                    default:
                    case ImGuiMouseCursor_Arrow:
                        WindowManager::SetCursorStyle( CursorStyle::ARROW );
                        break;
                    case ImGuiMouseCursor_TextInput: // When hovering over InputText, etc.
                        WindowManager::SetCursorStyle( CursorStyle::TEXT_INPUT );
                        break;
                    case ImGuiMouseCursor_ResizeAll: // Unused
                        WindowManager::SetCursorStyle( CursorStyle::RESIZE_ALL );
                        break;
                    case ImGuiMouseCursor_ResizeNS: // Unused
                        WindowManager::SetCursorStyle( CursorStyle::RESIZE_NS );
                        break;
                    case ImGuiMouseCursor_ResizeEW: // When hovering over a column
                        WindowManager::SetCursorStyle( CursorStyle::RESIZE_EW );
                        break;
                    case ImGuiMouseCursor_ResizeNESW: // Unused
                        WindowManager::SetCursorStyle( CursorStyle::RESIZE_NESW );
                        break;
                    case ImGuiMouseCursor_ResizeNWSE: // When hovering over the
                        // bottom-right corner of a window
                        WindowManager::SetCursorStyle( CursorStyle::RESIZE_NWSE );
                        break;
                    case ImGuiMouseCursor_Hand:
                        WindowManager::SetCursorStyle( CursorStyle::HAND );
                        break;
                }
            }
        }

        // A text field that had focus in the last finished frame gets typed characters from now on. IO.WantTextInput
        // only catches up at the next NewFrame, so read the value that frame's EndFrame left for it. A closed editor
        // starts no ImGui frames, so its contexts keep the last frame's state: ignore them.
        bool wantsTextInput = false;
        if ( running() )
        {
            for ( const ImGuiContext* context : _imguiContexts )
            {
                wantsTextInput = wantsTextInput || context->WantTextInputNextFrame > 0;
            }
        }
        _context.app().windowManager().requestTextInput( InputConsumerType::Editor, wantsTextInput );

        nodePreviewWindowVisible(false);

        if ( _gizmoSelectionRefresh.pending() &&
             _gizmoSelectionRefresh.consumeIfIdle( _gizmo->isUsing() ) )
        {
            Attorney::GizmoEditor::updateSelections( _gizmo.get() );
        }

        Attorney::GizmoEditor::update( _gizmo.get(), deltaTimeUS );

        if ( running() )
        {
            nodePreviewWindowVisible( _dockedWindows[to_base( WindowType::NodePreview )]->visible() );

            _statusBar->update( deltaTimeUS );
            _optionsWindow->update( deltaTimeUS );

            static_cast<ContentExplorerWindow*>(_dockedWindows[to_base( WindowType::ContentExplorer )].get())->update( deltaTimeUS );
            materialWindow()->update();

            auto& sMgr = _context.kernel().projectManager();
            const bool scenePaused = (simulationPaused() && _stepQueue == 0);

            Scene* activeScene = sMgr->activeProject()->getActiveScene();

            if ( _simulationStopStatusPending && !activeScene->simulationResetPending() )
            {
                _simulationStopStatusPending = false;
                _gizmoSelectionRefresh.request();
                Str<128> msgBuffer;
                Util::StringFormatTo( msgBuffer,
                                      LOCALE_TEXT( "EDITOR_STATUS_SIMULATION_STOPPED" ),
                                      activeScene->simulationBaseline().stats()._restoredTransforms );
                showStatusMessage( std::string_view( msgBuffer.c_str(), msgBuffer.size() ),
                                   Time::SecondsToMilliseconds<F32>( 3.0f ),
                                   false );
            }

            if ( _isScenePaused != scenePaused )
            {
                _isScenePaused = scenePaused;

                _gizmo->enable( _isScenePaused );
                if ( _simulationState == SimulationState::STOPPED )
                {
                    // The selection survives Stop; nodes the reset destroys clear themselves from it
                    const Selections& selection = activeScene->getCurrentSelection( 0 );
                    std::array<SceneGraphNode*, Selections::MAX_SELECTIONS> keptNodes{};
                    size_t                                                  keptCount = 0u;
                    for ( U8 i = 0u; i < selection._selectionCount; ++i )
                    {
                        if ( SceneGraphNode* node = activeScene->sceneGraph()->findNode( selection._selections[i] ) )
                        {
                            keptNodes[keptCount++] = node;
                        }
                    }
                    Attorney::GizmoEditor::updateSelections( _gizmo.get(), std::span<SceneGraphNode* const>{ keptNodes.data(), keptCount } );
                }
                // ToDo: Find a way to keep current selection between running and editing
                // states. Maybe have 2 different selections flags?(i.e. in-editor and
                // in-game) - Ionut
                else if ( !sMgr->resetSelection( 0, true ) )
                {
                    NOP();
                }
                if ( _isScenePaused )
                {
                    activeScene->state()->renderState().enableOption( SceneRenderState::RenderOptions::SELECTION_GIZMO );
                    if ( allGizmosEnabled )
                    {
                        activeScene->state()->renderState().enableOption( SceneRenderState::RenderOptions::ALL_GIZMOS );
                    }
                }
                else
                {
                    allGizmosEnabled = activeScene->state()->renderState().isEnabledOption( SceneRenderState::RenderOptions::ALL_GIZMOS );
                    activeScene->state()->renderState().disableOption( SceneRenderState::RenderOptions::SELECTION_GIZMO );
                    activeScene->state()->renderState().disableOption( SceneRenderState::RenderOptions::ALL_GIZMOS );
                }
            }

            SceneGraphNode* subject = nullptr;
            if ( nodePreviewWindowVisible() && _previewNodeGUID != -1 )
            {
                subject = previewMeshNode();
                if ( subject == nullptr || subject->getGUID() != _previewNodeGUID )
                {
                    subject = activeScene->sceneGraph()->findNodeByGUID( _previewNodeGUID );
                }
            }

            _nodePreviewHasNode = subject != nullptr;
            if ( subject != nullptr )
            {
                const BoundingSphere bounds = SceneGraph::GetBounds( subject );
                NodePreviewWindow::UpdateCamera( *nodePreviewCamera(),
                                                 bounds._sphere.center,
                                                 bounds._sphere.radius,
                                                 _framedPreviewGUID != _previewNodeGUID );
                const auto*     preview          = static_cast<const NodePreviewWindow*>( _dockedWindows[to_base( WindowType::NodePreview )].get() );
                const vec2<U16> previewSize      = preview->previewSize();
                const bool      rtMatchesPreview = previewSize.x > 0 && previewSize.y > 0 &&
                                              _nodePreviewRTHandle._rt != nullptr &&
                                              previewSize == _nodePreviewRTHandle._rt->getResolution();
                if ( bounds._sphere.radius > EPSILON_F32 && rtMatchesPreview )
                {
                    _framedPreviewGUID = _previewNodeGUID;
                }
            }
            else if ( _previewNodeGUID == -1 )
            {
                _framedPreviewGUID = -1;
            }

            // The stage draws one view per frame
            _previewView = {};
            MaterialPreview& materialPreview = materialWindow()->preview();
            _materialPreviewTurn = materialPreview.needsRender() && ( subject == nullptr || !_materialPreviewTurn );
            if ( _materialPreviewTurn )
            {
                _previewView = materialPreview.nextView();
            }
            else if ( subject != nullptr )
            {
                _previewView = PreviewView
                {
                    ._camera = nodePreviewCamera(),
                    ._detachedRoot = previewMeshNode(),
                    ._nodeGUID = _previewNodeGUID,
                    ._target = _nodePreviewRTHandle._targetID,
                    ._background = nodePreviewBGColour()
                };
            }
            Attorney::ProjectManagerEditor::editorPreviewNode( sMgr.get(), _previewView._nodeGUID );

            updateEditorCamera( Time::MicrosecondsToSeconds<F32>( deltaTimeUS ) );

            if ( _gridSettingsDirty )
            {
                PushConstantsStruct fastData{};
                fastData.data[0]._vec[0].xy.set( infiniteGridAxisWidth(), infiniteGridScale() );
                _infiniteGridPrimitive->setPushConstants( fastData );
                _gridSettingsDirty = false;
            }
        }
    }

    bool Editor::render()
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GUI );

        const bool readOnly = Focused( _windowFocusState ) || _showOptionsWindow;

        // Submit the top menu bar and bottom status bar before sizing the dockspace host so WorkPos/WorkSize
        // reflect scale changes in the same frame instead of lagging one frame behind.
        _menuBar->draw( readOnly, _showOptionsWindow );
        _statusBar->draw( readOnly );

        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        const ImRect workRect = static_cast<const ImGuiViewportP*>(viewport)->GetBuildWorkRect();
        ImGui::SetNextWindowPos( workRect.Min );
        ImGui::SetNextWindowSize( workRect.GetSize() );
        ImGui::SetNextWindowViewport( viewport->ID );
        ImGui::PushStyleVar( ImGuiStyleVar_WindowRounding, 0.0f );
        ImGui::PushStyleVar( ImGuiStyleVar_WindowBorderSize, 0.0f );
        ImGui::PushStyleVar( ImGuiStyleVar_WindowPadding, ImVec2( 0.0f, 0.0f ) );

        // renderDrawList clears to WindowBg. Both the host and the passthrough dockspace
        // would paint it again over the whole work area, before the docked windows draw.
        ImGuiStyle& style = ImGui::GetStyle();
        const bool useClearColour = style.Alpha == 1.f && style.Colors[ImGuiCol_WindowBg].w == 1.f;
        if ( useClearColour )
        {
            ImGui::PushStyleColor( ImGuiCol_WindowBg, IM_COL32_BLACK_TRANS );
        }

        constexpr ImGuiWindowFlags windowFlags = ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus;
        ImGui::Begin( "Editor", nullptr, windowFlags );
        ImGui::PopStyleVar( 3 );

        const F32 originalSize = style.WindowMinSize.x;
        style.WindowMinSize.x = 300.f;
        const ImGuiID dockspace_id = ImGui::GetID( "EditorDockspace" );
        const auto windowName = [this]( const WindowType type ) { return _dockedWindows[to_base( type )]->descriptor().name.c_str(); };
        const DockedWindow::DefaultLayoutWindows layoutWindows
        {
            ._content        = windowName( WindowType::ContentExplorer ),
            ._output         = windowName( WindowType::Output ),
            ._solution       = windowName( WindowType::SolutionExplorer ),
            ._postFX         = windowName( WindowType::PostFX ),
            ._properties     = windowName( WindowType::Properties ),
            ._preview        = windowName( WindowType::NodePreview ),
            ._scene          = windowName( WindowType::SceneView ),
            ._diagnostics    = windowName( WindowType::Diagnostics ),
            ._dayNight       = windowName( WindowType::DayNight ),
            ._material       = windowName( WindowType::Material ),
            ._migratePreview = !_previewLayoutInitialized
        };
        DockedWindow::UpdateLayout( dockspace_id, workRect.GetSize(), layoutWindows, std::exchange( _resetLayout, false ) );
        _previewLayoutInitialized = true;
        ImGui::DockSpace( dockspace_id, ImVec2( 0.0f, 0.0f ), ImGuiDockNodeFlags_PassthruCentralNode );
        style.WindowMinSize.x = originalSize;
        if ( useClearColour )
        {
            ImGui::PopStyleColor();
        }

        for ( auto& window : _dockedWindows )
        {
            // Only panes in this dockspace have the screen clear behind them. DockIsActive
            // is still false for single-tab nodes until Begin() draws their background.
            if ( useClearColour && !readOnly )
            {
                const ImGuiWindow* pane = ImGui::FindWindowByName( window->descriptor().name.c_str() );
                ImGuiDockNode* node = pane && pane->WasActive ? pane->DockNode : nullptr;
                if ( node && node->HostWindow && node->LastFrameActive == ImGui::GetFrameCount() &&
                     ImGui::DockNodeGetRootNode( node )->ID == dockspace_id )
                {
                    ImGui::SetNextWindowBgAlpha( 0.f );
                }
            }
            window->draw( readOnly );
        }

        if (readOnly)
        {
            ImGui::BeginDisabled();
        }

        if ( _showMemoryEditor && !_showOptionsWindow )
        {
            if ( _memoryEditorData.first != nullptr && _memoryEditorData.second > 0 )
            {

                static MemoryEditor memEditor;
                memEditor.DrawWindow( ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_WIN_MEMORY_EDITOR" ), "Memory Editor" ).c_str(), _memoryEditorData.first, _memoryEditorData.second );

                if ( !memEditor.Open )
                {
                    _memoryEditorData = { nullptr, 0 };
                }
            }
        }

        if ( _showSampleWindow && !_showOptionsWindow )
        {
            ImGui::SetNextWindowPos( ImVec2( 650, 20 ), ImGuiCond_FirstUseEver );
            ImGui::ShowDemoWindow( &_showSampleWindow );
        }

        renderModelSpawnModal();

        if (readOnly)
        {
            ImGui::EndDisabled();
        }

        _optionsWindow->draw( _showOptionsWindow );
        DockedWindow::DrawResizeTooltip();
        ImGui::End();

        return true;
    }
    void Editor::infiniteGridAxisWidth( const F32 value ) noexcept
    {
        _infiniteGridAxisWidth = value;
        _gridSettingsDirty = true;
    }

    void Editor::infiniteGridScale( const F32 value ) noexcept
    {
        _infiniteGridScale = value;
        _gridSettingsDirty = true;
    }

    void Editor::gizmoThickness( const F32 value ) noexcept
    {
        _gizmoThickness = std::clamp( value, Config::Editor::GIZMO_MIN_THICKNESS, Config::Editor::GIZMO_MAX_THICKNESS );
        if ( _gizmo != nullptr )
        {
            _gizmo->thickness( _gizmoThickness );
        }
    }

    bool Editor::isNodeInView( const SceneGraphNode& node ) const noexcept
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GUI );

        const I64 targetGUID = node.getGUID();

        const auto& visibleNodes = _context.kernel().projectManager()->getRenderedNodeList();
        const size_t nodeCount = visibleNodes.size();
        for ( size_t i = 0u; i < nodeCount; ++i )
        {
            if ( visibleNodes.node( i )._node->getGUID() == targetGUID )
            {
                return true;
            }
        }

        return false;
    }

    void Editor::postRender( const RenderStage stage,
                             const CameraSnapshot& cameraSnapshot,
                             const RenderTargetID target,
                             GFX::CommandBuffer& bufferInOut,
                             GFX::MemoryBarrierCommand& memCmdInOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GUI );

        if ( stage == RenderStage::NODE_PREVIEW || !running() || !_isScenePaused )
        {
            return;
        }

        const bool infiniteGridEnabled = infiniteGridEnabledScene();

        if ( infiniteGridEnabled && _infiniteGridPrimitive )
        {
            _infiniteGridPrimitive->getCommandBuffer( bufferInOut, memCmdInOut );
        }

        // Debug axis: the axis arrow gizmo in the corner of the screen
        // This is toggleable, so check if it's actually requested
        if ( sceneGizmoEnabled() && _axisGizmo && !RenderSmokeTest::FrameCaptureRequested() )
        {
            const auto& rt = _context.gfx().renderTargetPool().getRenderTarget( target );
            const U16 windowWidth = rt->getWidth();

            // We need to transform the gizmo so that it always remains axis aligned
            // Create a world matrix using a look at function with the eye position
            // backed up from the camera's view direction
            const mat4<F32>& viewMatrix = cameraSnapshot._viewMatrix;
            // Apply the inverse view matrix so that it cancels out in the shader
            const mat4<F32> worldMatrix( Camera::LookAt( -viewMatrix.getForwardVec() * 5, VECTOR3_ZERO, viewMatrix.getUpVec() ) * cameraSnapshot._invViewMatrix );

            // Submit the draw command, rendering it in a tiny viewport in the lower right corner
            constexpr I32 viewportDim = 256;
            constexpr I32 viewportPadding = 6;

            GFX::EnqueueCommand<GFX::SetViewportCommand>( bufferInOut)->_viewport =
            {
                windowWidth - (viewportDim - viewportPadding),
                viewportPadding,
                viewportDim,
                viewportDim
            };

            _axisGizmo->getCommandBuffer( worldMatrix, bufferInOut, memCmdInOut );
        }
    }

    void Editor::drawScreenOverlay( const Camera* camera, const Rect<I32>& targetViewport, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut ) const
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GUI );
        Attorney::GizmoEditor::render( _gizmo.get(), camera, targetViewport, bufferInOut, memCmdInOut );
    }

    bool Editor::framePostRender( [[maybe_unused]] const FrameEvent& evt )
    {
        return true;
    }

    void Editor::getCommandBuffer( GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GUI );

        for ( auto& window : _dockedWindows )
        {
            window->backgroundUpdate();
        }

        if ( !running() )
        {
            return;
        }

        Time::ScopedTimer timer( _editorRenderTimer );
        ImGuiContext* ctx = _imguiContexts[to_base( ImGuiContextType::Editor )];

        if (ctx->IO.ConfigFlags & ImGuiConfigFlags_ViewportsEnable ) [[likely]]
        {
            bool found = false;
            for ( I32 n = 0; n < ctx->PlatformIO.Viewports.Size; n++ )
            {
                const ImGuiViewport* viewport = ctx->PlatformIO.Viewports[n];
                const DisplayWindow* window = static_cast<DisplayWindow*>(viewport->PlatformHandle);
                // For a window being dragged, ImGui looks for the one behind it, but only if it is told about the dragged one
                if ( window != nullptr && window->isHovered() )
                {
                    ctx->IO.AddMouseViewportEvent( viewport->ID );
                    found = true;
                }
            }
            if ( !found )
            {
                ctx->IO.AddMouseViewportEvent( 0 );
            }
        }

        ScopedImGuiContext ctxSwitch(ctx);
        if ( _queuedDPIValue >= 0.f )
        {
            _monitorDPIScale = _queuedDPIValue;
            _queuedDPIValue = -1.f;
        }

        const I32 resolvedTheme = EditorTheme::Resolve( _currentTheme, _systemTheme.load( std::memory_order_relaxed ) );
        const F32 effectiveScale = EditorUIScale::EffectiveScale( _monitorDPIScale, _uiScalePercent );
        if ( resolvedTheme != _appliedTheme || std::abs( effectiveScale - _appliedEffectiveScale ) > 0.0001f )
        {
            _appliedTheme = resolvedTheme;
            applyUIScale();
        }

        ImGui::NewFrame();

        if ( render() ) [[likely]]
        {
            ImGui::Render();
            _menuBar->updateTitleDragArea();

            ImDrawData* pDrawData = ImGui::GetDrawData();
            const I32 fb_width = to_I32( pDrawData->DisplaySize.x * ctx->IO.DisplayFramebufferScale.x );
            const I32 fb_height = to_I32( pDrawData->DisplaySize.y * ctx->IO.DisplayFramebufferScale.y );
            const Rect<I32> targetViewport{0, 0, fb_width, fb_height};

            pDrawData->ScaleClipRects( ctx->IO.DisplayFramebufferScale );

            renderDrawList( pDrawData,
                            0,
                            targetViewport,
                            true,
                            bufferInOut,
                            memCmdInOut );
            
            if (ctx->IO.ConfigFlags & ImGuiConfigFlags_ViewportsEnable ) [[likely]]
            {
                ImGui::UpdatePlatformWindows();
                ImGui::RenderPlatformWindowsDefault( &context(), &context() );
            }
        }
    }

    bool Editor::frameEnded( [[maybe_unused]] const FrameEvent& evt ) noexcept
    {
        resolveModelSpawns();

        // Hiding the editor can leave a cancelled load to drain after its callback returns.
        if ( auto* explorer = static_cast<ContentExplorerWindow*>( _dockedWindows[to_base( WindowType::ContentExplorer )].get() ) )
        {
            explorer->frameEnded();
        }
        if ( MaterialWindow* materials = materialWindow() )
        {
            materials->preview().frameEnded();
        }

        if ( running() )
        {
            const auto*     preview = static_cast<NodePreviewWindow*>( _dockedWindows[to_base( WindowType::NodePreview )].get() );
            const vec2<U16> size    = preview->previewSize();
            const ImGuiIO&  io      = _imguiContexts[to_base( ImGuiContextType::Editor )]->IO;
            if ( preview->visible() && !io.MouseDown[ImGuiMouseButton_Left] &&
                 size.x > 0 && size.y > 0 && size != _nodePreviewRTHandle._rt->getResolution() )
            {
                _nodePreviewRTHandle._rt->resize( size.x, size.y );
                _materialPreviewTurn = true; // The resized target is empty, so its turn comes next
                NodePreviewWindow::ResizeCamera( *_nodePreviewCamera, to_F32( size.x ) / size.y );
            }
        }

        return true;
    }

    Rect<I32> Editor::scenePreviewRect( const bool globalCoords ) const noexcept
    {
        if ( !isInit() )
        {
            return {};
        }

        const auto* viewWindow = static_cast<SceneViewWindow*>( _dockedWindows[to_base( WindowType::SceneView )].get() );
        return viewWindow->sceneRect( globalCoords );
    }

    GPUVertexBuffer* Editor::getOrCreateIMGUIBuffer( const I64 bufferGUID, const U32 maxVertices, const U32 maxIndices, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        for (auto&[id, buffer] : _imguiBuffers)
        {
            if (id == bufferGUID)
            {
                buffer._vertexBuffer->incQueue();
                buffer._indexBuffer->incQueue();
                return &buffer;
            }
        }

        GPUVertexBuffer& newBuffer = _imguiBuffers.emplace_back(std::make_pair(bufferGUID, GPUVertexBuffer{})).second;

        newBuffer._vertexBuffer = _context.gfx().newGPUBuffer( Config::MAX_FRAMES_IN_FLIGHT + 1u, Util::StringFormat("IMGUI_VB_{}", bufferGUID).c_str() );
        newBuffer._indexBuffer  = _context.gfx().newGPUBuffer( Config::MAX_FRAMES_IN_FLIGHT + 1u, Util::StringFormat("IMGUI_IB_{}", bufferGUID).c_str() );
        newBuffer._handles[0] = newBuffer._vertexBuffer->_handle;
        newBuffer._handles[1] = newBuffer._indexBuffer->_handle;

        GPUBuffer::SetBufferParams vbParams = {};
        vbParams._initialData = { nullptr, 0 };
        vbParams._elementCount = maxVertices;
        vbParams._elementSize = sizeof( ImDrawVert );
        vbParams._updateFrequency = BufferUpdateFrequency::OFTEN;
        vbParams._usageType = BufferUsageType::VERTEX_BUFFER;
        vbParams._bindIdx = 0u;
        memCmdInOut._bufferLocks.push_back( newBuffer._vertexBuffer->setBuffer( vbParams )); //Pos, UV and Colour

        GPUBuffer::SetBufferParams ibParams = {};
        ibParams._initialData = { nullptr, 0 };
        ibParams._elementCount = maxIndices;
        ibParams._elementSize = sizeof(ImDrawIdx);
        ibParams._updateFrequency = BufferUpdateFrequency::OFTEN;
        ibParams._usageType = BufferUsageType::INDEX_BUFFER;

        memCmdInOut._bufferLocks.push_back( newBuffer._indexBuffer->setBuffer( ibParams ));

        return &newBuffer;
    }

    // Needs to be rendered immediately. *IM*GUI. IMGUI::NewFrame invalidates this data
    void Editor::renderDrawList( ImDrawData* pDrawData,
                                 I64 bufferGUID,
                                 const Rect<I32>& targetViewport,
                                 const bool editorPass,
                                 GFX::CommandBuffer& bufferInOut,
                                 GFX::MemoryBarrierCommand& memCmdInOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GUI );

        updateFontTextures( pDrawData );

        // editorPass renders directly to the screen, otherwise we render into the (sRGB) back buffer
        g_imguiTargetIsLinearScreen = editorPass && !GFXDevice::GetDeviceInformation()._screenSRGB;
        g_lastImguiPushConstants = {};
        g_lastImguiPushConstants.data[0]._vec[3].x = 1.f;

        constexpr U32 MaxVertices = (1 << 16);
        constexpr U32 MaxIndices = MaxVertices * 3u;
        static ImDrawVert vertices[MaxVertices];
        static ImDrawIdx indices[MaxIndices];

        DIVIDE_ASSERT( bufferGUID != -1 );

        const I32 fb_width  = targetViewport.sizeX;
        const I32 fb_height = targetViewport.sizeY;

        // Avoid rendering when minimized, scale coordinates for retina displays (screen coordinates != framebuffer coordinates)
        if ( pDrawData->CmdLists.Size == 0  || fb_width <= 0 || fb_height <= 0 )
        {
            return;
        }

        // ref: https://gist.github.com/floooh/10388a0afbe08fce9e617d8aefa7d302
        U32 numVertices = 0, numIndices = 0;
        for ( I32 n = 0; n < pDrawData->CmdLists.Size; ++n )
        {
            const ImDrawList* cl = pDrawData->CmdLists[n];
            const U32 clNumVertices = to_U32(cl->VtxBuffer.size());
            const U32 clNumIndices = to_U32(cl->IdxBuffer.size());

            if ( (numVertices + clNumVertices) > MaxVertices || (numIndices + clNumIndices) > MaxIndices )
            {
                break;
            }

            memcpy( &vertices[numVertices], cl->VtxBuffer.Data, clNumVertices * sizeof( ImDrawVert ) );
            memcpy( &indices[numIndices],   cl->IdxBuffer.Data, clNumIndices  * sizeof( ImDrawIdx )  );

            numVertices += clNumVertices;
            numIndices += clNumIndices;
        }

        GPUVertexBuffer* buffer = getOrCreateIMGUIBuffer( bufferGUID, MaxVertices, MaxIndices, memCmdInOut);
        DIVIDE_ASSERT( buffer != nullptr && pDrawData->TotalIdxCount >= 0 && to_U32(pDrawData->TotalIdxCount) < MaxIndices);

        memCmdInOut._bufferLocks.emplace_back(buffer->_vertexBuffer->updateBuffer( 0u, numVertices, vertices ));
        memCmdInOut._bufferLocks.emplace_back(buffer->_indexBuffer->updateBuffer( 0u, numIndices, indices ));

        if ( editorPass )
        {
            ImVec4 windowBGColour = ImGui::GetStyle().Colors[ImGuiCol_WindowBg];
            if ( !g_imguiTargetIsLinearScreen )
            {
                // ImGui colours are sRGB authored, but clear values get encoded to sRGB by the screen (same as our shader outputs)
                windowBGColour.x = SRGBToLinear( windowBGColour.x );
                windowBGColour.y = SRGBToLinear( windowBGColour.y );
                windowBGColour.z = SRGBToLinear( windowBGColour.z );
            }

            auto beginRenderPassCmd = GFX::EnqueueCommand<GFX::BeginRenderPassCommand>( bufferInOut );
            beginRenderPassCmd->_target = SCREEN_TARGET_ID;
            beginRenderPassCmd->_name = "Render IMGUI [ External ]";
            beginRenderPassCmd->_clearDescriptor[to_base( RTColourAttachmentSlot::SLOT_0 )] = {{windowBGColour.x, windowBGColour.y, windowBGColour.z, 1.f}, true};
            beginRenderPassCmd->_descriptor._drawMask[to_base( RTColourAttachmentSlot::SLOT_0 )] = true;
        }
        else
        {
            auto scopeCmd = GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut );
            scopeCmd->_scopeName = "Render IMGUI [ Internal ]";
            scopeCmd->_scopeId = numVertices;
        }

        GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut)->_pipeline = _editorPipeline;

        static IMGUICallbackData defaultData{
            ._flip = false
        };

        GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut )->_fastData = IMGUICallbackToPushConstants( defaultData, false );
        GFX::EnqueueCommand<GFX::SetViewportCommand>( bufferInOut)->_viewport = targetViewport;

        const F32 scale[] = {
            2.f / pDrawData->DisplaySize.x,
            2.f / pDrawData->DisplaySize.y
        };

        const F32 translate[] = {
            -1.f - pDrawData->DisplayPos.x * scale[0],
             1.f + pDrawData->DisplayPos.y * scale[1]
        };
        
        CameraSnapshot& snapshot = GFX::EnqueueCommand<GFX::SetCameraCommand>( bufferInOut)->_cameraSnapshot;
        snapshot = _render2DSnapshot;

        mat4<F32>& projection = snapshot._projectionMatrix;
        projection.m[0][0] = scale[0];
        projection.m[1][1] = -scale[1];
        projection.m[2][2] = -1.f;
        projection.m[3][0] = translate[0];
        projection.m[3][1] = translate[1];

        const ImVec2 clip_off = pDrawData->DisplayPos;         // (0,0) unless using multi-viewports
        const ImVec2 clip_scale = pDrawData->FramebufferScale; // (1,1) unless using retina display which are often (2,2)

        ImTextureID crtImguiTexID = 0u;

        U32 baseVertex = 0u;
        U32 indexOffset = 0u;

        GFX::DrawCommand* drawCommand = nullptr;
        Rect<I32> prevClipRect{-1};

        bool newCommand = true;
        bool opaquePreview = false;
        for ( I32 n = 0; n < pDrawData->CmdLists.Size; ++n )
        {
            const ImDrawList* cmd_list = pDrawData->CmdLists[n];
            for ( const ImDrawCmd& pcmd : cmd_list->CmdBuffer )
            {
                if ( pcmd.UserCallback )
                {
                    auto* data = static_cast<IMGUICallbackData*>(pcmd.UserCallbackData);
                    // Only untinted, opaque 2D previews with final UVs and mip zero use this pipeline.
                    if ( opaquePreview != data->_opaquePreview )
                    {
                        opaquePreview = data->_opaquePreview;
                        GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut )->_pipeline = opaquePreview ? _previewPipeline : _editorPipeline;
                    }
                    data->_cmdBuffer = &bufferInOut;
                    pcmd.UserCallback( cmd_list, &pcmd );
                    newCommand = true;
                }
                else
                {
                    ImVec2 clip_min( (pcmd.ClipRect.x - clip_off.x)* clip_scale.x, (pcmd.ClipRect.y - clip_off.y)* clip_scale.y );
                    ImVec2 clip_max( (pcmd.ClipRect.z - clip_off.x)* clip_scale.x, (pcmd.ClipRect.w - clip_off.y)* clip_scale.y );

                    // Clamp to viewport as vkCmdSetScissor() won't accept values that are off bounds
                    if (clip_min.x < 0.f) { clip_min.x = 0.f; }
                    if (clip_min.y < 0.f) { clip_min.y = 0.f; }
                    if (clip_max.x > fb_width) { clip_max.x = to_F32(fb_width); }
                    if (clip_max.y > fb_height) { clip_max.y = to_F32(fb_height); }
                    if (clip_max.x <= clip_min.x || clip_max.y <= clip_min.y)
                    {
                        continue;
                    }

                    Rect<I32> clipRect;
                    clipRect.sizeX = to_I32( clip_max.x - clip_min.x );
                    clipRect.sizeY = to_I32( clip_max.y - clip_min.y );
                    clipRect.offsetX = to_I32( clip_min.x );
                    clipRect.offsetY = to_I32( fb_height - clip_max.y );

                    if ( prevClipRect != clipRect )
                    {
                        prevClipRect = clipRect;
                        GFX::EnqueueCommand<GFX::SetScissorCommand>( bufferInOut )->_rect = clipRect;
                        newCommand = true;
                    }
                    else
                    {
                        NOP();
                    }

                    ImTextureID imguiTexID = pcmd.GetTexID();

                    if ( imguiTexID != crtImguiTexID )
                    {
                        const Handle<Texture> tex = from_TexID( imguiTexID );
                        const Texture* texPtr = tex != INVALID_HANDLE<Texture> ? Get( tex ) : nullptr;
                        const bool isLayered = texPtr != nullptr && IsLayeredTexture( texPtr->descriptor()._texType );

                        auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );

                        {
                            DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT );
                            SetImGuiTexture( binding._data, tex, _editorSampler );
                        }
                        {
                            DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_1, ShaderStageVisibility::FRAGMENT );
                            if ( isLayered )
                            {
                                Set(binding._data, IsCubeTexture( texPtr->descriptor()._texType ) ? texPtr->getView( TextureType::TEXTURE_2D_ARRAY ) : texPtr->getView(), _editorSampler);
                            }
                            else
                            {
                                Set(binding._data, Texture::DefaultTexture2DArray(), Texture::DefaultSampler());
                            }
                        }
                        crtImguiTexID = imguiTexID;
                        newCommand = true;

                        const F32 linearise = ImguiTextureNeedsLinearisation( tex ) ? 1.f : 0.f;
                        if ( g_lastImguiPushConstants.data[0]._vec[3].x != linearise )
                        {
                            g_lastImguiPushConstants.data[0]._vec[3].x = linearise;
                            GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut )->_fastData = g_lastImguiPushConstants;
                        }
                    }

                    if ( newCommand )
                    {
                        drawCommand = GFX::EnqueueCommand<GFX::DrawCommand>( bufferInOut );
                        newCommand = false;
                    }

                    auto drawCmd = &drawCommand->_drawCommands.emplace_back();

                    drawCmd->_sourceBuffers = buffer->_handles.data();
                    drawCmd->_sourceBuffersCount = to_U32(buffer->_handles.size());
                    drawCmd->_cmd.indexCount = pcmd.ElemCount;
                    drawCmd->_cmd.firstIndex = indexOffset + pcmd.IdxOffset;
                    drawCmd->_cmd.baseVertex = baseVertex + pcmd.VtxOffset;
                }
            }

            indexOffset += cmd_list->IdxBuffer.size();
            baseVertex += cmd_list->VtxBuffer.size();
        }

        if ( editorPass )
        {
            GFX::EnqueueCommand<GFX::EndRenderPassCommand>( bufferInOut );
        }
        else
        {
            GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
        }
    }

    SceneGraphNode* Editor::previewMeshNode() const noexcept
    {
        const auto* explorer = static_cast<ContentExplorerWindow*>( _dockedWindows[to_base( WindowType::ContentExplorer )].get() );
        return explorer != nullptr ? explorer->previewMeshNode() : nullptr;
    }

    Handle<Texture> Editor::previewTexture() const noexcept
    {
        const auto* explorer = static_cast<ContentExplorerWindow*>( _dockedWindows[to_base( WindowType::ContentExplorer )].get() );
        return explorer != nullptr ? explorer->previewTexture() : INVALID_HANDLE<Texture>;
    }

    void Editor::selectionChangeCallback( const PlayerIndex idx, const std::span<SceneGraphNode* const> nodes )
    {
        if ( idx != 0 )
        {
            return;
        }

        Attorney::GizmoEditor::updateSelections( _gizmo.get(), nodes );
        if ( nodes.empty() )
        {
            if ( previewMeshNode() == nullptr )
            {
                _previewNodeGUID = -1;
            }
            return;
        }
        if ( auto* explorer = static_cast<ContentExplorerWindow*>( _dockedWindows[to_base( WindowType::ContentExplorer )].get() ) )
        {
            explorer->clearPreview();
        }
        _previewNodeGUID = -1;
        for ( SceneGraphNode* node : nodes )
        {
            if ( node != nullptr && IsNodePreviewSupported( node->getNode().type() ) )
            {
                _previewNodeGUID = node->getGUID();
            }
        }
    }

    bool Editor::usesEditorCamera() const noexcept
    {
        return inEditMode() && stepQueue() == 0u;
    }

    bool Editor::beginCameraDrag( const Input::MouseButtonEvent& button )
    {
        using Drag = EditorCameraControl::Drag;

        if ( _cameraControl.drag() != Drag::NONE )
        {
            return true;
        }
        if ( !inEditMode() || stepQueue() > 0u || !_windowFocusState._hoveredScenePreview )
        {
            return false;
        }

        const Drag drag = CameraDragForButton( button.button(), _cameraControl.altHeld() );
        Scene* activeScene = _context.kernel().projectManager()->activeProject()->getActiveScene();
        const PlayerIndex player = activeScene->input()->getPlayerIndexForDevice( button._deviceType, button._deviceIndex );
        if ( drag == Drag::NONE || activeScene->physicsToolsOwnMouse( player ) || !activeScene->lockCameraToPlayerMouse( player, true ) )
        {
            return false;
        }

        if ( SetFocus( _windowFocusState ) )
        {
            updateEditorFocus();
        }
        _context.gui().releaseEditBoxFocus(); // CEGUI does not see this click, and the drag needs the keys
        _frameSceneSeconds = 0.f;
        _cameraControl.drag( drag );
        return true;
    }

    bool Editor::endCameraDrag( const Input::MouseButtonEvent& button )
    {
        using Drag = EditorCameraControl::Drag;

        const Drag drag = _cameraControl.drag();
        if ( drag == Drag::NONE || CameraDragForButton( button.button(), drag == Drag::ORBIT ) != drag )
        {
            return false;
        }
        stopCameraDrag();
        return true;
    }

    void Editor::stopCameraDrag()
    {
        if ( _cameraControl.drag() != EditorCameraControl::Drag::NONE )
        {
            _cameraControl.drag( EditorCameraControl::Drag::NONE );
            _context.kernel().projectManager()->activeProject()->getActiveScene()->unlockAllCameraLook( Scene::CameraUnlockCursor::RESTORE_LOOK_START );
        }
    }

    bool Editor::onCameraWheel( const Input::MouseMoveEvent& wheel )
    {
        if ( !inEditMode() || stepQueue() > 0u || !( _windowFocusState._hoveredScenePreview || _cameraControl.drag() != EditorCameraControl::Drag::NONE ) )
        {
            return false;
        }

        const Scene* activeScene = _context.kernel().projectManager()->activeProject()->getActiveScene();
        if ( activeScene->physicsToolsOwnMouse( activeScene->input()->getPlayerIndexForDevice( wheel._deviceType, wheel._deviceIndex ) ) )
        {
            return false;
        }

        _frameSceneSeconds = 0.f;
        _cameraControl.onWheel( *_editorCamera, wheel.state().Wheel.yTicks );
        return true;
    }

    bool Editor::onSceneViewKey( const Input::KeyEvent& key, const bool flyKey )
    {
        if ( !inEditMode() || stepQueue() > 0u )
        {
            return false;
        }
        if ( _cameraControl.drag() == EditorCameraControl::Drag::LOOK )
        {
            return flyKey;
        }
        if ( !key._isRepeat && onMenuKey( key ) )
        {
            return true;
        }
        if ( !usesEditorCamera() || _context.gui().isEditBoxFocused() )
        {
            return false;
        }
        if ( !key._isRepeat && onToolKey( key ) )
        {
            return true;
        }

        if ( _keyRouting.mayAct( to_U8( key._key ), key._isRepeat ) )
        {
            switch ( key._key )
            {
                case Input::KeyCode::KC_ADD:      _cameraControl.adjustSpeed( *_editorCamera, 1 ); return true;
                case Input::KeyCode::KC_SUBTRACT: _cameraControl.adjustSpeed( *_editorCamera, -1 ); return true;
                default: break;
            }
        }
        // The scene would move the camera with these
        return flyKey && ( key._modMask & COMMAND_MODIFIERS ) == 0u;
    }

    bool Editor::dialogOpen() const noexcept
    {
        return _showOptionsWindow || !_imguiContexts[to_base( ImGuiContextType::Editor )]->OpenPopupStack.empty();
    }

    bool Editor::onMenuKey( const Input::KeyEvent& key )
    {
        const MenuBar::Command command = MenuCommandForKey( key );
        if ( command == MenuBar::Command::NONE || dialogOpen() )
        {
            return false;
        }
        _menuBar->queuedCommand( command );
        // The dialog it opens needs the keyboard
        if ( Focused( _windowFocusState ) )
        {
            _windowFocusState._focusedScenePreview = false;
            updateEditorFocus();
            _context.gui().releaseEditBoxFocus();
        }
        return true;
    }

    bool Editor::onToolKey( const Input::KeyEvent& key )
    {
        if ( ( key._modMask & COMMAND_MODIFIERS ) != 0u || dialogOpen() )
        {
            return false;
        }

        if ( key._key == Input::KeyCode::KC_F )
        {
            frameSelection();
            return true;
        }
        if ( key._key == Input::KeyCode::KC_ESCAPE )
        {
            // A drag of the gizmo or of a field still works on the selection
            const ImGuiContext& imgui = *_imguiContexts[to_base( ImGuiContextType::Editor )];
            if ( _gizmo->isUsing() || ( imgui.ActiveId != 0u && imgui.IO.MouseDown[ImGuiMouseButton_Left] ) )
            {
                return false;
            }
            ProjectManager* projectManager = _context.kernel().projectManager().get();
            if ( projectManager->activeProject()->getActiveScene()->getCurrentSelection()._selectionCount == 0u )
            {
                return false;
            }
            const bool cleared = projectManager->resetSelection( 0, false ); // Locked nodes stay selected
            DIVIDE_UNUSED( cleared );
            return true;
        }

        const auto tool = eastl::find( std::cbegin( TOOL_KEYS ), std::cend( TOOL_KEYS ), key._key );
        if ( tool == std::cend( TOOL_KEYS ) )
        {
            return false;
        }
        if ( !_gizmo->isUsing() )
        {
            static_cast<SceneViewWindow*>( _dockedWindows[to_base( WindowType::SceneView )].get() )->selectTool( to_I32( std::distance( std::cbegin( TOOL_KEYS ), tool ) ) - 1 );
        }
        return true;
    }

    void Editor::updateEditorCamera( const F32 deltaSeconds )
    {
        const Scene* activeScene = _context.kernel().projectManager()->activeProject()->getActiveScene();
        if ( _cameraControl.drag() != EditorCameraControl::Drag::NONE && ( !usesEditorCamera() || !activeScene->cameraLookLock().anyLocked() ) )
        {
            stopCameraDrag();
        }

        if ( _frameSceneSeconds > 0.f && activeScene->loadComplete() )
        {
            _frameSceneSeconds -= deltaSeconds;
            const CameraSnapshot& defaults = Camera::GetUtilityCamera( Camera::UtilityCamera::DEFAULT )->snapshot();
            const Camera* playerCam = Attorney::ProjectManagerEditor::playerCamera( _context.kernel().projectManager().get(), 0, true );
            _editorCamera->setProjection( defaults._aspectRatio,
                                          Angle::DEGREES_F{ Config::EditorCamera::VERTICAL_FOV_DEGREES },
                                          playerCam != nullptr ? playerCam->snapshot()._zPlanes : defaults._zPlanes );
            frameScene();
        }

        _cameraControl.update( *_editorCamera, deltaSeconds );
    }

    void Editor::frameSelection()
    {
        const Scene* activeScene = _context.kernel().projectManager()->activeProject()->getActiveScene();
        const Selections& selections = activeScene->getCurrentSelection();

        std::optional<BoundingSphere> bounds;
        for ( U8 i = 0u; i < selections._selectionCount; ++i )
        {
            const SceneGraphNode* node = activeScene->sceneGraph()->findNode( selections._selections[i] );
            if ( node == nullptr || node->parent() == nullptr )
            {
                continue;
            }
            const BoundingSphere nodeBounds = SceneGraph::GetBounds( node );
            if ( bounds )
            {
                bounds->add( nodeBounds );
            }
            else
            {
                bounds = nodeBounds;
            }
        }

        if ( bounds )
        {
            _frameSceneSeconds = 0.f;
            _cameraControl.frame( *_editorCamera, *bounds );
        }
        else
        {
            frameScene();
        }
    }

    void Editor::frameScene()
    {
        _cameraControl.frameFromHome( *_editorCamera, SceneBounds( *_context.kernel().projectManager()->activeProject()->getActiveScene()->sceneGraph() ) );
    }

    bool Editor::readyForHistory()
    {
        MaterialWindow* materials = materialWindow();
        return materials == nullptr || materials->readyForHistory();
    }

    bool Editor::Undo()
    {
        if ( !readyForHistory() )
        {
            return false;
        }

        if ( _undoManager->Undo() )
        {
            if ( _undoManager->lastActionEditsScene() )
            {
                unsavedSceneChanges( true );
            }
            showStatusMessage(
                Util::StringFormat( LOCALE_TEXT( "EDITOR_STATUS_UNDO" ), _undoManager->lasActionName().c_str() ),
                Time::SecondsToMilliseconds<F32>( 2.0f ),
                false );
            return true;
        }

        showStatusMessage( _undoManager->UndoStackSize() == 0u ? LOCALE_TEXT( "EDITOR_STATUS_NOTHING_TO_UNDO" ) : LOCALE_TEXT( "EDITOR_STATUS_CANNOT_UNDO_NOW" ), Time::SecondsToMilliseconds<F32>( 2.0f ), true );
        return false;
    }

    bool Editor::Redo()
    {
        if ( !readyForHistory() )
        {
            return false;
        }

        if ( _undoManager->Redo() )
        {
            if ( _undoManager->lastActionEditsScene() )
            {
                unsavedSceneChanges( true );
            }
            showStatusMessage(
                Util::StringFormat( LOCALE_TEXT( "EDITOR_STATUS_REDO" ), _undoManager->lasActionName().c_str() ),
                Time::SecondsToMilliseconds<F32>( 2.0f ),
                false );
            return true;
        }

        showStatusMessage( _undoManager->RedoStackSize() == 0u ? LOCALE_TEXT( "EDITOR_STATUS_NOTHING_TO_REDO" ) : LOCALE_TEXT( "EDITOR_STATUS_CANNOT_REDO_NOW" ), Time::SecondsToMilliseconds<F32>( 2.0f ), true );
        return false;
    }

    void Editor::trackKey( const Input::KeyEvent& key ) noexcept
    {
        _cameraControl.onKey( key._key, key._state == Input::InputState::PRESSED );
    }

    bool Editor::routeKeyWhileClosed( const Input::KeyEvent& key ) noexcept
    {
        return _keyRouting.routeWhileClosed( to_U8( key._key ), key._state == Input::InputState::PRESSED );
    }

    void Editor::releaseUIKey( const Input::KeyCode key )
    {
        for ( ImGuiContext* ctx : _imguiContexts )
        {
            AddImGuiKeyEvent( ctx->IO, key, false, _keyRouting );
        }
    }

    bool Editor::onLockedOutKey( Input::KeyEvent& argInOut )
    {
        // ImGui saw the press before the lock started
        if ( argInOut._state == Input::InputState::RELEASED && _keyRouting.forwardedPress( to_U8( argInOut._key ) ) )
        {
            releaseUIKey( argInOut._key );
        }
        return routeKeyWhileClosed( argInOut );
    }

    /// Key pressed: return true if input was consumed
    bool Editor::onKeyInternal( Input::KeyEvent& argInOut )
    {
        const bool isPressed = argInOut._state == Input::InputState::PRESSED;
        const U8 keyIndex = to_U8( argInOut._key );
        const auto routeKey = [&](const bool consume)
        {
            return _keyRouting.route(keyIndex, isPressed, consume);
        };
        const bool flyKey = EditorCameraControl::IsFlyKey( argInOut._key );
        // While playing, editing is off, so the game keeps Ctrl+Z and Ctrl+Y
        const auto applyHistoryShortcut = [&]()
        {
            if ( !_keyRouting.mayAct( keyIndex, argInOut._isRepeat ) )
            {
                return false;
            }
            switch ( EditorShortcuts::HistoryShortcut( argInOut._key, argInOut._modMask, isPressed, simulationPaused() && !modalDialogOpen() ) )
            {
                case EditorShortcuts::HistoryAction::UNDO: return Undo();
                case EditorShortcuts::HistoryAction::REDO: return Redo();
                case EditorShortcuts::HistoryAction::NONE: break;
            }
            return false;
        };
        if ( !hasFocus() )
        {
            // Undo and redo follow the editor while it edits, even when the scene view has keyboard focus
            if ( applyHistoryShortcut() )
            {
                return routeKey(true);
            }
            if (!isPressed && _keyRouting.forwardedPress(keyIndex))
            {
                releaseUIKey( argInOut._key );
            }
            return routeKey(isPressed && onSceneViewKey(argInOut, flyKey));
        }
        // While playing, keys reach the editor's UI only when it has focus (the game viewport is not focused),
        // so menu-bar and dialog controls stay keyboard accessible without the gizmo or undo stealing game keys.
        const bool editing = simulationPaused();

        if ( !isPressed )
        {
            _gizmo->onKeyUp( argInOut, _keyRouting );
        }
        else if ( editing )
        {
            _gizmo->onKeyDown( argInOut, _keyRouting );
        }

        ImGuiIO& io = _imguiContexts[to_base(ImGuiContextType::Editor)]->IO;
        bool ret = applyHistoryShortcut();
        if ( !ret && isPressed && !argInOut._isRepeat && editing )
        {
            ret = onMenuKey( argInOut ) || ( !io.WantTextInput && onToolKey( argInOut ) );
        }

        AddImGuiKeyEvent( io, argInOut._key, isPressed, _keyRouting );
        io.SetKeyEventNativeData( DivideKeyToImGuiKey( argInOut._key ), argInOut._sdlKey, argInOut._sdlScancode, argInOut._sdlScancode);
        if ( isPressed )
        {
            _keyRouting.markForwarded( keyIndex );
        }

        if ( !editing )
        {
            // The game still gets its keys unless a shortcut matched, or the UI is being typed into or keyboard-navigated, or a dialog is open
            return routeKey(ret || (wantsKeyboard() && (io.WantTextInput || io.NavVisible || _showOptionsWindow)));
        }
        return routeKey(wantsKeyboard() || ret);
    }

    void Editor::updateFocusState( const ImVec2 mousePos )
    {
        const SceneViewWindow* sceneView = static_cast<SceneViewWindow*>(_dockedWindows[to_base( WindowType::SceneView )].get());
        _windowFocusState._hoveredScenePreview = sceneView->hovered() && HasArea( sceneView->sceneRect( true ) ) &&
                                                 sceneView->sceneRect( true ).contains( mousePos.x, mousePos.y );

        _windowFocusState._globalMousePos = mousePos;

        const Rect<I32> previewRect = scenePreviewRect( true );
        if ( HasArea( previewRect ) )
        {
            const ImVec2 gizmoSize            = _imguiContexts[to_base( ImGuiContextType::Gizmo )]->IO.DisplaySize;
            const float2 scaledMousePos       = COORD_REMAP( float2( mousePos.x, mousePos.y ),
                                                             Rect<F32>( previewRect ),
                                                             Rect<F32>( 0.f, 0.f, gizmoSize.x, gizmoSize.y ) );
            _windowFocusState._scaledMousePos = ImVec2( scaledMousePos.x, scaledMousePos.y );
        }
    }

    void Editor::sendMousePosition( const ImVec2 mousePos, const bool sendToGizmo )
    {
        updateFocusState( mousePos );

        { // Update Editor State
            ImGuiContext* ctx = _imguiContexts[to_base( ImGuiContextType::Editor )];
            if ( !ctx->IO.WantSetMousePos )
            {
                ctx->IO.AddMousePosEvent( _windowFocusState._globalMousePos.x,
                                          _windowFocusState._globalMousePos.y );
            }
        }
        if ( sendToGizmo )
        {
            ImGuiContext* ctx = _imguiContexts[to_base( ImGuiContextType::Gizmo )];
            if ( !ctx->IO.WantSetMousePos )
            {
                ctx->IO.AddMousePosEvent( _windowFocusState._scaledMousePos.x,
                                          _windowFocusState._scaledMousePos.y );
            }
        }
    }

    void Editor::restoreMousePosition()
    {
        if ( ImGui::IsMousePosValid( &_imguiContexts[to_base( ImGuiContextType::Editor )]->IO.MousePos ) )
        {
            return;
        }

        float2 mousePos{};
        WindowManager::GetMouseState( mousePos, true );
        sendMousePosition( ImVec2( mousePos.x, mousePos.y ) );
    }

    void Editor::remapAbsolutePosition(Input::MouseEvent& eventInOut) const noexcept
    {
        int2 absPositionIn = { eventInOut.state().X.abs, eventInOut.state().Y.abs };

        const Rect<I32> renderingViewport = running() && !hasFocus() ? scenePreviewRect( false ) : _mainWindow->renderingViewport();
        if ( !HasArea( renderingViewport ) )
        {
            return;
        }
        CLAMP_IN_RECT( absPositionIn.x, absPositionIn.y, renderingViewport );
        const vec2<U16> resolution = _context.gfx().renderingResolution();
        absPositionIn = COORD_REMAP(absPositionIn, renderingViewport, { 0, 0, to_I32(resolution.width), to_I32(resolution.height) });

        Input::Attorney::MouseEventConsumer::setAbsolutePosition(eventInOut, absPositionIn);
        eventInOut._simulationPaused = simulationPaused();
    }

    bool Editor::onMouseMoved(Input::MouseMoveEvent& argInOut)
    {
        if (!InputAggregatorInterface::onMouseMoved(argInOut))
        {
            if (_mouseCaptured)
            {
                WindowManager::SetCaptureMouse(false);
                _mouseCaptured = false;
            }

            remapAbsolutePosition(argInOut);
            return false;
        }

        if (!argInOut._wheelEvent && _mouseCaptured)
        {
            WindowManager::SetCaptureMouse(ImGui::IsAnyMouseDown());
        }

        return true;
    }

    bool Editor::onMouseButton(Input::MouseButtonEvent& argInOut)
    {
        if (!InputAggregatorInterface::onMouseButton(argInOut))
        {
            remapAbsolutePosition(argInOut);
            return false;
        }

        return true;
    }

    void Editor::onLockedOutMouseMoved(Input::MouseMoveEvent& argInOut)
    {
        remapAbsolutePosition(argInOut);
    }

    void Editor::onLockedOutMouseButton(Input::MouseButtonEvent& argInOut)
    {
        remapAbsolutePosition(argInOut);

        // ImGui saw the press before the lock started; without the release it drops the next press as a duplicate.
        if ( argInOut.pressedState() != Input::InputState::RELEASED )
        {
            return;
        }

        for ( ImGuiContext* ctx : _imguiContexts )
        {
            SendMouseButton( *ctx, argInOut.button(), false );
        }
    }

    bool PreviewMouseRouting::route( const Input::MouseButton button,
                                     const bool pressed,
                                     const bool overPreview,
                                     const bool locked,
                                     const U32 deviceIndex ) noexcept
    {
        const U8 bit = Bit( button );
        if ( bit == 0u )
        {
            return false;
        }

        if ( pressed )
        {
            DeviceState* entry = findDevice( deviceIndex );
            if ( entry != nullptr )
            {
                entry->_cancelled &= ~bit;
            }
            const bool deviceOwnsAny = entry != nullptr && entry->_owned != 0u;
            if ( overPreview || deviceOwnsAny )
            {
                if ( entry == nullptr )
                {
                    entry = allocateDevice( deviceIndex );
                }
                if ( entry == nullptr )
                {
                    return false;
                }
                if ( locked || !overPreview )
                {
                    entry->_cancelled |= bit;
                }
                else
                {
                    entry->_owned |= bit;
                }
            }
            return entry != nullptr && ( ( entry->_owned | entry->_cancelled ) & bit ) != 0u;
        }

        DeviceState* entry = findDevice( deviceIndex );
        if ( entry == nullptr )
        {
            return false;
        }
        const bool isolated = ( ( entry->_owned | entry->_cancelled ) & bit ) != 0u;
        entry->_owned     &= ~bit;
        entry->_cancelled &= ~bit;
        if ( entry->_owned == 0u && entry->_cancelled == 0u )
        {
            entry->_active = false;
        }
        return isolated;
    }

    bool PreviewMouseRouting::owns( const Input::MouseButton button, const U32 deviceIndex ) const noexcept
    {
        const DeviceState* entry = findDevice( deviceIndex );
        return entry != nullptr && ( entry->_owned & Bit( button ) ) != 0u;
    }

    bool PreviewMouseRouting::ownsAnyDevice( const Input::MouseButton button ) const noexcept
    {
        const U8 bit = Bit( button );
        for ( const DeviceState& entry : _devices )
        {
            if ( entry._active && ( entry._owned & bit ) != 0u )
            {
                return true;
            }
        }
        return false;
    }

    bool PreviewMouseRouting::ownsMotion( const U32 deviceIndex ) const noexcept
    {
        const DeviceState* const entry = findDevice( deviceIndex );
        return entry != nullptr && entry->_owned != 0u;
    }

    bool PreviewMouseRouting::anyOwned() const noexcept
    {
        for ( const DeviceState& entry : _devices )
        {
            if ( entry._active && entry._owned != 0u )
            {
                return true;
            }
        }
        return false;
    }

    void PreviewMouseRouting::cancel() noexcept
    {
        for ( DeviceState& entry : _devices )
        {
            if ( entry._active )
            {
                entry._cancelled |= std::exchange( entry._owned, U8{ 0u } );
            }
        }
    }

    PreviewMouseRouting::DeviceState* PreviewMouseRouting::findDevice( const U32 deviceIndex ) noexcept
    {
        for ( DeviceState& entry : _devices )
        {
            if ( entry._active && entry._deviceIndex == deviceIndex )
            {
                return &entry;
            }
        }
        return nullptr;
    }

    const PreviewMouseRouting::DeviceState* PreviewMouseRouting::findDevice( const U32 deviceIndex ) const noexcept
    {
        for ( const DeviceState& entry : _devices )
        {
            if ( entry._active && entry._deviceIndex == deviceIndex )
            {
                return &entry;
            }
        }
        return nullptr;
    }

    PreviewMouseRouting::DeviceState* PreviewMouseRouting::allocateDevice( const U32 deviceIndex ) noexcept
    {
        for ( DeviceState& entry : _devices )
        {
            if ( !entry._active )
            {
                entry._deviceIndex = deviceIndex;
                entry._owned       = 0u;
                entry._cancelled   = 0u;
                entry._active      = true;
                return &entry;
            }
        }
        return nullptr;
    }

    bool Editor::routeIsolatedMouseButton( const Input::MouseButtonEvent& event, const bool locked )
    {
        const bool   pressed     = event.pressedState() == Input::InputState::PRESSED;
        const ImVec2 position    = pressed && processInput() ? MouseEventPosition( event ) : ImVec2{};
        const bool   overPreview = pressed && processInput() &&
                                   _cameraControl.drag() == EditorCameraControl::Drag::NONE &&
                                   isOverNodePreview( position, event._sourceWindow );
        const bool   owned       = _previewMouse.owns( event.button(), event._deviceIndex );
        if ( !_previewMouse.route( event.button(), pressed, overPreview, locked, event._deviceIndex ) )
        {
            return false;
        }
        // ImGui shares a button state across input devices.
        const bool sendButton = pressed ? _previewMouse.owns( event.button(), event._deviceIndex )
                                        : owned && !_previewMouse.ownsAnyDevice( event.button() );
        if ( sendButton )
        {
            ImGuiContext& ctx = *_imguiContexts[to_base( ImGuiContextType::Editor )];
            if ( pressed )
            {
                _windowFocusState._hoveredScenePreview = false;
                if ( SetFocus( _windowFocusState ) )
                {
                    updateEditorFocus();
                }
                _context.gui().releaseEditBoxFocus();
                ctx.IO.AddMousePosEvent( position.x, position.y );
            }
            SendMouseButton( ctx, event.button(), pressed );
        }
        return true;
    }

    bool Editor::isOverNodePreview( const ImVec2 globalMousePos, const DisplayWindow* source ) const
    {
        if ( !running() || !isInit() )
        {
            return false;
        }

        ScopedImGuiContext ctx( _imguiContexts[to_base( ImGuiContextType::Editor )] );
        const auto& preview = _dockedWindows[to_base( WindowType::NodePreview )];
        return DockedWindow::HitTest( preview->descriptor().name.c_str(), globalMousePos, source );
    }

    bool Editor::sceneGestureActive( const Input::MouseMoveEvent& event ) const
    {
        if ( _gizmo->isUsing() )
        {
            return true;
        }
        const Scene* activeScene = activeSceneOrNull();
        return activeScene != nullptr &&
               activeScene->physicsGrabActive( activeScene->input()->getPlayerIndexForDevice( event._deviceType, event._deviceIndex ) );
    }

    void Editor::onWindowFocusLost()
    {
        // A panel dragged out of the main window gets its own window, which takes the focus mid-drag
        if ( !WindowManager::HasKeyboardFocus() )
        {
            releaseIsolatedMouseButtons();
        }
    }

    void Editor::releaseIsolatedMouseButtons()
    {
        if ( !_previewMouse.anyOwned() )
        {
            return;
        }

        for ( size_t i = 0; i < EDITOR_BUTTONS.size(); ++i )
        {
            if ( _previewMouse.ownsAnyDevice( EDITOR_BUTTONS[i] ) )
            {
                _imguiContexts[to_base( ImGuiContextType::Editor )]->IO.AddMouseButtonEvent( to_I32( i ), false );
            }
        }
        _previewMouse.cancel();
    }

    bool Editor::onMouseMovedInternal( Input::MouseMoveEvent& argInOut)
    {
        bool previewWheel = false;
        if ( argInOut._wheelEvent && _cameraControl.drag() == EditorCameraControl::Drag::NONE )
        {
            previewWheel = _previewMouse.ownsMotion( argInOut._deviceIndex );
            if ( !previewWheel && running() && !WindowManager::IsRelativeMouseMode( _mainWindow ) )
            {
                float2 posGlobal{};
                WindowManager::GetMouseState( posGlobal, true );
                previewWheel = isOverNodePreview( { posGlobal.x, posGlobal.y }, argInOut._sourceWindow ) && !sceneGestureActive( argInOut );
            }
        }

        if ( argInOut._wheelEvent && !previewWheel && onCameraWheel( argInOut ) )
        {
            return true;
        }

        if ( !argInOut._wheelEvent )
        {
            if ( _cameraControl.drag() != EditorCameraControl::Drag::NONE )
            {
                _cameraControl.onMouseMoved( *_editorCamera, argInOut.state().X.rel, argInOut.state().Y.rel, to_F32( scenePreviewRect( false ).w ) );
                return true;
            }

            if ( WindowManager::IsRelativeMouseMode(_mainWindow) )
            {
                return false;
            }

            ImVec2 tempCoords{};

            _mouseCaptured = false;
            for ( const ImGuiContext* ctx : _imguiContexts )
            {
                if ( ctx->IO.WantSetMousePos )
                {
                    // Only one override at a time per context
                    DIVIDE_ASSERT( !_mouseCaptured);

                    _mouseCaptured = true;
                    tempCoords = ctx->IO.MousePos;
                    WindowManager::SetGlobalCursorPosition( to_I32( tempCoords.x ),
                                                            to_I32( tempCoords.y ) );
                    break;
                }
            }
            if ( !_mouseCaptured)
            {
                tempCoords = MouseEventPosition( argInOut );
            }

            const bool previewActive = _previewMouse.ownsMotion( argInOut._deviceIndex ) ||
                                       ( isOverNodePreview( tempCoords, argInOut._sourceWindow ) && !sceneGestureActive( argInOut ) );
            sendMousePosition( tempCoords, !previewActive );

            if ( previewActive )
            {
                if ( _previewMouse.owns( Input::MouseButton::MB_Right, argInOut._deviceIndex ) && _nodePreviewHasNode && _nodePreviewCamera != nullptr )
                {
                    NodePreviewWindow::OrbitCamera( *_nodePreviewCamera,
                                                    argInOut.state().X.rel,
                                                    argInOut.state().Y.rel );
                }
                return true;
            }
        }
        else
        {
            restoreMousePosition();

            const I32 HTicks = argInOut.state().Wheel.xTicks;
            const I32 VTicks = argInOut.state().Wheel.yTicks;

            if ( previewWheel )
            {
                ImGuiContext* ctx = _imguiContexts[to_base( ImGuiContextType::Editor )];
                ctx->IO.AddMouseWheelEvent( to_F32( HTicks ), to_F32( VTicks ) );
                if ( _nodePreviewHasNode && _nodePreviewCamera != nullptr )
                {
                    NodePreviewWindow::ZoomCamera( *_nodePreviewCamera, VTicks );
                }
                return true;
            }

            for ( ImGuiContext* ctx : _imguiContexts )
            {
                if (HTicks != 0)
                {
                    ctx->IO.AddMouseWheelEvent( ctx->IO.MouseWheelH + HTicks, ctx->IO.MouseWheel );
                }
                if (VTicks != 0)
                {
                    ctx->IO.AddMouseWheelEvent( ctx->IO.MouseWheelH, ctx->IO.MouseWheel + VTicks );
                }
            }
        }

        if (_gizmo->needsMouse())
        {
            return true;
        }

        return wantsMouse();
    }

    bool Editor::onMouseButtonInternal( Input::MouseButtonEvent& argInOut)
    {
        const bool isPressed = argInOut.pressedState() == Input::InputState::PRESSED;
        const U32 button = toBit( to_U32( argInOut.button() ) );
        const bool cameraDrag = isPressed ? beginCameraDrag( argInOut )
                                          : ( endCameraDrag( argInOut ) || ( _cameraDragButtons & button ) != 0u );
        _cameraDragButtons = isPressed && cameraDrag ? ( _cameraDragButtons | button )
                                                     : ( _cameraDragButtons & ~button );
        if ( cameraDrag )
        {
            return true;
        }

        const auto forwardToUI = [this, &argInOut, isPressed]()
        {
            for ( ImGuiContext* ctx : _imguiContexts )
            {
                SendMouseButton( *ctx, argInOut.button(), isPressed );
            }
        };

        if ( WindowManager::IsRelativeMouseMode(_mainWindow) )
        {
            // The scene owns the mouse now, but the UI and the gizmo may have seen the press
            if ( !isPressed )
            {
                forwardToUI();
                const bool dragFinished = _gizmo->onMouseButtonReleased( argInOut );
                DIVIDE_UNUSED( dragFinished );
            }
            return false;
        }

        restoreMousePosition();

        if ( !isPressed )
        {
            if (SetFocus(_windowFocusState))
            {
                updateEditorFocus();
            }

            // CEGUI does not see clicks on the editor's windows
            if ( !_windowFocusState._focusedScenePreview )
            {
                _context.gui().releaseEditBoxFocus();
            }
        }

        forwardToUI();

        if (isPressed )
        {
            if ( !hasFocus() &&  _gizmo->onMouseButtonPressed(argInOut) )
            {
                return true;
            }
        }
        else if (_gizmo->onMouseButtonReleased(argInOut))
        {
            return true;
        }

        return wantsMouse();
    }


    bool Editor::onJoystickButtonInternal( [[maybe_unused]] Input::JoystickEvent& argInOut)
    {
        return wantsJoystick();
    }

    bool Editor::onJoystickAxisMovedInternal( [[maybe_unused]] Input::JoystickEvent& argInOut)
    {
        return wantsJoystick();
    }

    bool Editor::onJoystickPovMovedInternal( [[maybe_unused]] Input::JoystickEvent& argInOut)
    {
        return wantsJoystick();
    }

    bool Editor::onJoystickBallMovedInternal( [[maybe_unused]] Input::JoystickEvent& argInOut)
    {
        return wantsJoystick();
    }

    bool Editor::onJoystickRemapInternal( [[maybe_unused]] Input::JoystickEvent& argInOut)
    {
        return wantsJoystick();
    }

    bool Editor::onDeviceAddOrRemoveInternal( [[maybe_unused]] Input::InputEvent& argInOut)
    {
        return false;
    }


    bool Editor::wantsJoystick() const noexcept
    {
        return hasFocus();
    }

    bool Editor::wantsMouse() const
    {
        if ( hasFocus() )
        {
            for ( const ImGuiContext* ctx : _imguiContexts )
            {
                if ( ctx->IO.WantCaptureMouseUnlessPopupClose )
                {
                    return true;
                }
            }
        }

        return false;
    }

    bool Editor::wantsKeyboard() const noexcept
    {
        if ( hasFocus() )
        {
            for ( const ImGuiContext* ctx : _imguiContexts )
            {
                if ( ctx->IO.WantCaptureKeyboard )
                {
                    return true;
                }
            }
        }

        return false;
    }

    bool Editor::hasFocus() const
    {
        return running() && !Focused( _windowFocusState );
    }

    bool Editor::isHovered() const
    {
        return running() && !_windowFocusState._hoveredScenePreview;
    }

    bool Editor::onTextInputInternal( Input::TextInputEvent& argInOut)
    {
        if ( !hasFocus() )
        {
            return false;
        }

        bool wantsCapture = false;
        for ( ImGuiContext* ctx : _imguiContexts )
        {
            ctx->IO.AddInputCharactersUTF8( argInOut._utf8Text );
            wantsCapture = ctx->IO.WantCaptureKeyboard || wantsCapture;
        }

        return wantsCapture;
    }

    bool Editor::onTextEditInternal( [[maybe_unused]] Input::TextEditEvent& argInOut)
    {
        // We don't handle text editing at the moment
       return false;
    }

    void Editor::onWindowSizeChange( const SizeChangeParams& params )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GUI );

        const U16 w = params.width;
        const U16 h = params.height;

        if ( w < 1 || h < 1 ||
            !params.isMainWindow ||
            !isInit())
        {
            return;
        }

        const vec2<U16> displaySize = _mainWindow->getDrawableSize();

        for ( ImGuiContext* ctx : _imguiContexts )
        {
            ctx->IO.DisplaySize.x = to_F32( w );
            ctx->IO.DisplaySize.y = to_F32( h );

            ctx->IO.DisplayFramebufferScale = 
            {
                ctx->IO.DisplaySize.x > 1u ? to_F32( displaySize.width )  / ctx->IO.DisplaySize.x : 1.f,
                ctx->IO.DisplaySize.y > 1u ? to_F32( displaySize.height ) / ctx->IO.DisplaySize.y : 1.f
            };
        }

        Attorney::GizmoEditor::onWindowSizeChange(_gizmo.get(), params);

        // Frames can be dropped while the window resizes
        if ( MaterialWindow* materials = materialWindow() )
        {
            materials->preview().redraw();
        }
    }

    void Editor::onResolutionChange( const SizeChangeParams& params )
    {
        const U16 w = params.width;
        const U16 h = params.height;

        // Avoid resolution change on minimize so we don't thrash render targets
        if ( !params.isMainWindow || w == 0 || h == 0 || !isInit() )
        {
            return;
        }

        const F32 aspectRatio = to_F32( w ) / h;
        ResizePerspectiveCamera( *_editorCamera, aspectRatio );
        _render2DSnapshot = Camera::GetUtilityCamera( Camera::UtilityCamera::_2D_FLIP_Y )->snapshot();

        Attorney::GizmoEditor::onResolutionChange(_gizmo.get(), params);
    }

    void Editor::unsavedSceneChanges( const bool state ) noexcept
    {
        if ( state )
        {
            ++_sceneEdits;
        }
        else
        {
            _savedSceneEdits = _sceneEdits;
        }
    }

    bool Editor::saveSceneChanges( const DELEGATE<void, std::string_view>& msgCallback, const DELEGATE<void, bool>& finishCallback )
    {
        // Edits made while the files are written are not in them
        MaterialWindow* materials = materialWindow();
        auto looks = materials != nullptr ? materials->looksToSave() : vector<MaterialWindow::SavedLook>{};
        const auto onFinished = [this, edits = _sceneEdits, materials, looks = MOV( looks ), finishCallback]( const bool saved )
        {
            if ( saved )
            {
                _savedSceneEdits = std::max( _savedSceneEdits, edits );
                if ( materials != nullptr )
                {
                    materials->onSceneSaved( looks );
                }
            }
            if ( finishCallback )
            {
                finishCallback( saved );
            }
        };
        if ( !_context.kernel().projectManager()->saveActiveScene( false, true, msgCallback, onFinished ) )
        {
            return false;
        }
        if ( _canSaveSettings && !saveToXML() )
        {
            Console::errorfn( LOCALE_STR( "ERROR_EDITOR_FAILED_SAVE_PERSONAL_EDITOR_SETTINGS" ) );
        }
        _context.config().save();
        return true;
    }

    bool Editor::saveSceneCopy( const SceneEntry& copy, const bool openCopy, const DELEGATE<void, std::string_view>& msgCallback, const DELEGATE<void, SceneCopyResult>& finishCallback )
    {
        // Opening the copy drops edits made while its files are written
        const auto onFinished = [this, copy, openCopy, finishCallback, edits = _sceneEdits, sceneGUID = _activeSceneUndoGUID]( const bool saved )
        {
            const bool outdated = edits != _sceneEdits || sceneGUID != _activeSceneUndoGUID;
            const SceneCopyResult savedResult = openCopy && outdated ? SceneCopyResult::OUTDATED : SceneCopyResult::SAVED;
            finishCallback( saved ? savedResult : SceneCopyResult::FAILED );
            if ( saved && openCopy && !outdated )
            {
                const bool switching = switchScene( copy );
                DIVIDE_UNUSED( switching );
            }
        };
        return _context.kernel().projectManager()->saveActiveSceneCopy( copy, msgCallback, onFinished );
    }

    bool Editor::openProject(const ProjectID& projectID)
    {
        return _context.kernel().projectManager()->loadProject(projectID, true) == ErrorCode::NO_ERR;
    }

    bool Editor::switchScene( const SceneEntry& scene, bool createIfNotExists )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GUI );

        static CircularBuffer<SceneEntry, 10> tempBuffer;

        if ( Util::IsEmptyOrNull( scene._name.c_str() ) )
        {
            return false;
        }

        SwitchSceneTarget target
        {
            ._targetScene = scene,
            ._unloadPreviousScene = true,
            ._loadInSeparateThread = true,
            ._deferToStartOfFrame = true,
            ._createIfNotExist = createIfNotExists
        };

        if ( !_context.kernel().projectManager()->activeProject()->switchScene( target ) )
        {
            Console::errorfn( LOCALE_STR( "ERROR_SCENE_LOAD" ), scene._name.c_str() );
            showStatusMessage( Util::StringFormat( LOCALE_STR( "ERROR_SCENE_LOAD" ), scene._name.c_str() ),
                               Time::SecondsToMilliseconds<F32>( 3.f ),
                               true );
            return false;
        }

        tempBuffer.reset();
        for ( size_t i = 0u; i < _recentSceneList.size(); ++i )
        {
            const SceneEntry& crtEntry = _recentSceneList.get( i );
            if ( crtEntry != scene )
            {
                tempBuffer.put( crtEntry );
            }
        }
        tempBuffer.put( scene );
        _recentSceneList.reset();
        size_t i = tempBuffer.size();
        while ( i-- )
        {
            _recentSceneList.put( tempBuffer.get( i ) );
        }

        return true;
    }

    void Editor::onNodeSpatialChange([[maybe_unused]] const SceneGraphNode& node)
    {
        _gizmoSelectionRefresh.request();
    }

    void Editor::onUnloadActiveScene()
    {
        _modelSpawns.cancel();
        clearNodePreview();
        if ( MaterialWindow* materials = materialWindow() )
        {
            materials->onUnloadScene();
        }
    }

    void Editor::clearNodePreview()
    {
        _previewNodeGUID    = _framedPreviewGUID = -1;
        _nodePreviewHasNode = false;
        _previewView        = {};
        if ( MaterialWindow* materials = materialWindow() )
        {
            materials->preview().release();
        }
        if ( auto* explorer = static_cast<ContentExplorerWindow*>( _dockedWindows[to_base( WindowType::ContentExplorer )].get() ) )
        {
            explorer->clearPreview();
            explorer->frameEnded();
        }
    }

    bool Editor::onChangeScene( Scene* newScene )
    {
        clearNodePreview();
        // Drop scene-owned undo (fog colour, shadow bias/variance) before the old SceneState dies.
        if ( _activeSceneUndoGUID != -1 )
        {
            _undoManager->removeEntriesForOwner( _activeSceneUndoGUID );
        }
        // Opening the active scene again keeps its nodes and settings
        const bool sceneChanged = newScene == nullptr || newScene->getGUID() != _activeSceneUndoGUID;
        if ( sceneChanged )
        {
            _modelSpawns.cancel();
            unsavedSceneChanges( false );
        }
        _activeSceneUndoGUID = newScene == nullptr ? I64{ -1 } : newScene->getGUID();
        _lastOpenSceneName = newScene == nullptr ? "" : newScene->resourceName().c_str();
        _cameraLinkEnabled = false;
        _frameSceneSeconds = newScene != nullptr ? Config::EditorCamera::FRAME_SCENE_SECONDS : 0.f;

        _simulationStopStatusPending = false;
        if ( _simulationState == SimulationState::PAUSED && running() )
        {
            _simulationState = SimulationState::STOPPED;
            _stepQueue       = 0u;
            _context.sfx().setSimulationPaused( inEditMode() );
        }

        // Before the new scene's first tick, so no simulated value becomes a default
        if ( newScene != nullptr && _simulationState != SimulationState::STOPPED )
        {
            newScene->beginSimulation();
        }
        return sceneChanged;
    }

    void Editor::onSceneStateRestored( const Scene& scene )
    {
        // The autosave can bring back edits that the scene's files don't have
        if ( scene.sceneGraph()->GetECSManager().hasTransformEdits() )
        {
            unsavedSceneChanges( true );
        }
    }

    U32 Editor::saveItemCount() const noexcept
    {
        U32 ret = 10u; // All of the scene stuff (settings, music, etc)

        const auto& graph = _context.kernel().projectManager()->activeProject()->getActiveScene()->sceneGraph();
        ret += to_U32( graph->getTotalNodeCount() );

        return ret;
    }

    bool Editor::isDefaultScene() const noexcept
    {
        Scene* activeScene = _context.kernel().projectManager()->activeProject()->getActiveScene();
        return activeScene->getGUID() == Scene::DEFAULT_SCENE_GUID;
    }

    bool Editor::modalTextureView( const std::string_view modalName,
                                   const Handle<Texture> tex,
                                   const float2 dimensions,
                                   const bool preserveAspect,
                                   const bool useModal ) const
    {
        if ( tex == INVALID_HANDLE<Texture> )
        {
            return false;
        }

        PROFILE_SCOPE_AUTO( Profiler::Category::GUI );

        static std::array<bool, 4> state = { true, true, true, true };

        const ImDrawCallback toggleColours =  []( [[maybe_unused]] const ImDrawList* parent_list, const ImDrawCmd* imCmd ) -> void
        {
            IMGUICallbackData* data = static_cast<IMGUICallbackData*>(imCmd->UserCallbackData);

            DIVIDE_ASSERT( data->_cmdBuffer != nullptr );
            GFX::CommandBuffer& buffer = *(data->_cmdBuffer);

            const Texture* tex = data->_texture != INVALID_HANDLE<Texture> ? Get( data->_texture ) : nullptr;
            const bool isArrayTexture = tex != nullptr && IsLayeredTexture( tex->descriptor()._texType );

            GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( buffer )->_fastData = IMGUICallbackToPushConstants( *data, isArrayTexture );
        };

        bool closed = false;
        bool opened = false;

        DIVIDE_ASSERT( !modalName.empty() );

        if ( useModal )
        {
            Util::OpenCenteredPopup( modalName.data() );
            opened = ImGui::BeginPopupModal( modalName.data(), nullptr, ImGuiWindowFlags_AlwaysAutoResize );
        }
        else
        {
            Util::CenterNextWindow();
            opened = ImGui::Begin( modalName.data(), nullptr, ImGuiWindowFlags_AlwaysAutoResize );
        }

        if ( opened )
        {
            DIVIDE_ASSERT( tex != INVALID_HANDLE<Texture> );

            static IMGUICallbackData defaultData{
                ._flip = false
            };

            Texture* texPtr = Get(tex);

            g_modalTextureData._texture = tex;
            g_modalTextureData._isDepthTexture = IsDepthTexture( texPtr->descriptor()._packing );
            if ( !HasPreview( texPtr->descriptor()._texType ) )
            {
                ImGui::Text( LOCALE_TEXT( "EDITOR_TEXVIEW_NO_PREVIEW" ), Names::textureType[to_base( texPtr->descriptor()._texType )] );
            }
            
            const U8 numChannels = NumChannels( texPtr->descriptor()._baseFormat );

            DIVIDE_ASSERT( numChannels > 0 );

            bool isArray = false;
            if ( g_modalTextureData._isDepthTexture )
            {
                ImGui::TextUnformatted( LOCALE_TEXT( "EDITOR_TEXVIEW_DEPTH" ) );
                ImGui::SameLine();
                ImGui::ToggleButton( "Depth", &state[0] );
                ImGui::SameLine();
                ImGui::TextUnformatted( LOCALE_TEXT( "EDITOR_TEXVIEW_RANGE" ) );
                ImGui::SameLine();
                ImGui::DragFloatRange2( "",
                                        &g_modalTextureData._depthRange[0],
                                        &g_modalTextureData._depthRange[1],
                                        0.005f,
                                        0.f,
                                        1.f );
            }
            else
            {
                ImGui::Text( "R: " );
                ImGui::SameLine();
                ImGui::ToggleButton( "R", &state[0] );

                if ( numChannels > 1 )
                {
                    ImGui::SameLine();
                    ImGui::Text( "G: " );
                    ImGui::SameLine();
                    ImGui::ToggleButton( "G", &state[1] );

                    if ( numChannels > 2 )
                    {
                        ImGui::SameLine();
                        ImGui::Text( "B: " );
                        ImGui::SameLine();
                        ImGui::ToggleButton( "B", &state[2] );
                    }

                    if ( numChannels > 3 )
                    {
                        ImGui::SameLine();
                        ImGui::Text( "A: " );
                        ImGui::SameLine();
                        ImGui::ToggleButton( "A", &state[3] );
                    }
                }
            }
            ImGui::SameLine();
            ImGui::TextUnformatted( LOCALE_TEXT( "EDITOR_TEXVIEW_FLIP" ) );
            ImGui::SameLine();
            ImGui::ToggleButton( "Flip", &g_modalTextureData._flip );
            if ( IsLayeredTexture( texPtr->descriptor()._texType ) )
            {
                isArray = true;
                U32 maxLayers = texPtr->layerCount();
                if ( IsCubeTexture( texPtr->descriptor()._texType ) )
                {
                    maxLayers *= 6u;
                }
                maxLayers -= 1u;
                U32 minLayers = 0u;
                ImGui::TextUnformatted( LOCALE_TEXT( "EDITOR_TEXVIEW_LAYER" ) );
                ImGui::SameLine();
                Util::SliderScalar( "##modalTextureLayerSelect",
                                    ImGuiDataType_U32,
                                    &g_modalTextureData._arrayLayer,
                                    &minLayers,
                                    &maxLayers );
            }
            U32 maxMip = texPtr->mipCount();
            if ( maxMip > 1u )
            {
                maxMip -= 1u;
                U32 minMip = 0u;
                ImGui::TextUnformatted( LOCALE_TEXT( "EDITOR_TEXVIEW_MIP" ) );
                ImGui::SameLine();
                Util::SliderScalar( "##modalTextureMipSelect",
                                    ImGuiDataType_U32,
                                    &g_modalTextureData._mip,
                                    &minMip,
                                    &maxMip );
            }

            const bool nonDefaultColours = g_modalTextureData._isDepthTexture || !state[0] || !state[1] || !state[2] || !state[3] || g_modalTextureData._flip || isArray;
            g_modalTextureData._colourData.set( state[0] ? 1 : 0, state[1] ? 1 : 0, state[2] ? 1 : 0, state[3] ? 1 : 0 );

            if ( nonDefaultColours )
            {
                // Copied into the draw list: another preview window can change the shared state before the callback runs
                ImGui::GetWindowDrawList()->AddCallback( toggleColours, &g_modalTextureData, sizeof( g_modalTextureData ) );
            }

            F32 aspect = 1.0f;
            if ( preserveAspect )
            {
                const U16 w = texPtr->width();
                const U16 h = texPtr->height();
                aspect = w / to_F32( h );
            }

            static F32 zoom = 1.0f;
            static ImVec2 zoomCenter( 0.5f, 0.5f );
            ImGui::ImageZoomAndPan( to_TexID(tex),
                                    ImVec2( dimensions.width, dimensions.height / aspect ),
                                    aspect,
                                    zoom,
                                    zoomCenter,
                                    2,
                                    3,
                                    ImVec2( 16.f, 1.025f ) );

            if ( nonDefaultColours )
            {
                ImGui::GetWindowDrawList()->AddCallback( toggleColours, &defaultData );
            }

            ImGui::TextUnformatted( LOCALE_TEXT( "EDITOR_TEXVIEW_MOUSE_HINT" ) );

            if ( ImGui::Button( LOCALE_TEXT( "EDITOR_COMMON_CLOSE" ) ) )
            {
                zoom = 1.0f;
                zoomCenter = ImVec2( 0.5f, 0.5f );
                if ( useModal )
                {
                    ImGui::CloseCurrentPopup();
                }
                g_modalTextureData._texture = INVALID_HANDLE<Texture>;
                closed = true;
            }

            if ( useModal )
            {
                ImGui::EndPopup();
            }
            else
            {
                ImGui::End();
            }
        }
        else if ( !useModal )
        {
            ImGui::End();
        }

        return closed;
    }

    bool Editor::modalModelSpawn( const Handle<Mesh> mesh,
                                  const bool showSpawnModalFirst,
                                  const float3& scale,
                                  const float3& position )
    {
        if ( mesh == INVALID_HANDLE<Mesh> || _simulationState == SimulationState::PLAYING )
        {
            return false;
        }

        PROFILE_SCOPE_AUTO( Profiler::Category::GUI );

        ModelSpawnRequest request
        {
            ._transform
            {
                ._translation = position,
                ._scale       = scale
            },
            ._mesh      = mesh,
            ._showModal = showSpawnModalFirst
        };

        if ( !showSpawnModalFirst )
        {
            if ( const Camera* view = effectiveSceneViewCamera() )
            {
                request._transform._orientation = view->snapshot()._orientation;
            }
        }
        _modelSpawns.push( MOV( request ) );

        return true;
    }

    void Editor::requestModelSpawn( string assetName, const bool showSpawnModalFirst )
    {
        showStatusMessage( LOCALE_TEXT( "EDITOR_STATUS_LOADING_MESH" ), Time::SecondsToMilliseconds<F32>( 3 ), false );
        if ( _modelSpawns.loading( assetName ) )
        {
            return;
        }

        ModelSpawnRequest request{ ._assetName = MOV( assetName ), ._showModal = showSpawnModalFirst };
        if ( !showSpawnModalFirst )
        {
            if ( const Camera* view = effectiveSceneViewCamera() )
            {
                request._transform._translation = view->snapshot()._eye;
                request._transform._orientation = view->snapshot()._orientation;
            }
        }
        _modelSpawns.push( MOV( request ) );
    }

    void Editor::resolveModelSpawns()
    {
        const auto load = [this]( const string& assetName )
        {
            return ContentExplorerWindow::LoadModel( assetName, _modelSpawnLoadTasks );
        };
        const auto inspect = [this]( const Handle<Mesh> mesh )
        {
            const ResourceState state = ResourceCache::Inspect( mesh )._state;
            if ( state == ResourceState::RES_LOADED )
            {
                return ModelSpawnQueue::LoadState::LOADED;
            }
            // A failed mesh stays in use until its load callback has run
            const bool loading = IsLoading( state ) || _modelSpawnLoadTasks.load( std::memory_order_acquire ) != 0u;
            return loading ? ModelSpawnQueue::LoadState::LOADING : ModelSpawnQueue::LoadState::FAILED;
        };
        const auto release = []( Handle<Mesh>& mesh )
        {
            DestroyResource( mesh );
        };

        if ( _modelSpawns.resolve( load, inspect, release ) > 0u )
        {
            showStatusMessage( LOCALE_TEXT( "EDITOR_STATUS_LOAD_MESH_FAILED" ), Time::SecondsToMilliseconds<F32>( 3 ), true );
        }
        if ( _simulationState == SimulationState::PLAYING )
        {
            return;
        }

        for ( const ModelSpawnRequest* next = _modelSpawns.front(); next != nullptr && !next->_showModal; next = _modelSpawns.front() )
        {
            ModelSpawnRequest model = _modelSpawns.takeFront();
            const Scene* activeScene = _context.kernel().projectManager()->activeProject()->getActiveScene();
            if ( spawnGeometry( *activeScene->sceneGraph()->getRoot(), model ) )
            {
                unsavedSceneChanges( true );
            }
            else
            {
                DestroyResource( model._mesh );
            }
        }
    }

    void Editor::renderModelSpawnModal()
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GUI );

        static bool uniformScaling = true;
        using ReturnTypeOfName = std::remove_cvref_t<std::invoke_result_t<decltype(&Resource::resourceName), Resource>>;
        static char inputBuf[ReturnTypeOfName::kMaxSize + 2] = {};

        const Str<256> spawnPopupTitle = ImGui::LocalisedLabel( LOCALE_TEXT( "EDITOR_POPUP_SPAWN_ENTITY" ), "Spawn Entity" );
        ModelSpawnRequest* const front = _modelSpawns.front();
        if ( front == nullptr || !front->_showModal || _simulationState == SimulationState::PLAYING )
        {
            // An open modal keeps blocking the other windows after its request is gone
            if ( ImGui::IsPopupOpen( spawnPopupTitle.c_str() ) && ImGui::BeginPopupModal( spawnPopupTitle.c_str() ) )
            {
                ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
            inputBuf[0] = '\0';
            return;
        }
        if ( !ImGui::IsPopupOpen( spawnPopupTitle.c_str() ) && ImGui::IsPopupOpen( "", ImGuiPopupFlags_AnyPopupId ) )
        {
            // Two modals that open every frame close each other, so wait for the other popup
            return;
        }
        ModelSpawnRequest& modelSpawn = *front;

        Util::OpenCenteredPopup( spawnPopupTitle.c_str() );
        if ( ImGui::BeginPopupModal( spawnPopupTitle.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize ) )
        {
            DIVIDE_ASSERT(modelSpawn._mesh != INVALID_HANDLE<Mesh> );
            if ( Util::IsEmptyOrNull( inputBuf ) )
            {
                const std::string_view assetName = Get( modelSpawn._mesh )->resourceName().c_str();
                const std::string_view fileName  = assetName.substr( assetName.find_last_of( '/' ) + 1u );
                const size_t           length    = fileName.copy( inputBuf, std::size( inputBuf ) - 1u );
                inputBuf[length] = '\0';
            }
            ImGui::Text( LOCALE_TEXT( "EDITOR_SPAWN_PROMPT" ), inputBuf );
            ImGui::Separator();

            ImGui::TextUnformatted( LOCALE_TEXT( "EDITOR_SPAWN_SCALE" ) ); ImGui::SameLine();
            if ( uniformScaling )
            {
                if ( Util::InputFloat("##Scale:", &modelSpawn._transform._scale.x, 0.f, 0.f, "%.5f") )
                {
                    modelSpawn._transform._scale.set(std::max(modelSpawn._transform._scale.x, EPSILON_F32));
                }
            }
            else
            {
                if ( Util::InputScalarN( "##Scale:",                     //label
                                         ImGuiDataType_Float,            //dataType
                                         modelSpawn._transform._scale._v, //data
                                         3,                              //components
                                         nullptr,                        //step
                                         nullptr,                        //stepFast
                                         "%.5f" ) )                      //format
                {
                    modelSpawn._transform._scale = Max(modelSpawn._transform._scale, VECTOR3_EPSILON);
                }
            }
            if (ImGui::Checkbox( LOCALE_TEXT( "EDITOR_SPAWN_UNIFORM_SCALING" ), &uniformScaling ))
            {
            }

            ImGui::TextUnformatted( LOCALE_TEXT( "EDITOR_SPAWN_POSITION" ) ); ImGui::SameLine();
            if ( Util::InputScalarN( "##Position:", ImGuiDataType_Float, modelSpawn._transform._translation._v, 3 ) )
            {
            }

            vec3<Angle::DEGREES_F> rotation = Angle::to_DEGREES(modelSpawn._transform._orientation.getEuler());
            ImGui::TextUnformatted( LOCALE_TEXT( "EDITOR_SPAWN_ROTATION_EULER" ) ); ImGui::SameLine();
            if ( Util::InputScalarN( "##Rotation (euler):", ImGuiDataType_Float, &rotation.x.value, 3 ) )
            {
                modelSpawn._transform._orientation.fromEuler(Angle::to_RADIANS(rotation));
            }
            ImGui::TextUnformatted( LOCALE_TEXT( "EDITOR_COMMON_NAME_COLON" ) ); ImGui::SameLine();
            if ( Util::InputText( "##Name:",
                                   inputBuf,
                                   IM_ARRAYSIZE( inputBuf ),
                                   ImGuiInputTextFlags_EnterReturnsTrue ) )
            {
            }

            ImGui::Separator();
            const bool cancelled = Util::CancelButton( LOCALE_TEXT( "EDITOR_COMMON_CANCEL" ), ImVec2( 120, 0 ) );
            if ( cancelled )
            {
                ImGui::CloseCurrentPopup();
                inputBuf[0] = '\0';
            }

            ImGui::SetItemDefaultFocus();
            ImGui::SameLine();
            if ( Util::ConfirmButton( LOCALE_TEXT( "EDITOR_COMMON_YES" ), ImVec2( 120, 0 ) ) )
            {
                ImGui::CloseCurrentPopup();
                inputBuf[0] = '\0';

                modelSpawn._showModal = false;
            }

            if ( cancelled )
            {
                ModelSpawnRequest cancelledSpawn = _modelSpawns.takeFront();
                DestroyResource( cancelledSpawn._mesh );
            }

            ImGui::EndPopup();
        }
    }

    void Editor::showStatusMessage( const std::string_view message,
                                    const F32 durationMS,
                                    const bool error ) const noexcept
    {
        _statusBar->showMessage( message, durationMS, error );
    }

    bool Editor::spawnGeometry( SceneGraphNode& root, const ModelSpawnRequest& model ) const
    {
        PROFILE_SCOPE_AUTO(Profiler::Category::Scene);

        constexpr U32 normalMask = to_base( ComponentType::TRANSFORM ) |
                                   to_base( ComponentType::BOUNDS ) |
                                   to_base( ComponentType::NETWORKING ) |
                                   to_base( ComponentType::RENDERING ) |
                                   to_base( ComponentType::SELECTION);

        if (model._mesh != INVALID_HANDLE<Mesh>)
        {
            SceneGraphNodeDescriptor nodeDescriptor = {};
            nodeDescriptor._name = Get(model._mesh)->resourceName().c_str();
            nodeDescriptor._componentMask = normalMask;
            nodeDescriptor._nodeHandle = FromHandle(model._mesh);

            nodeDescriptor._persistOnReset = true;
            const SceneGraphNode* node = root.addChildNode( nodeDescriptor );
            if ( node != nullptr )
            {
                node->get<TransformComponent>()->setTransform(model._transform);
                onNodeTransformEdited( *node, to_base( TransformType::ALL ) );
                return true;
            }
        }

        return false;
    }

    const ProjectIDs& Editor::getProjectList() const noexcept
    {
        return _context.kernel().projectManager()->availableProjects();
    }

    const SceneEntries& Editor::getSceneList() const noexcept
    {
        return _context.kernel().projectManager()->activeProject()->getSceneEntries();
    }

    LightPool& Editor::getActiveLightPool() const
    {
        Scene* activeScene = _context.kernel().projectManager()->activeProject()->getActiveScene();
        return *activeScene->lightPool();
    }

    SceneEnvironmentProbePool* Editor::getActiveEnvProbePool() const noexcept
    {
        return Attorney::ProjectManagerEditor::getEnvProbes( _context.kernel().projectManager().get() );
    }

    void Editor::showNode( const SceneGraphNode* sgn )
    {
        if ( sgn->parent() == nullptr )
        {
            frameScene();
        }
        else
        {
            _frameSceneSeconds = 0.f;
            _cameraControl.frame( *_editorCamera, SceneGraph::GetBounds( sgn ) );
        }
    }

    MaterialWindow* Editor::materialWindow() const
    {
        return static_cast<MaterialWindow*>( _dockedWindows[to_base( WindowType::Material )].get() );
    }

    void Editor::onRemoveComponent( const EditorComponent& comp ) const
    {
        _undoManager->removeEntriesForOwner( comp.getGUID() );
        for ( auto& window : _dockedWindows )
        {
            // Nodes can be destroyed before init creates the windows
            if ( window != nullptr )
            {
                window->onRemoveComponent( comp );
            }
        }
    }

    void Editor::registerUndoGroup( const UndoGroup& group )
    {
        _undoManager->registerUndoGroup( group );
        if ( group._editsScene && !group._entries.empty() )
        {
            unsavedSceneChanges( true );
        }
    }

    void Editor::clearUndoForOwner( const I64 ownerGUID ) const
    {
        _undoManager->removeEntriesForOwner( ownerGUID );
    }

    void Editor::onNodeReparented( const SceneGraphNode& node )
    {
        unsavedSceneChanges( true );
        if ( const TransformComponent* transform = node.get<TransformComponent>() )
        {
            _undoManager->removeEntriesForOwner( transform->editorComponent().getGUID() );
        }
    }

    void Editor::saveNode( const SceneGraphNode* sgn )
    {
        if ( Attorney::ProjectManagerEditor::saveNode( _context.kernel().projectManager().get(), sgn ) )
        {
            bool savedParent = false;
            // Save the parent as well (if it isn't the root node) as this node may be
            // one that's been newly added
            if ( sgn->parent() != nullptr && sgn->parent()->parent() != nullptr )
            {
                savedParent = Attorney::ProjectManagerEditor::saveNode( _context.kernel().projectManager().get(), sgn->parent() );
            }

            const auto report = [this, name = string{ sgn->name().c_str() }, savedParent]( const char* savedScene, const bool error )
            {
                showStatusMessage(
                    Util::StringFormat(
                        LOCALE_TEXT( "EDITOR_STATUS_SAVED_NODE" ),
                        name,
                        savedParent ? LOCALE_TEXT( "EDITOR_COMMON_YES" ) : LOCALE_TEXT( "EDITOR_COMMON_NO" ),
                        savedScene ),
                    Time::SecondsToMilliseconds<F32>( 3 ),
                    error );
            };
            const auto onSceneSaved = [report]( const bool saved )
            {
                report( saved ? LOCALE_TEXT( "EDITOR_COMMON_YES" ) : LOCALE_TEXT( "EDITOR_COMMON_FAILED" ), !saved );
            };
            // Saving the default scene does nothing and never reports back
            if ( !unsavedSceneChanges() || isDefaultScene() )
            {
                report( LOCALE_TEXT( "EDITOR_COMMON_NO" ), false );
            }
            else if ( !saveSceneChanges( {}, onSceneSaved ) )
            {
                onSceneSaved( false );
            }
        }
    }

    void Editor::loadNode( SceneGraphNode* sgn ) const
    {
        // Outside Play a reload is an editor edit
        const NodeLoadResult result = Attorney::ProjectManagerEditor::loadNode( _context.kernel().projectManager().get(),
                                                                                sgn,
                                                                                _simulationState != SimulationState::PLAYING );
        string message;
        switch ( result )
        {
            case NodeLoadResult::COMPLETE:        message = Util::StringFormat( LOCALE_TEXT( "EDITOR_STATUS_RELOADED_NODE" ), sgn->name() ); break;
            case NodeLoadResult::COMPONENTS_ONLY: message = Util::StringFormat( LOCALE_TEXT( "EDITOR_STATUS_RELOADED_NODE_COMPONENTS" ), sgn->name() ); break;
            case NodeLoadResult::FAILED:          message = Util::StringFormat( LOCALE_TEXT( "EDITOR_STATUS_RELOAD_NODE_FAILED" ), sgn->name() ); break;
        }
        showStatusMessage( message, Time::SecondsToMilliseconds<F32>( 3 ), result != NodeLoadResult::COMPLETE );
    }

    void Editor::queueRemoveNode( const I64 nodeGUID )
    {
        if ( _simulationState == SimulationState::PLAYING )
        {
            return;
        }

        Scene* activeScene = _context.kernel().projectManager()->activeProject()->getActiveScene();
        if ( activeScene->sceneGraph()->removeNode( nodeGUID, true ) )
        {
            unsavedSceneChanges( true );
        }
    }

    bool Editor::addComponent( SceneGraphNode* selection,
                               const ComponentType newComponentType ) const
    {
        if ( selection != nullptr && newComponentType != ComponentType::COUNT )
        {
            selection->AddComponents( to_U32( newComponentType ), true );
            return selection->componentMask() & to_U32( newComponentType );
        }

        return false;
    }

    bool Editor::addComponent( const Selections& selections,
                               const ComponentType newComponentType ) const
    {
        bool ret = false;
        if ( selections._selectionCount > 0 )
        {
            Scene* activeScene = context().kernel().projectManager()->activeProject()->getActiveScene();

            for ( U8 i = 0; i < selections._selectionCount; ++i )
            {
                SceneGraphNode* sgn = activeScene->sceneGraph()->findNode( selections._selections[i] );
                ret = addComponent( sgn, newComponentType ) || ret;
            }
        }

        return ret;
    }

    bool Editor::removeComponent( SceneGraphNode* selection,
                                  const ComponentType newComponentType ) const
    {
        if ( selection != nullptr && newComponentType != ComponentType::COUNT )
        {
            selection->RemoveComponents( to_U32( newComponentType ) );
            return !( selection->componentMask() & to_U32( newComponentType ) );
        }

        return false;
    }

    bool Editor::removeComponent( const Selections& selections,
                                  const ComponentType newComponentType ) const
    {
        bool ret = false;
        if ( selections._selectionCount > 0 )
        {
            Scene* activeScene = context().kernel().projectManager()->activeProject()->getActiveScene();

            for ( U8 i = 0; i < selections._selectionCount; ++i )
            {
                SceneGraphNode* sgn = activeScene->sceneGraph()->findNode( selections._selections[i] );
                ret = removeComponent( sgn, newComponentType ) || ret;
            }
        }

        return ret;
    }

    bool Editor::saveToXML() const
    {
        if ( !_canSaveSettings )
        {
            return false;
        }

        XML::detail::SerializerContext settings;
        settings._rootNodeName = "editor";
        settings._defaults     = _sharedSettings.root().child( "editor" );
        const XML::Node editor = settings._document.root().ensureChild( "editor" );
        settings.put( "showMemEditor", _showMemoryEditor );
        settings.put( "showSampleWindow", _showSampleWindow );
        settings.put( "previewLayoutInitialized", _previewLayoutInitialized );
        settings.put( "uiScalePercent", _uiScalePercent );
        settings.put( "textEditor", _externalTextEditorPath.string() );
        settings.put( "lastOpenSceneName", _lastOpenSceneName );
        settings.put( "cameraSpeed", _editorCamera->speedFactor().move );
        settings.putAttribute( "grid", "enabled_scene", infiniteGridEnabledScene() );
        settings.putAttribute( "grid", "axisWidth", infiniteGridAxisWidth() );
        settings.putAttribute( "grid", "scale", infiniteGridScale() );
        settings.putAttribute( "gizmo", "thickness", gizmoThickness() );
        settings.putAttribute( "nodeBGColour", "r", nodePreviewBGColour().r );
        settings.putAttribute( "nodeBGColour", "g", nodePreviewBGColour().g );
        settings.putAttribute( "nodeBGColour", "b", nodePreviewBGColour().b );

        if ( _recentSceneList.size() > 0u )
        {
            const XML::Node recentScenes = editor.ensureChild( "recentScene" );
            for ( size_t i = 0u; i < _recentSceneList.size(); ++i )
            {
                recentScenes.appendChild( "entry" ).setText( _recentSceneList.get( i )._name.c_str() );
            }
        }

        // A launcher may have changed the shared theme since this editor opened.
        const ResourcePath saved = Paths::g_userDataLocation / Paths::Editor::g_saveLocation / g_editorSaveFile;
        const std::optional<I32> savedTheme = _themeEdited ? std::nullopt : EditorTheme::SavedPreference( saved, settings._defaults );
        const I32 theme = EditorTheme::ThemeToSave( _currentTheme, _themeEdited, savedTheme );
        settings.put( "theme", std::string_view{ EditorTheme::NAMES[theme] } );
        if ( !settings.write( Paths::g_userDataLocation / Paths::Editor::g_saveLocation, g_editorSaveFile.c_str() ) )
        {
            return false;
        }
        _themeEdited = false;
        return true;
    }

    bool Editor::loadFromXML()
    {
        const ResourcePath sharedPath = Paths::g_xmlDataLocation / Paths::Editor::g_saveLocation / g_editorSaveFile;
        if ( !_sharedSettings.load( sharedPath, XML::Whitespace::TRIM ) || !_sharedSettings.root().child( "editor" ) )
        {
            return false;
        }

        const auto applySettings = [this]( const XML::Node editor )
        {
            _showMemoryEditor         = editor.child( "showMemEditor" ).value( _showMemoryEditor );
            _showSampleWindow         = editor.child( "showSampleWindow" ).value( _showSampleWindow );
            _previewLayoutInitialized = editor.child( "previewLayoutInitialized" ).value( _previewLayoutInitialized );
            _currentTheme             = EditorTheme::FromName( editor.child( "theme" ).textOr( EditorTheme::NAMES[_currentTheme] ) );
            _uiScalePercent           = EditorUIScale::ClampPercent( editor.child( "uiScalePercent" ).value( _uiScalePercent ) );
            if ( const XML::Node path = editor.child( "textEditor" ) )
            {
                _externalTextEditorPath = ResourcePath{ path.text() };
            }
            if ( const XML::Node scene = editor.child( "lastOpenSceneName" ) )
            {
                _lastOpenSceneName.assign( scene.text().data(), scene.text().size() );
            }
            F32& cameraSpeed = _editorCamera->speedFactor().move;
            cameraSpeed = CLAMPED( editor.child( "cameraSpeed" ).value( cameraSpeed ), Config::EditorCamera::MIN_SPEED, Config::EditorCamera::MAX_SPEED );
            const XML::Node grid = editor.child( "grid" );
            infiniteGridEnabledScene( grid.attribute( "enabled_scene", infiniteGridEnabledScene() ) );
            infiniteGridAxisWidth( grid.attribute( "axisWidth", infiniteGridAxisWidth() ) );
            infiniteGridScale( grid.attribute( "scale", infiniteGridScale() ) );
            gizmoThickness( editor.child( "gizmo" ).attribute( "thickness", gizmoThickness() ) );
            const XML::Node colour = editor.child( "nodeBGColour" );
            _nodePreviewBGColour.set( colour.attribute( "r", nodePreviewBGColour().r ),
                                      colour.attribute( "g", nodePreviewBGColour().g ),
                                      colour.attribute( "b", nodePreviewBGColour().b ) );
        };

        applySettings( _sharedSettings.root().child( "editor" ) );
        _canSaveSettings = false;
        if ( _context.kernel().userDataEnabled() )
        {
            XML::detail::SerializerContext personal;
            personal._rootNodeName = "editor";
            _canSaveSettings = personal.readOverrides( Paths::g_userDataLocation / Paths::Editor::g_saveLocation,
                                                       g_editorSaveFile.c_str() );
            if ( !_canSaveSettings )
            {
                Console::errorfn( LOCALE_STR( "ERROR_EDITOR_CANNOT_RECOVER_PERSONAL_EDITOR_SETTINGS_USING" ) );
            }
            else if ( personal.rootNode() )
            {
                applySettings( personal.rootNode() );
                for ( const XML::Node entry : personal.rootNode().child( "recentScene" ).children() )
                {
                    if ( const std::string_view name = entry.text(); !name.empty() )
                    {
                        _recentSceneList.put( SceneEntry{ ._name = name } );
                    }
                }
            }
        }

        _themeEdited  = false;
        _appliedTheme = EditorTheme::Resolve( _currentTheme, _systemTheme.load( std::memory_order_relaxed ) );
        applyUIScale();
        return true;
    }

    void Editor::initBasicImGUIState(ImGuiIO& io, ImGuiPlatformIO& platform_io, const bool enableViewportSupport, string& clipboardStringBuffer) noexcept
    {
        if (enableViewportSupport)
        {
            io.ConfigViewportsNoDecoration = true;
            io.ConfigViewportsNoTaskBarIcon = true;
            io.ConfigDockingTransparentPayload = true;
            io.ConfigViewportsNoAutoMerge = false;

            io.ConfigFlags |= ImGuiConfigFlags_ViewportsEnable;
            io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;

            io.BackendFlags |= ImGuiBackendFlags_HasMouseHoveredViewport;
            io.BackendFlags |= ImGuiBackendFlags_RendererHasViewports;
            io.BackendFlags |= ImGuiBackendFlags_PlatformHasViewports; // We can create multi-viewports on the Platform side (optional)
        }

        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

        io.BackendFlags |= ImGuiBackendFlags_HasMouseCursors;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.BackendFlags |= ImGuiBackendFlags_HasSetMousePos; // We can honor io.WantSetMousePos requests (optional, rarely used)

        io.BackendPlatformName = Config::ENGINE_NAME;
        io.BackendRendererName = Names::renderAPI[to_base(_context.gfx().renderAPI())];
        io.ConfigWindowsMoveFromTitleBarOnly = true;
        io.DisplaySize.x = to_F32(_mainWindow->getDimensions().width);
        io.DisplaySize.y = to_F32(_mainWindow->getDimensions().height);

        const vec2<U16> display_size = _mainWindow->getDrawableSize();
        io.DisplayFramebufferScale.x = io.DisplaySize.x > 0 ? (F32)display_size.width  / io.DisplaySize.x : 1.f;
        io.DisplayFramebufferScale.y = io.DisplaySize.y > 0 ? (F32)display_size.height / io.DisplaySize.y : 1.f;

        platform_io.Platform_SetClipboardTextFn = []([[maybe_unused]]ImGuiContext* ctx, const char* text)
        {
            SetClipboardText(text);
        };

        platform_io.Platform_GetClipboardTextFn = [](ImGuiContext* ctx)
        {
            string* clipboardStringBuffer = (string*)ctx->PlatformIO.Platform_ClipboardUserData;
            clipboardStringBuffer->assign(GetClipboardText());
            return clipboardStringBuffer->c_str();
        };

        platform_io.Platform_ClipboardUserData = &clipboardStringBuffer;
    }

    namespace Util::detail
    {
        static std::stack<ImGuiContext*> g_imguiContexts;
    }; // namespace Util::detail

    void PushImGuiContext(ImGuiContext* ctx)
    {
        Util::detail::g_imguiContexts.push(ImGui::GetCurrentContext());
        ImGui::SetCurrentContext(ctx);
    }

    void PopImGuiContext()
    {
        DIVIDE_ASSERT(!Util::detail::g_imguiContexts.empty());
        ImGui::SetCurrentContext(Util::detail::g_imguiContexts.top());
        Util::detail::g_imguiContexts.pop();
    }

    namespace Attorney
    {
        void EditorGeneralWidget::setPreviewNode( Editor& editor, SceneGraphNode* previewNode ) noexcept
        {
            if ( previewNode == nullptr || IsNodePreviewSupported( previewNode->getNode().type() ) )
            {
                editor._previewNodeGUID = previewNode != nullptr ? previewNode->getGUID() : -1;
            }
        }
    } // namespace Attorney
} // namespace Divide
