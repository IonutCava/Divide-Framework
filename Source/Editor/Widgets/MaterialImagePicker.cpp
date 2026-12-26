// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/MaterialImagePicker.h"

#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Platform/File/Headers/FileManagement.h"

#include <ranges>

namespace Divide
{
    namespace
    {
        constexpr const char* IMAGE_EXTENSIONS = "png;jpg;jpeg;tga;bmp;dds";
        constexpr std::array IMAGE_FILTERS = { FileDialogFilter{ "Textures", IMAGE_EXTENSIONS } };
        constexpr const char* LOAD_PROBLEM = "The texture couldn't be loaded";

        [[nodiscard]] bool IsImage( const ResourcePath& file )
        {
            return std::ranges::any_of( std::views::split( std::string_view{ IMAGE_EXTENSIONS }, ';' ), [&file]( const auto extension )
            {
                return hasExtension( file, std::string_view{ extension } );
            } );
        }

        [[nodiscard]] bool HoldsColour( const TextureSlot slot ) noexcept
        {
            return slot == TextureSlot::UNIT0 || slot == TextureSlot::UNIT1 || slot == TextureSlot::SPECULAR || slot == TextureSlot::EMISSIVE;
        }

        [[nodiscard]] FileError FindOrImport( const ResourcePath& file, FileNameAndPath& assetOut )
        {
            const std::filesystem::path path = file.fileSystemPath().is_relative() ? file.fileSystemPath()
                                                                                   : file.getRelative( getWorkingDirectory() ).fileSystemPath();
            string name = file.fileSystemPath().filename().string().c_str();
            const bool isAsset = !path.empty() && ( *path.begin() == Paths::g_assetsLocation.fileSystemPath() || *path.begin() == Paths::g_projectsLocation.fileSystemPath() );
            // A comma in a texture's name separates the layers of an array
            if ( isAsset && !name.contains( ',' ) )
            {
                assetOut._fileName = name;
                assetOut._path = ResourcePath{ path.parent_path() };
                return fileExists( file ) ? FileError::NONE : FileError::FILE_NOT_FOUND;
            }

            std::ranges::replace( name, ',', '_' );
            const FileError error = copyFileIntoFolder( file, Paths::g_texturesLocation, name );
            assetOut._fileName = name;
            assetOut._path = Paths::g_texturesLocation;
            return error;
        }

        void Release( const MaterialImagePicker::Image& image )
        {
            Handle<Texture> texture = image._texture;
            const ResourceState state = ResourceCache::Inspect( texture )._state;
            // The cache lets go of a failed texture itself, but only for whoever started the load
            if ( state == ResourceState::RES_LOADED || ( image._wasInCache && state != ResourceState::RES_UNKNOWN ) )
            {
                DestroyResource( texture );
            }
        }
    }

    void MaterialImagePicker::browse( SDL_Window* parent, const Image& target )
    {
        _dialogTarget = target;
        ResourcePath startFolder = Paths::g_texturesLocation;
        const FileError error = getAbsolutePath( Paths::g_texturesLocation, startFolder );
        DIVIDE_UNUSED( error );
        _dialog.open( parent, "Choose texture", startFolder, IMAGE_FILTERS );
    }

    void MaterialImagePicker::load( const ResourcePath& file, const Image& target )
    {
        FileNameAndPath asset;
        if ( !IsImage( file ) )
        {
            _problem = "Choose a PNG, JPEG, TGA, BMP or DDS image";
            return;
        }
        if ( FindOrImport( file, asset ) != FileError::NONE )
        {
            _problem = "The image couldn't be read, or copied to the project";
            return;
        }

        // The last choice for a slot wins, whatever finishes first
        for ( Image& image : _loading )
        {
            if ( image._nodeGUID == target._nodeGUID && image._slot == target._slot )
            {
                image._nodeGUID = -1;
            }
        }

        const TextureDescriptor settings = Get( target._material )->textureDescriptor( target._slot, HoldsColour( target._slot ) );
        ResourceDescriptor<Texture> descriptor{ asset._fileName, settings };
        descriptor.assetName( asset._fileName );
        descriptor.assetLocation( asset._path );
        descriptor.waitForReady( false );
        Image image = target;
        image._replaced = Get( target._material )->getTexture( target._slot );
        image._texture = CreateResource( descriptor, image._wasInCache, _openLoads );
        if ( image._texture == INVALID_HANDLE<Texture> )
        {
            _problem = LOAD_PROBLEM;
            return;
        }
        _loading.push_back( image );
    }

    std::optional<MaterialImagePicker::Image> MaterialImagePicker::takeLoaded()
    {
        if ( _dialog.takeFailure() )
        {
            _problem = "The system's file dialog can't open. Drag a texture from the Content Explorer instead";
        }
        if ( const ResourcePath file = _dialog.takeSelection(); !file.empty() )
        {
            if ( ResourceCache::Inspect( _dialogTarget._material )._state == ResourceState::RES_LOADED )
            {
                load( file, _dialogTarget );
            }
        }

        const auto it = std::ranges::find_if( _loading, [this]( const Image& image ) { return !isStillLoading( image._texture ); } );
        if ( it == _loading.end() )
        {
            return std::nullopt;
        }
        const Image image = *it;
        _loading.erase( it );
        if ( ResourceCache::Inspect( image._texture )._state == ResourceState::RES_LOADED )
        {
            return image;
        }
        Release( image );
        _problem = LOAD_PROBLEM;
        return std::nullopt;
    }

    const char* MaterialImagePicker::takeProblem() noexcept
    {
        return std::exchange( _problem, nullptr );
    }

    bool MaterialImagePicker::isDialogOpen() const noexcept
    {
        return _dialog.isOpen();
    }

    bool MaterialImagePicker::isLoading( const I64 nodeGUID, const TextureSlot slot ) const noexcept
    {
        return std::ranges::any_of( _loading, [nodeGUID, slot]( const Image& image ) { return image._nodeGUID == nodeGUID && image._slot == slot; } );
    }

    void MaterialImagePicker::clear()
    {
        for ( const Image& image : _loading )
        {
            // The loading task still writes to the texture, so it can't be destroyed yet
            while ( isStillLoading( image._texture ) )
            {
                PlatformContextIdleCall();
                std::this_thread::yield();
            }
            Release( image );
        }
        _loading.clear();
        _dialogTarget = {};
    }

    bool MaterialImagePicker::isStillLoading( const Handle<Texture> texture ) const
    {
        switch ( ResourceCache::Inspect( texture )._state )
        {
            case ResourceState::RES_LOADED:
            case ResourceState::RES_UNKNOWN: return false;
            case ResourceState::RES_THREAD_LOAD_FAILED:
            case ResourceState::RES_LOAD_FAILED: return _openLoads.load() > 0u;
            default: return true;
        }
    }
} //namespace Divide
