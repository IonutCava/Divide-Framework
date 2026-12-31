// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/GUI.h"
#include "Headers/FontVertexFormat.h"
#include "Headers/SceneGUIElements.h"

#include "Headers/GUIButton.h"
#include "Headers/GUIConsole.h"
#include "Headers/GUIMessageBox.h"
#include "Headers/GUIText.h"
#include "Scenes/Headers/Scene.h"

#include "GUI/CEGUIAddons/Renderer/Headers/CEGUIRenderer.h"
#include "GUI/CEGUIAddons/Renderer/Headers/DVDTextureTarget.h"

#include "Core/Debugging/Headers/DebugInterface.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/Application.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"

#include "Rendering/Camera/Headers/Camera.h"

#include "Platform/Audio/Headers/SFXDevice.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"
#include "Platform/Video/Buffers/VertexBuffer/Headers/GPUBuffer.h"

#define FONS_USE_FREETYPE
#define FONTSTASH_IMPLEMENTATION
#include "Platform/Video/Headers/fontstash.h"

namespace Divide
{
    AttributeMap CreateFontVertexFormat()
    {
        AttributeMap format{};
        format._vertexBindings.emplace_back()._strideInBytes = sizeof( FONSvert );

        AttributeDescriptor& position = format._attributes[to_base( AttribLocation::POSITION )];
        position._componentsPerElement = 2u;
        position._dataType = GFXDataFormat::FLOAT_32;
        position._strideInBytes = offsetof( FONSvert, pos );

        AttributeDescriptor& texCoord = format._attributes[to_base( AttribLocation::TEXCOORD )];
        texCoord._componentsPerElement = 2u;
        texCoord._dataType = GFXDataFormat::FLOAT_32;
        texCoord._strideInBytes = offsetof( FONSvert, tcoords );

        AttributeDescriptor& colour = format._attributes[to_base( AttribLocation::COLOR )];
        colour._componentsPerElement = 4u;
        colour._dataType = GFXDataFormat::UNSIGNED_BYTE;
        colour._normalized = true;
        colour._strideInBytes = offsetof( FONSvert, colours );
        return format;
    }

    void ApplyFontStyle( FONScontext* context, const TextLabelStyle& style, const I32 font )
    {
        // The font may be invalid, so keep the previous one
        if ( font != FONS_INVALID )
        {
            fonsSetFont( context, font );
        }
        const UColour4& colour = style.colour();
        fonsSetBlur( context, style.blurAmount() );
        fonsSetSpacing( context, style.spacing() );
        fonsSetAlign( context, style.alignFlag() );
        fonsSetSize( context, to_F32( style.fontSize() ) );
        fonsSetColour( context, colour.r, colour.g, colour.b, colour.a );
    }

    struct DVDFONSContext final : private NonCopyable
    {
        DVDFONSContext() = default;
        ~DVDFONSContext()
        {
            if ( _impl != nullptr )
            {
                fonsDeleteInternal( _impl );
            }
        }

        FontVertexSlots _slots;
        U32  _bufferSizeFactor = Config::Font::VERTEX_SLOTS_INITIAL;
        bool _bufferNeedsResize = false;
        bool _vertexRingMaxWarned = false;
        bool _atlasFull = false;
        bool _atlasMaxWarned = false;

        GFXDevice* _parent{ nullptr };
        GPUBuffer_uptr _fontRenderingBuffer{};
        Handle<Texture> _fontRenderingTexture{INVALID_HANDLE<Texture>};
        I32 _width{ 1u };

        GFX::CommandBuffer* _commandBuffer{ nullptr };
        GFX::MemoryBarrierCommand* _memCmd{ nullptr };

        FONScontext* _impl{ nullptr };
    };

    namespace
    {
        GUIMessageBox* g_assertMsgBox = nullptr;

        void RefreshBufferSize( DVDFONSContext* dvd )
        {
            GPUBuffer::SetBufferParams params = {};
            params._initialData = { nullptr, 0 };

            params._elementCount = FONS_VERTEX_COUNT * dvd->_bufferSizeFactor;
            params._elementSize = sizeof( FONSvert );
            params._updateFrequency = BufferUpdateFrequency::OFTEN;
            params._usageType = BufferUsageType::VERTEX_BUFFER;
            params._bindIdx = 0u;
            
            const auto lock = dvd->_fontRenderingBuffer->setBuffer( params ); //Pos, UV and Colour
            DIVIDE_UNUSED( lock );
        }


        I32 FONSResizeTexture( Texture* texture, const int width, const int height )
        {
            if ( texture == nullptr || width <= 0 || height <= 0 || width > U16_MAX || height > U16_MAX ||
                 texture->createWithData( {}, vec3<U16>( to_U16( width ), to_U16( height ), 1u ), {} ) != ImageUsage::SHADER_READ )
            {
                Console::errorfn( LOCALE_STR( "ERROR_FONT_INIT" ) );
                return 0;
            }

            return 1;
        }

