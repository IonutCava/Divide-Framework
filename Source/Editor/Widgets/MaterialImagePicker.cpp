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
        constexpr std::array IMAGE_FILTERS = { FileDialogFilter{ "Images", IMAGE_EXTENSIONS } };
        constexpr const char* LOAD_PROBLEM = "The image couldn't be loaded";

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
            const bool insideProject = !path.empty() && *path.begin() != "..";
            // A comma in a texture's name separates the layers of an array
            if ( insideProject && !name.contains( ',' ) )
            {
                assetOut._fileName = name;
                assetOut._path = ResourcePath{ path.parent_path().generic_string() }; // Scenes save it, and may be opened on another platform
                return fileExists( file ) ? FileError::NONE : FileError::FILE_NOT_FOUND;
            }

            std::ranges::replace( name, ',', '_' );
            const FileError error = copyFileIntoFolder( file, Paths::g_texturesLocation, name );
            assetOut._fileName = name;
            assetOut._path = Paths::g_texturesLocation;
            return error;
        }

        [[nodiscard]] bool IsStillLoading( const Handle<Texture> texture )
        {
            const ResourceState state = ResourceCache::Inspect( texture )._state;
            // A texture that fails to load leaves the cache
            return state != ResourceState::RES_LOADED && state != ResourceState::RES_UNKNOWN;
        }
    }

    void MaterialImagePicker::browse( SDL_Window* parent, const Image& target )
    {
        _dialogTarget = target;
        ResourcePath startFolder = Paths::g_texturesLocation;
        const FileError error = getAbsolutePath( Paths::g_texturesLocation, startFolder );
        DIVIDE_UNUSED( error );
        _dialog.open( parent, "Choose image", startFolder, IMAGE_FILTERS );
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
        image._texture = CreateResource( descriptor );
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
            _problem = "The system's file dialog can't open. Drag an image from the Content Explorer instead";
        }
        if ( const ResourcePath file = _dialog.takeSelection(); !file.empty() )
        {
            if ( ResourceCache::Inspect( _dialogTarget._material )._state == ResourceState::RES_LOADED )
            {
                load( file, _dialogTarget );
            }
        }

        const auto failed = []( const Image& image ) { return ResourceCache::Inspect( image._texture )._state == ResourceState::RES_UNKNOWN; };
        if ( erase_if( _loading, failed ) > 0u )
        {
            _problem = LOAD_PROBLEM;
        }

        const auto it = std::ranges::find_if( _loading, []( const Image& image ) { return !IsStillLoading( image._texture ); } );
        if ( it == _loading.end() )
        {
            return std::nullopt;
        }
        const Image image = *it;
        _loading.erase( it );
        return image;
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
        for ( Image& image : _loading )
        {
            // The loading task still writes to the texture, so it can't be destroyed yet
            while ( IsStillLoading( image._texture ) )
            {
                PlatformContextIdleCall();
                std::this_thread::yield();
            }
            if ( ResourceCache::Inspect( image._texture )._state == ResourceState::RES_LOADED )
            {
                DestroyResource( image._texture );
            }
        }
        _loading.clear();
        _dialogTarget = {};
    }
} //namespace Divide
