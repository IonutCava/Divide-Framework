

// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/NoneWrapper.h"

#include "Core/Headers/Application.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/File/Headers/FileManagement.h"

namespace Divide
{
    NONE_API::NONE_API( GFXDevice& context ) noexcept
        : _context( context )
    {
    }

    void NONE_API::idle( [[maybe_unused]] const bool fast ) noexcept
    {
    }

    bool NONE_API::queueBufferReadback( [[maybe_unused]] BufferReadbackRequest&& request ) noexcept
    {
        return false;
    }

    bool NONE_API::drawToWindow( [[maybe_unused]] DisplayWindow& window )
    {
        return true;
    }

    bool NONE_API::prepareFlushWindow( [[maybe_unused]] DisplayWindow& window )
    {
        return true;
    }

    bool NONE_API::flushWindow( DisplayWindow& window )
    {
        constexpr U64 LOGO_MOVE_INTERVAL_NS = Time::SecondsToNanoseconds<U64>( 3u );

        // The logo only shows that the program runs. Drawing it every frame would cost more than the simulation of a small scene
        const U64 nowNS = SDL_GetTicksNS();
        if ( _renderer == nullptr || (_lastLogoMoveNS != 0u && nowNS - _lastLogoMoveNS < LOGO_MOVE_INTERVAL_NS) )
        {
            return true;
        }
        _lastLogoMoveNS = nowNS;

        const F32 windowW = to_F32( window.getDimensions().width );
        const F32 windowH = to_F32( window.getDimensions().height );
        const F32 logoW = to_F32( _background->w );
        const F32 logoH = to_F32( _background->h );

        SDL_RenderClear( _renderer );
        if ( windowW <= logoW || windowH <= logoH )
        {
            SDL_RenderTexture( _renderer, _texture, nullptr, nullptr );
        }
        else
        {
            // Steps that scatter well without repeating. Random() would take numbers from a stream the simulation may use
            const D64 move = to_D64( _logoMoves++ );
            const F32 x = to_F32( std::fmod( move * 0.7548776662466927, 1.0 ) );
            const F32 y = to_F32( std::fmod( move * 0.5698402909980532, 1.0 ) );
            const SDL_FRect target{ x * (windowW - logoW), y * (windowH - logoH), logoW, logoH };
            SDL_RenderTexture( _renderer, _texture, nullptr, &target );
        }
        SDL_RenderPresent( _renderer );
        return true;
    }

    bool NONE_API::frameStarted()
    {
        return true;
    }

    bool NONE_API::frameEnded()
    {
        return true;
    }

    ErrorCode NONE_API::initRenderingAPI( [[maybe_unused]] I32 argc, [[maybe_unused]] char** argv, [[maybe_unused]] Configuration& config ) noexcept
    {
        DIVIDE_GPU_ASSERT( _renderer == nullptr );

        const DisplayWindow& window = *_context.context().app().windowManager().mainWindow();
        const string logoPath = (Paths::g_imagesLocation / "divideSplash.bmp").string();
        // SDL's own renderer, because the others would load a graphics driver
        _renderer = SDL_CreateRenderer( window.getRawWindow(), SDL_SOFTWARE_RENDERER );
        _background = _renderer != nullptr ? SDL_LoadBMP( logoPath.c_str() ) : nullptr;
        _texture = _background != nullptr ? SDL_CreateTextureFromSurface( _renderer, _background ) : nullptr;
        if ( _texture == nullptr )
        {
            Console::printfn( LOCALE_STR( "NO_LOGO_WITHOUT_RENDERING" ), SDL_GetError() );
            closeRenderingAPI();
            return ErrorCode::NO_ERR;
        }

        SDL_SetRenderDrawColor( _renderer,
                                DefaultColours::DIVIDE_BLUE_U8.r,
                                DefaultColours::DIVIDE_BLUE_U8.g,
                                DefaultColours::DIVIDE_BLUE_U8.b,
                                DefaultColours::DIVIDE_BLUE_U8.a );

        return ErrorCode::NO_ERR;
    }

    void NONE_API::closeRenderingAPI() noexcept
    {
        // createAPIInstance(None) alone is valid for CPU-side buffer construction in unit tests
        if ( _renderer == nullptr )
        {
            return;
        }

        SDL_DestroyTexture( _texture );
        SDL_DestroySurface( _background );
        SDL_DestroyRenderer( _renderer );
        _texture = nullptr;
        _background = nullptr;
        _renderer = nullptr;
    }

    bool NONE_API::flushCommand( [[maybe_unused]] GFX::CommandBase* cmd ) noexcept
    {
        return false;
    }

    void NONE_API::preFlushCommandBuffer( [[maybe_unused]] const Handle<GFX::CommandBuffer> commandBuffer )
    {
    }

    void NONE_API::postFlushCommandBuffer( [[maybe_unused]] const Handle<GFX::CommandBuffer> commandBuffer ) noexcept
    {
    }

    bool NONE_API::setViewportInternal( [[maybe_unused]] const Rect<I32>& newViewport ) noexcept
    {
        return true;
    } 
    
    bool NONE_API::setScissorInternal( [[maybe_unused]] const Rect<I32>& newScissor ) noexcept
    {
        return true;
    }

    void NONE_API::setFrontFaceFlipped( [[maybe_unused]] const bool flipped ) noexcept
    {
    }

    void NONE_API::onThreadCreated( [[maybe_unused]] const size_t threadIndex, [[maybe_unused]] const std::thread::id& threadID ) noexcept
    {
    }

    bool NONE_API::bindShaderResources( [[maybe_unused]] const DescriptorSetEntries& descriptorSetEntries )
    {
        return true;
    }

    void NONE_API::initDescriptorSets()
    {

    }

    RenderTarget_uptr NONE_API::newRenderTarget( const RenderTargetDescriptor& descriptor ) const
    {
        return std::make_unique<noRenderTarget>( _context, descriptor );
    }

    GPUBuffer_uptr NONE_API::newGPUBuffer( U32 ringBufferLength, const std::string_view name ) const
    {
        return std::make_unique<noGPUBuffer>( _context, ringBufferLength, name );
    }

    ShaderBuffer_uptr NONE_API::newShaderBuffer( const ShaderBufferDescriptor& descriptor ) const
    {
        return std::make_unique<noUniformBuffer>( _context, descriptor );
    }

    bool noTexture::loadInternal()
    {
        // Without a started backend this class stands in for a real texture, for example in tests of image loading
        if ( _context.canRender() )
        {
            return Texture::loadInternal();
        }

        if ( _loadedFromFile )
        {
            DIVIDE_UNUSED( prepareTextureData( vec3<U16>( 1u ), _descriptor._layerCount, true ) );
        }
        return true;
    }

} //namespace Divide