        I32 FONSRenderCreate( void* userPtr, int width, int height )
        {
            DVDFONSContext* dvd = (DVDFONSContext*)userPtr;

            dvd->_fontRenderingBuffer = dvd->_parent->newGPUBuffer( Config::MAX_FRAMES_IN_FLIGHT + 1u, "GUIFontVBBuffer" );
            if ( !dvd->_fontRenderingBuffer )
            {
                Console::errorfn( LOCALE_STR( "ERROR_FONT_INIT" ) );
                return 0;
            }

            RefreshBufferSize(dvd);

            ResourceDescriptor<Texture> resDescriptor( "FONTSTASH_font_texture" );
            TextureDescriptor& texDescriptor = resDescriptor._propertyDescriptor;
            texDescriptor._baseFormat = GFXImageFormat::RED;
            texDescriptor._mipMappingState = MipMappingState::OFF;
            texDescriptor._allowRegionUpdates = true;

            dvd->_fontRenderingTexture = CreateResource( resDescriptor );
            return FONSResizeTexture( Get( dvd->_fontRenderingTexture ), width, height );
        }
    }

    void DIVIDE_ASSERT_MSG_BOX( const std::string_view failMessage ) noexcept
    {
        if constexpr( Config::Assert::SHOW_MESSAGE_BOX )
        {
            if ( g_assertMsgBox )
            {
                g_assertMsgBox->setTitle( "Assertion Failed!" );
                g_assertMsgBox->setMessage( failMessage );
                g_assertMsgBox->setMessageType( GUIMessageBox::MessageType::MESSAGE_ERROR );
                g_assertMsgBox->show();
            }
        }
    }

    GUI::GUI( Kernel& parent )
        : GUIInterface( *this )
        , KernelComponent( parent )
        , FrameListener( "GUI", parent.frameListenerMgr(), 2 )
        , _textRenderInterval( Time::MillisecondsToMicroseconds( 10 ) )
        , _ceguiInput( *this )
    {
        // 500ms
        _ceguiInput.setInitialDelay( 0.500f );
    }

    GUI::~GUI()
    {
        destroy();
    }

    void GUI::onChangeScene( Scene* newScene )
    {
        DIVIDE_ASSERT( newScene != nullptr );
        SharedLock<SharedMutex> r_lock( _guiStackLock );
        if ( _activeScene != nullptr && _activeScene->getGUID() != newScene->getGUID() )
        {
            const GUIMapPerScene::const_iterator it = _guiStack.find( _activeScene->getGUID() );
            if ( it != std::cend( _guiStack ) )
            {
                it->second->onDisable();
            }
        }

        const GUIMapPerScene::const_iterator it = _guiStack.find( newScene->getGUID() );
        if ( it != std::cend( _guiStack ) )
        {
            it->second->onEnable();
        }
        else
        {
            SceneGUIElements* elements = Attorney::SceneGUI::guiElements( newScene );
            insert( _guiStack, newScene->getGUID(), elements );
            elements->onEnable();
        }

        _activeScene = newScene;
        recreateDefaultMessageBox();
    }

    void GUI::onUnloadScene( Scene* const scene )
    {
        DIVIDE_ASSERT( scene != nullptr );
        LockGuard<SharedMutex> w_lock( _guiStackLock );
        const GUIMapPerScene::const_iterator it = _guiStack.find( scene->getGUID() );
        if ( it != std::cend( _guiStack ) )
        {
            _guiStack.erase( it );
        }
    }

    void GUI::drawText( const TextElementBatch& batch, const Rect<I32>& targetViewport, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut, const bool pushCamera )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        if ( _fonsContext == nullptr || targetViewport.sizeX <= 0 || targetViewport.sizeY <= 0 )
        {
            return;
        }

        _fonsContext->_commandBuffer = &bufferInOut;
        _fonsContext->_memCmd = &memCmdInOut;

        static const SamplerDescriptor sampler = {
            ._minFilter = TextureFilter::LINEAR,
            ._magFilter = TextureFilter::LINEAR,
            ._mipSampling = TextureMipSampling::NONE,
            ._wrapU = TextureWrap::CLAMP_TO_EDGE,
            ._wrapV = TextureWrap::CLAMP_TO_EDGE,
            ._wrapW = TextureWrap::CLAMP_TO_EDGE,
            ._anisotropyLevel = 0u
        };

        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "Draw Text";

        if ( pushCamera )
        {
            GFX::EnqueueCommand<GFX::PushCameraCommand>( bufferInOut )->_cameraSnapshot = Camera::GetUtilityCamera( Camera::UtilityCamera::_2D )->snapshot();
        }

        GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut )->_pipeline = _textRenderPipeline;
        GFX::EnqueueCommand<GFX::SetScissorCommand>( bufferInOut )->_rect = targetViewport;

        auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
        DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT );
        Set( binding._data, _fonsContext->_fontRenderingTexture, sampler );

        FONScontext* const stash = _fonsContext->_impl;
        const auto drawBackground = [stash]( const TextElement& entry, const F32 textX, const F32 textY, const F32 lineHeight )
        {
            // Without a loaded font fonsDrawText returns before flushing, which would leave the quad pending
            const FONSstate* fontState = fons__getState( stash );
            if ( fontState->font < 0 || fontState->font >= stash->nfonts || stash->fonts[fontState->font]->data == nullptr )
            {
                return;
            }

            const UColour4& backgroundColour = entry.backgroundColour();
            std::array<F32, 4> bounds{};
            bool hasText = false;
            const TextElement::TextType& text = entry.text();
            for ( size_t i = 0u; i < text.size(); ++i )
            {
                if ( text[i].empty() )
                {
                    continue;
                }

                std::array<F32, 4> lineBounds{};
                fonsTextBounds( stash, textX, textY - lineHeight * to_F32( i ), text[i].c_str(), nullptr, lineBounds.data() );
                if ( !hasText )
                {
                    bounds = lineBounds;
                    hasText = true;
                }
                else
                {
                    bounds[0] = std::min( bounds[0], lineBounds[0] );
                    bounds[1] = std::min( bounds[1], lineBounds[1] );
                    bounds[2] = std::max( bounds[2], lineBounds[2] );
                    bounds[3] = std::max( bounds[3], lineBounds[3] );
                }
            }

            if ( !hasText )
            {
                return;
            }

            const F32 padding = std::max( entry.backgroundPadding(), 0.f );
            const F32 x0 = bounds[0] - padding;
            const F32 y0 = bounds[3] + padding;
            const F32 x1 = bounds[2] + padding;
            const F32 y1 = bounds[1] - padding;
            // FontStash reserves a white 2x2 block at the atlas origin. The first
            // fonsDrawText flushes the quad and glyphs together, in that order.
            const auto vertex = [&]( const F32 x, const F32 y )
            {
                fons__vertex( stash, x, y, stash->itw, stash->ith, backgroundColour.r, backgroundColour.g, backgroundColour.b, backgroundColour.a );
            };
            if ( stash->nverts + 6 > FONS_VERTEX_COUNT )
            {
                fons__flush( stash );
            }
            vertex( x0, y0 );
            vertex( x1, y1 );
            vertex( x1, y0 );
            vertex( x0, y0 );
            vertex( x0, y1 );
            vertex( x1, y1 );
        };

        size_t drawCount = 0;
        size_t previousStyle = 0;


        fonsClearState( _fonsContext->_impl );
        for ( const TextElement& entry : batch.data() )
        {
            if ( previousStyle != entry.textLabelStyleHash() )
            {
                const TextLabelStyle& textLabelStyle = TextLabelStyle::get( entry.textLabelStyleHash() );
                ApplyFontStyle( _fonsContext->_impl, textLabelStyle, getFont( TextLabelStyle::fontName( textLabelStyle.font() ) ) );
                previousStyle = entry.textLabelStyleHash();
            }

            F32 textX = entry.position()._x._scale * targetViewport.sizeX + entry.position()._x._offset;
            F32 textY = targetViewport.sizeY - (entry.position()._y._scale * targetViewport.sizeY + entry.position()._y._offset);

            textX += targetViewport.offsetX;
            textY += targetViewport.offsetY;

            F32 lh = 0;
            fonsVertMetrics( _fonsContext->_impl, nullptr, nullptr, &lh );

            const TextElement::TextType& text = entry.text();
            const size_t lineCount = text.size();

            if ( entry.backgroundColour().a != 0u )
            {
                drawBackground( entry, textX, textY, lh );
            }
            for ( size_t i = 0; i < lineCount; ++i )
            {
                fonsDrawText( _fonsContext->_impl,
                              textX,
                              textY - lh * i,
                              text[i].c_str(),
                              nullptr );
            }
            drawCount += lineCount;

            // Register each label rendered as a draw call
            _fonsContext->_parent->registerDrawCalls( to_U32( drawCount ) );
        }

        if ( pushCamera )
        {
            GFX::EnqueueCommand( bufferInOut, GFX::PopCameraCommand{} );
        }

        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
    }

    void GUI::preDraw( GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        if ( !_init || !_activeScene )
        {
            return;
        }

        PROFILE_SCOPE_AUTO( Profiler::Category::GUI );

        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "Pre-Render GUI";
        if ( _ceguiRenderer != nullptr )
        {
            GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "Render CEGUI";

            _ceguiRenderer->beginRendering( bufferInOut, memCmdInOut );
            _renderTextureTarget->clear();
            _ceguiContext->draw();
            _ceguiRenderer->endRendering();

            GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
        }

        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
    }

    void GUI::draw( const Rect<I32>& viewport, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        thread_local TextElementBatch textBatch;

        if ( !_init || !_activeScene )
        {
            return;
        }

        PROFILE_SCOPE_AUTO( Profiler::Category::GUI );

        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "Render GUI";

        GFX::EnqueueCommand<GFX::SetCameraCommand>( bufferInOut )->_cameraSnapshot = Camera::GetUtilityCamera( Camera::UtilityCamera::_2D )->snapshot();

        // drawText places the text inside viewport itself, in the pixels of the whole window that the 2D camera covers
        const vec2<U16> resolution = parent().platformContext().gfx().renderingResolution();
        GFX::EnqueueCommand<GFX::SetViewportCommand>( bufferInOut )->_viewport.set( 0,
                                                                                    0,
                                                                                    to_I32( resolution.width ),
                                                                                    to_I32( resolution.height ) );

        const GUIMap& elements = _guiElements[to_base( GUIType::GUI_TEXT )];

        // Keep the previous elements. clear() destroys their strings, so the next frame
        // copy-constructs every label and allocates again.
        TextElementBatch::BatchType& gathered = textBatch.data();
        size_t write = 0u;
        const auto appendElement = [&]( const TextElement& element )
        {
            if ( write == gathered.size() )
            {
                gathered.emplace_back();
            }
            // operator= copy-constructs each line at its current size and drops the reserved buffer.
            gathered[write].assignRetaining( element );
            ++write;
        };

        for ( const GUIMap::value_type& guiStackIterator : elements )
        {
            const GUIText& textLabel = static_cast<GUIText&>(*guiStackIterator.second.first);
            if ( textLabel.visible() && !textLabel.text().empty() )
            {
                appendElement( textLabel );
            }
        }

        {
            SharedLock<SharedMutex> r_lock( _guiStackLock );
            // scene specific
            const GUIMapPerScene::const_iterator it = _guiStack.find( _activeScene->getGUID() );
            if ( it != std::cend( _guiStack ) )
            {
                const auto& batch = it->second->updateAndGetText();
                for ( const TextElement& element : batch.data() )
                {
                    appendElement( element );
                }
            }
        }

        if ( gathered.size() > write )
        {
            gathered.resize( write );
        }

        if ( !textBatch.data().empty() )
        {
            drawText( textBatch, viewport, bufferInOut, memCmdInOut );
        }

        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
    }

    void GUI::drawWindowOverlay( GFXDevice& context, const Rect<I32>& windowViewport, GFX::CommandBuffer& bufferInOut )
    {
        if ( !_init || !_activeScene || _ceguiRenderer == nullptr )
        {
            return;
        }

        PROFILE_SCOPE_AUTO( Profiler::Category::GUI );

        context.drawTextureInViewport( Get( _renderTextureTarget->getAttachmentTex() )->getView(), //texture
                                       _renderTextureTarget->getSampler(),                         //sampler
                                       windowViewport,                                             //viewport
                                       false,                                                      //convertToSrgb
                                       false,                                                      //drawToDepthOnly
                                       true,                                                       //drawBlend
                                       bufferInOut );                                              //bufferInOut
    }

    void GUI::update( const U64 deltaTimeUS )
    {
        if ( !_init )
        {
            return;
        }

        PROFILE_SCOPE_AUTO( Profiler::Category::GUI );

        if ( _ceguiRenderer != nullptr )
        {
            _ceguiInput.update( deltaTimeUS );
            auto& ceguiSystem = CEGUI::System::getSingleton();
            ceguiSystem.injectTimePulse( Time::MicrosecondsToSeconds<F32>( deltaTimeUS ) );
            ceguiSystem.getDefaultGUIContext().injectTimePulse( Time::MicrosecondsToSeconds<F32>( deltaTimeUS ) );

            parent().platformContext().app().windowManager().requestTextInput( InputConsumerType::GUI, _ceguiInput.isEditBoxFocused() );
        }

        if ( _console )
        {
            _console->update( deltaTimeUS );
        }
    }

    bool GUI::frameStarted( [[maybe_unused]] const FrameEvent& evt )
    {
        if ( _fonsContext != nullptr)
        {
            if (_fonsContext->_fontRenderingBuffer)
            {
                _fonsContext->_fontRenderingBuffer->incQueue();
            }

            _fonsContext->_slots.reset();

            if ( _fonsContext->_bufferNeedsResize )
            {
                _fonsContext->_bufferNeedsResize = false;
                if ( _fonsContext->_bufferSizeFactor >= Config::Font::VERTEX_SLOTS_MAX )
                {
                    if ( !_fonsContext->_vertexRingMaxWarned )
                    {
                        _fonsContext->_vertexRingMaxWarned = true;
                        Console::warnfn( LOCALE_STR( "WARN_FONT_VERTEX_RING_FULL" ), _fonsContext->_bufferSizeFactor );
                    }
                }
                else
                {
                    _fonsContext->_bufferSizeFactor = std::min( _fonsContext->_bufferSizeFactor * 2u, Config::Font::VERTEX_SLOTS_MAX );
                    RefreshBufferSize( _fonsContext.get() );
                }
            }

            // Glyphs that did not fit were skipped last frame. Grow now, before any text of this frame is recorded.
            if ( _fonsContext->_atlasFull )
            {
                _fonsContext->_atlasFull = false;

                I32 width = 0;
                I32 height = 0;
                fonsGetAtlasSize( _fonsContext->_impl, &width, &height );
                const I32 size = NextFontAtlasSize( width );
                if ( size == width )
                {
                    if ( !_fonsContext->_atlasMaxWarned )
                    {
                        _fonsContext->_atlasMaxWarned = true;
                        Console::warnfn( LOCALE_STR( "WARN_FONT_ATLAS_FULL" ), width );
                    }
                }
                else if ( fonsExpandAtlas( _fonsContext->_impl, size, size ) == 0 )
                {
                    Console::errorfn( LOCALE_STR( "ERROR_FONT_INIT" ) );
                }
            }
        }

        return true;
    }

    ErrorCode GUI::init( PlatformContext& context )
    {
        if ( _init )
        {
            Console::d_errorfn( LOCALE_STR( "ERROR_GUI_DOUBLE_INIT" ) );
            return ErrorCode::GUI_INIT_ERROR;
        }


        _ceguiInput.init( parent().platformContext().config() );

        _console = std::make_unique<GUIConsole>( *this, context );

        GUIButton::soundCallback( [&context]( const Handle<AudioDescriptor>& sound )
                                  {
                                      context.sfx().playSound( sound );
                                  } );


        _fonsContext = std::make_unique<DVDFONSContext>();
        _fonsContext->_width = Config::Font::ATLAS_INITIAL_SIZE;
        _fonsContext->_parent = &context.gfx();

        FONSparams params;
        memset( &params, 0, sizeof params );
        params.width = _fonsContext->_width;
        params.height = Config::Font::ATLAS_INITIAL_SIZE;
        params.renderCreate = FONSRenderCreate;
        params.renderResize = []( void* userPtr, int width, int height )
        {
            const DVDFONSContext* dvd = (DVDFONSContext*)userPtr;
            return FONSResizeTexture( Get( dvd->_fontRenderingTexture ), width, height );
        };
        params.renderUpdate = []( void* userPtr, int* rect, const unsigned char* data )
        {
            const DVDFONSContext* dvd = (DVDFONSContext*)userPtr;
            Texture* texture = Get( dvd->_fontRenderingTexture );
            if ( texture == nullptr )
            {
                Console::errorfn( LOCALE_STR( "ERROR_FONT_INIT" ) );
                return;
            }

            const I32 w = rect[2] - rect[0];
            const I32 h = rect[3] - rect[1];

            const PixelAlignment pixelUnpackAlignment =
            {
                ._alignment = 1u,
                ._rowLength = to_size( texture->width() ),
                ._skipPixels = to_size( rect[0] ),
                ._skipRows = to_size( rect[1] )
            };

            texture->replaceData( {reinterpret_cast<const Divide::Byte*>(data), to_size( texture->width() ) * to_size( texture->height() ) }, vec3<U16>{rect[0], rect[1], 0}, vec3<U16>{w, h, 1u}, 0u, pixelUnpackAlignment );
        };
        params.renderDraw = []( void* userPtr, const FONSvert* verts, int nverts )
        {
            if (nverts <= 0)
            {
                return;
            }

            DVDFONSContext* dvd = (DVDFONSContext*)userPtr;
            if ( dvd->_fontRenderingTexture == INVALID_HANDLE<Texture> || !dvd->_fontRenderingBuffer || !dvd->_commandBuffer )
            {
                return;
            }

            U32 slot = 0u;
            if ( !dvd->_slots.take( dvd->_bufferSizeFactor, slot ) )
            {
                // Earlier draws of this frame still read the slots, so drop the rest of the frame and grow next frame
                dvd->_bufferNeedsResize = true;
                return;
            }

            const U32 elementOffset = slot * FONS_VERTEX_COUNT;

            const BufferLock lock = dvd->_fontRenderingBuffer->updateBuffer( elementOffset, nverts, (Divide::bufferPtr)verts );
            dvd->_memCmd->_bufferLocks.emplace_back( lock );

            GenericDrawCommand drawCmd
            {
                ._sourceBuffers = &dvd->_fontRenderingBuffer->_handle,
                ._cmd = 
                {
                    .vertexCount = to_U32(nverts),
                    .baseVertex = elementOffset
                },
                ._sourceBuffersCount = 1u
            };
            GFX::EnqueueCommand(*dvd->_commandBuffer, GFX::DrawCommand{MOV(drawCmd)});
            
        };
        params.renderDelete = [](void* userPtr)
        {
            DVDFONSContext* dvd = (DVDFONSContext*)userPtr;
            dvd->_fontRenderingBuffer.reset();
            DestroyResource(dvd->_fontRenderingTexture);
        };
        params.userPtr = _fonsContext.get();

        _fonsContext->_impl = fonsCreateInternal( &params );
        if ( _fonsContext->_impl == nullptr )
        {
            Console::errorfn( LOCALE_STR( "ERROR_FONT_INIT" ) );
            _fonsContext.reset();
            return ErrorCode::FONT_INIT_ERROR;
        }

        fonsSetErrorCallback( _fonsContext->_impl,
                              []( void* userPtr, const int error, [[maybe_unused]] const int value )
                              {
                                  if ( error == FONS_ATLAS_FULL )
                                  {
                                      static_cast<DVDFONSContext*>(userPtr)->_atlasFull = true;
                                  }
                              },
                              _fonsContext.get() );

        std::atomic_uint loadTasks = 0;
        {
            ShaderModuleDescriptor vertModule = {};
            vertModule._moduleType = ShaderType::VERTEX;
            vertModule._sourceFile = "ImmediateModeEmulation.glsl";
            vertModule._variant = "GUI";
            ShaderModuleDescriptor fragModule = {};
            fragModule._moduleType = ShaderType::FRAGMENT;
            fragModule._sourceFile = "ImmediateModeEmulation.glsl";
            fragModule._variant = "GUI";

            ResourceDescriptor<ShaderProgram> immediateModeShader( "ImmediateModeEmulationGUI" );
            immediateModeShader.waitForReady( true );
            ShaderProgramDescriptor& shaderDescriptor = immediateModeShader._propertyDescriptor;
            shaderDescriptor._modules.push_back( vertModule );
            shaderDescriptor._modules.push_back( fragModule );

            _textRenderShader = CreateResource( immediateModeShader, loadTasks );
            PipelineDescriptor descriptor = {};
            descriptor._shaderProgramHandle = _textRenderShader;
            descriptor._stateBlock = context.gfx().get2DStateBlock();
            descriptor._stateBlock._scissorTestEnabled = true;
            descriptor._primitiveTopology = PrimitiveTopology::TRIANGLES;
            descriptor._vertexFormat = CreateFontVertexFormat();

            BlendingSettings& blend = descriptor._blendStates._settings[0u];
            descriptor._blendStates._blendColour = DefaultColours::BLACK_U8;

            blend.enabled( true );
            blend.blendSrc( BlendProperty::SRC_ALPHA );
            blend.blendDest( BlendProperty::INV_SRC_ALPHA );
            blend.blendOp( BlendOperation::ADD );
            blend.blendSrcAlpha( BlendProperty::ONE );
            blend.blendDestAlpha( BlendProperty::ZERO );
            blend.blendOpAlpha( BlendOperation::COUNT );

            _textRenderPipeline = context.gfx().newPipeline( descriptor );

        }
        {
            ShaderModuleDescriptor vertModule = {};
            vertModule._moduleType = ShaderType::VERTEX;
            vertModule._sourceFile = "ImmediateModeEmulation.glsl";
            vertModule._variant = "CEGUI";
            ShaderModuleDescriptor fragModule = {};
            fragModule._moduleType = ShaderType::FRAGMENT;
            fragModule._sourceFile = "ImmediateModeEmulation.glsl";
            fragModule._variant = "CEGUI";


            ResourceDescriptor<ShaderProgram> ceguiShader( "CEGUIShader" );
            ceguiShader.waitForReady( true );

            ShaderProgramDescriptor& shaderDescriptor = ceguiShader._propertyDescriptor;
            shaderDescriptor._modules.push_back( fragModule );
            shaderDescriptor._modules.push_back( vertModule );
            _ceguiRenderShader = CreateResource( ceguiShader, loadTasks );
        }

        const Configuration::GUI& guiConfig = parent().platformContext().config().gui;
        if ( guiConfig.cegui.enabled )
        {
            const vec2<U16> renderSize = context.gfx().renderingResolution();
            const CEGUI::Sizef size( static_cast<float>(renderSize.width), static_cast<float>(renderSize.height) );
            _ceguiRenderer = &CEGUI::CEGUIRenderer::create( context.gfx(), _ceguiRenderShader, size );

            const string logFile = (Paths::g_logPath / "CEGUI.log").string();
            CEGUI::System::create( *_ceguiRenderer, nullptr, nullptr, nullptr, nullptr, "", logFile.c_str() );
            if constexpr ( Config::Build::IS_DEBUG_BUILD )
            {
                CEGUI::Logger::getSingleton().setLoggingLevel( CEGUI::Informative );
            }

            CEGUI::DefaultResourceProvider* rp = static_cast<CEGUI::DefaultResourceProvider*>(CEGUI::System::getSingleton().getResourceProvider());

            const CEGUI::String CEGUIInstallSharePath( (Paths::g_GUILocation.string() + Paths::g_pathSeparator).c_str() );
            rp->setResourceGroupDirectory( "schemes", CEGUIInstallSharePath + "schemes/" );
            rp->setResourceGroupDirectory( "imagesets", CEGUIInstallSharePath + "imagesets/" );
            rp->setResourceGroupDirectory( "fonts", CEGUIInstallSharePath + "fonts/" );
            rp->setResourceGroupDirectory( "layouts", CEGUIInstallSharePath + "layouts/" );
            rp->setResourceGroupDirectory( "looknfeels", CEGUIInstallSharePath + "looknfeel/" );
            rp->setResourceGroupDirectory( "lua_scripts", CEGUIInstallSharePath + "lua_scripts/" );
            rp->setResourceGroupDirectory( "schemas", CEGUIInstallSharePath + "xml_schemas/" );
            rp->setResourceGroupDirectory( "animations", CEGUIInstallSharePath + "animations/" );

            CEGUI::ImageManager::setImagesetDefaultResourceGroup( "imagesets" );
            CEGUI::Font::setDefaultResourceGroup( "fonts" );
            CEGUI::Scheme::setDefaultResourceGroup( "schemes" );
            CEGUI::WidgetLookManager::setDefaultResourceGroup( "looknfeels" );
            CEGUI::WindowManager::setDefaultResourceGroup( "layouts" );
            CEGUI::ScriptModule::setDefaultResourceGroup( "lua_scripts" );
            CEGUI::XMLParser* parser = CEGUI::System::getSingleton().getXMLParser();
            if ( parser->isPropertyPresent( "SchemaDefaultResourceGroup" ) )
            {
                parser->setProperty( "SchemaDefaultResourceGroup", "schemas" );
            }
            CEGUI::FontManager::getSingleton().createFromFile( "DejaVuSans-10.font" );
            CEGUI::FontManager::getSingleton().createFromFile( "DejaVuSans-12.font" );
            CEGUI::FontManager::getSingleton().createFromFile( "DejaVuSans-10-NoScale.font" );
            CEGUI::FontManager::getSingleton().createFromFile( "DejaVuSans-12-NoScale.font" );
            CEGUI::SchemeManager::getSingleton().createFromFile( (defaultGUIScheme() + ".scheme").c_str() );

            _renderTextureTarget = static_cast<CEGUI::DVDTextureTarget*>(_ceguiRenderer->createTextureTarget());
            _renderTextureTarget->declareRenderSize( size );

            _ceguiContext = &CEGUI::System::getSingleton().createGUIContext( *_renderTextureTarget );
            _rootSheet = CEGUI::WindowManager::getSingleton().createWindow( "DefaultWindow", "root_window" );
            _rootSheet->setMousePassThroughEnabled( true );
            _rootSheet->setUsingAutoRenderingSurface( false );
            _rootSheet->setPixelAligned( false );

            _ceguiContext->setRootWindow( _rootSheet );
            _ceguiContext->setDefaultTooltipType( (defaultGUIScheme() + "/Tooltip").c_str() );

            _console->createCEGUIWindow();
            CEGUI::System::getSingleton().notifyDisplaySizeChanged( size );
        }

        recreateDefaultMessageBox();

        _init = true;
        return ErrorCode::NO_ERR;
    }

    void GUI::recreateDefaultMessageBox()
    {
        _defaultMsgBox.reset();

        if ( _ceguiRenderer != nullptr )
        {
            _defaultMsgBox = std::make_unique<GUIMessageBox>( "AssertMsgBox",
                                                              "Assertion failure",
                                                              "Assertion failed with message: ",
                                                              int2( 0 ),
                                                              _context->rootSheet() );
        }
        g_assertMsgBox = _defaultMsgBox.get();
    }

    void GUI::destroy()
    {
        if ( _init )
        {

            _fonsContext.reset();
            _fonts.clear();

            Console::printfn( LOCALE_STR( "STOP_GUI" ) );
            _console.reset();
            _defaultMsgBox.reset();
            g_assertMsgBox = nullptr;

            {
                LockGuard<SharedMutex> w_lock( _guiStackLock );
                DIVIDE_ASSERT( _guiStack.empty() );
                for ( U8 i = 0; i < to_base( GUIType::COUNT ); ++i )
                {
                    for ( auto& [nameHash, entry] : _guiElements[i] )
                    {
                        delete entry.first;
                    }
                    _guiElements[i].clear();
                }
            }

            if ( _ceguiRenderer != nullptr )
            {
                parent().platformContext().app().windowManager().requestTextInput( InputConsumerType::GUI, false );

                try
                {
                    CEGUI::System::destroy();
                }
                catch ( ... )
                {
                    Console::d_errorfn( LOCALE_STR( "ERROR_CEGUI_DESTROY" ) );
                }
                CEGUI::CEGUIRenderer::destroy( *_ceguiRenderer );
                _ceguiRenderer = nullptr;
                _ceguiResolution = {};
            }

            DestroyResource(_textRenderShader);
            DestroyResource(_ceguiRenderShader);
            _init = false;
        }
    }

    void GUI::showDebugCursor( const bool state )
    {
        _showDebugCursor = state;

        if ( _rootSheet != nullptr )
        {
            _rootSheet->setMouseCursor( state ? "GWEN/Tree.Plus" : "" );
        }
    }

    void GUI::onResolutionChange( const SizeChangeParams& params )
    {
        if ( !params.isMainWindow )
        {
            return;
        }

        // As in GFXDevice::onResolutionChange: a minimised window reports no size
        const vec2<U16> resolution( params.width, params.height );
        if ( resolution.width < 1u || resolution.height < 1u || resolution == _ceguiResolution )
        {
            return;
        }

        if ( _ceguiRenderer != nullptr )
        {
            _ceguiResolution = resolution;

            const CEGUI::Sizef windowSize( params.width, params.height );
            // The GUI context draws into this target, not into the renderer's default one
            _renderTextureTarget->declareRenderSize( windowSize );
            CEGUI::System::getSingleton().notifyDisplaySizeChanged( windowSize );
            if ( _rootSheet )
            {
                const Rect<I32>& renderViewport = { 0, 0, params.width, params.height };
                _rootSheet->setSize( CEGUI::USize( CEGUI::UDim( 0.0f, to_F32( renderViewport.z ) ),
                                                   CEGUI::UDim( 0.0f, to_F32( renderViewport.w ) ) ) );
                _rootSheet->setPosition( CEGUI::UVector2( CEGUI::UDim( 0.0f, to_F32( renderViewport.x ) ),
                                                          CEGUI::UDim( 0.0f, to_F32( renderViewport.y ) ) ) );
            }
        }
    }

    void GUI::setCursorPosition( const I32 x, const I32 y )
    {
        if ( _ceguiRenderer != nullptr )
        {
            getCEGUIContext()->injectMousePosition( to_F32( x ), to_F32( y ) );
        }
    }

    bool GUI::isEditBoxFocused() const
    {
        return _ceguiInput.isEditBoxFocused();
    }

    void GUI::releaseEditBoxFocus()
    {
        _ceguiInput.releaseEditBoxFocus();
    }

    bool GUI::onKeyInternal( Input::KeyEvent& argInOut)
    {
        return _ceguiInput.onKey(argInOut);
    }

    bool GUI::onMouseMovedInternal( Input::MouseMoveEvent& argInOut)
    {
        return _ceguiInput.onMouseMoved(argInOut);
    }

    bool GUI::onMouseButtonInternal( Input::MouseButtonEvent& argInOut)
    {
        return _ceguiInput.onMouseButton(argInOut);
    }

    void GUI::onLockedOutMouseButton( Input::MouseButtonEvent& argInOut )
    {
        // CEGUI saw the press before the lock started; without the release the button stays held after it ends.
        if ( argInOut.pressedState() == Input::InputState::RELEASED )
        {
            auto ret = _ceguiInput.onMouseButton( argInOut );
            DIVIDE_UNUSED( ret );
        }
    }

    bool GUI::onLockedOutKey( Input::KeyEvent& argInOut )
    {
        return _ceguiInput.onLockedOutKey( argInOut );
    }

    bool GUI::onJoystickButtonInternal( Input::JoystickEvent& argInOut)
    {
        return _ceguiInput.onJoystickButton(argInOut);
    }

    bool GUI::onJoystickAxisMovedInternal( Input::JoystickEvent& argInOut)
    {
        return _ceguiInput.onJoystickAxisMoved(argInOut);
    }

    bool GUI::onJoystickPovMovedInternal( Input::JoystickEvent& argInOut)
    {
        return _ceguiInput.onJoystickPovMoved(argInOut);
    }

    bool GUI::onJoystickBallMovedInternal( Input::JoystickEvent& argInOut)
    {
        return _ceguiInput.onJoystickBallMoved(argInOut);
    }

    bool GUI::onJoystickRemapInternal( Input::JoystickEvent& argInOut)
    {
        return _ceguiInput.onJoystickRemap(argInOut);
    }

    bool GUI::onTextInputInternal( Input::TextInputEvent& argInOut)
    {
        return _ceguiInput.onTextInput(argInOut);
    }

    bool GUI::onTextEditInternal( [[maybe_unused]] Input::TextEditEvent& argInOut)
    {
        return false;
    }

    bool GUI::onDeviceAddOrRemoveInternal( [[maybe_unused]] Input::InputEvent& argInOut)
    {
        return false;
    }

    GUIElement* GUI::getSceneGUIElementImpl( const I64 sceneID, const U64 elementName, const GUIType type ) const
    {
        if ( sceneID != 0 )
        {
            SharedLock<SharedMutex> r_lock( _guiStackLock );
            const GUIMapPerScene::const_iterator it = _guiStack.find( sceneID );
            if ( it != std::cend( _guiStack ) )
            {
                return it->second->getGUIElement<GUIElement>( elementName );
            }
        }
        else
        {
            return GUIInterface::getGUIElementImpl( elementName, type );
        }

        return nullptr;
    }

    GUIElement* GUI::getSceneGUIElementImpl( const I64 sceneID, const I64 elementID, const GUIType type ) const
    {
        if ( sceneID != 0 )
        {
            SharedLock<SharedMutex> r_lock( _guiStackLock );
            const GUIMapPerScene::const_iterator it = _guiStack.find( sceneID );
            if ( it != std::cend( _guiStack ) )
            {
                return it->second->getGUIElement<GUIElement>( elementID );
            }
        }
        else
        {
            return GUIInterface::getGUIElementImpl( elementID, type );
        }

        return nullptr;
    }
    CEGUI::GUIContext* GUI::getCEGUIContext() noexcept
    {
        return _ceguiContext;
    }

    /// Try to find the requested font in the font cache. Load on cache miss.
    I32 GUI::getFont( const Str<64>& fontName )
    {
        if ( _fontCache.first.compare( fontName ) != 0 )
        {
            _fontCache.first = fontName;
            const U64 fontNameHash = _ID( fontName.c_str() );
            const auto& it = _fonts.find( fontNameHash );
            if ( it == std::cend( _fonts ) )
            {
                // Fonts are stored in the general asset directory -> in the GUI
                // subfolder -> in the fonts subfolder
                const string fontPath = (Paths::g_fontsPath / fontName.c_str()).string();
                // We use FontStash to load the font file
                _fontCache.second = fonsAddFont( _fonsContext->_impl, fontName.c_str(), fontPath.c_str());
                // If the font is invalid, inform the user, but map it anyway, to avoid
                // loading an invalid font file on every request
                if ( _fontCache.second == FONS_INVALID )
                {
                    Console::errorfn( LOCALE_STR( "ERROR_FONT_FILE" ), fontName.c_str() );
                }
                hashAlg::insert( _fonts, fontNameHash, _fontCache.second );

            }
            else
            {
                _fontCache.second = it->second;
            }
        }

        return _fontCache.second;
    }

};
