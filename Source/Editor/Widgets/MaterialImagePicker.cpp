// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/MaterialImagePicker.h"

#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Editor/Headers/Utils.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Threading/Headers/Task.h"
#include "Utility/Headers/ImageTools.h"

namespace Divide
{
    namespace
    {
        constexpr std::array IMAGE_FILTERS = { FileDialogFilter{ "Textures", Util::IMAGE_FILE_EXTENSIONS } };
        constexpr const char* READ_PROBLEM = "The image couldn't be read, or copied to the project";
        constexpr const char* LOAD_PROBLEM = "The texture couldn't be loaded";

        [[nodiscard]] bool HoldsColour( const TextureSlot slot ) noexcept
        {
            return slot == TextureSlot::UNIT0 || slot == TextureSlot::UNIT1 || slot == TextureSlot::SPECULAR || slot == TextureSlot::EMISSIVE;
        }

        /// Nothing if the file has to be copied to the project first. An absolute path makes it wait for the disk or the network
        [[nodiscard]] std::optional<FileNameAndPath> FindAsset( const ResourcePath& file )
        {
            const std::filesystem::path path = file.fileSystemPath().is_relative() ? file.fileSystemPath()
                                                                                   : file.getRelative( getWorkingDirectory() ).fileSystemPath();
            const string name = path.filename().string().c_str();
            const bool isAsset = !path.empty() && ( *path.begin() == Paths::g_assetsLocation.fileSystemPath() || *path.begin() == Paths::g_projectsLocation.fileSystemPath() );
            // A comma in a texture's name separates the layers of an array
            if ( !isAsset || name.contains( ',' ) )
            {
                return std::nullopt;
            }
            return FileNameAndPath{ ._fileName = name, ._path = ResourcePath{ path.parent_path() } };
        }

        /// Decodes the whole file
        [[nodiscard]] bool IsReadable( PlatformContext& context, const FileNameAndPath& file )
        {
            ImageTools::ImageData image;
            return hasExtension( file._fileName, Paths::Textures::g_ddsExtension ) ? image.loadFromFile( context, false, 0u, 0u, file._path, file._fileName )
                                                                                   : image.loadUncooked( false, 0u, 0u, file._path, file._fileName );
        }

        [[nodiscard]] FileError CopyToProject( PlatformContext& context, const ResourcePath& file, FileNameAndPath& assetOut )
        {
            string name = file.fileSystemPath().filename().string().c_str();
            std::ranges::replace( name, ',', '_' );
            bool isNew = false;
            const FileError error = copyFileIntoFolder( file, Paths::g_texturesLocation, name, isNew );
            assetOut = FileNameAndPath{ ._fileName = name, ._path = Paths::g_texturesLocation };
            // Another program may still be writing the original, so only the copy tells
            if ( error != FileError::NONE || IsReadable( context, assetOut ) )
            {
                return error;
            }
            if ( isNew )
            {
                auto ret = deleteFile( assetOut._path, assetOut._fileName );
                DIVIDE_UNUSED( ret );
            }
            return FileError::FILE_READ_ERROR;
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

    /// Shared with the task that finds or copies the file, which goes on if nobody waits for it any more
    struct MaterialImagePicker::Import
    {
        Image _target;
        ResourcePath _file;
        FileNameAndPath _asset;
        FileError _error{ FileError::NONE };
        std::atomic_bool _done{ false };
    };

    MaterialImagePicker::MaterialImagePicker( PlatformContext& context )
        : _context( context )
    {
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
        if ( !Util::IsImageFile( file ) )
        {
            _problem = "Choose a PNG, JPEG, TGA, BMP or DDS image";
            return;
        }

        // Paths from the Content Explorer are relative
        const std::optional<FileNameAndPath> asset = file.fileSystemPath().is_relative() ? FindAsset( file ) : std::nullopt;
        if ( asset.has_value() && !fileExists( file ) )
        {
            _problem = READ_PROBLEM;
            return;
        }

        // The last choice for a slot wins, whatever finishes first
        const auto giveUp = [&target]( Image& image )
        {
            if ( image._nodeGUID == target._nodeGUID && image._slot == target._slot )
            {
                image._nodeGUID = -1;
            }
        };
        std::ranges::for_each( _loading, giveUp );
        std::ranges::for_each( _imports, [&giveUp]( const auto& import ) { giveUp( import->_target ); } );

        Image wanted = target;
        wanted._slotRevision = Get( target._material )->getTextureInfo( target._slot )._revision;
        if ( asset.has_value() )
        {
            startLoading( *asset, wanted );
            return;
        }

        const std::shared_ptr<Import>& import = _imports.emplace_back( std::make_shared<Import>() );
        import->_target = wanted;
        import->_file = file;
        _context.taskPool( TaskPoolType::ASSET_LOADER ).enqueue(
            *CreateTask( [import, &context = _context]( const Task& )
            {
                if ( const std::optional<FileNameAndPath> found = FindAsset( import->_file ) )
                {
                    import->_asset = *found;
                    import->_error = fileExists( import->_file ) ? FileError::NONE : FileError::FILE_NOT_FOUND;
                }
                else
                {
                    import->_error = CopyToProject( context, import->_file, import->_asset );
                }
                import->_done.store( true, std::memory_order_release );
            } ),
            TaskPriority::DONT_CARE_NO_IDLE );
    }

    void MaterialImagePicker::startLoading( const FileNameAndPath& asset, const Image& target )
    {
        const TextureDescriptor settings = Get( target._material )->textureDescriptor( target._slot, HoldsColour( target._slot ) );
        ResourceDescriptor<Texture> descriptor{ asset._fileName, settings };
        descriptor.assetName( asset._fileName );
        descriptor.assetLocation( asset._path );
        descriptor.waitForReady( false );
        Image image = target;
        image._texture = CreateResource( descriptor, image._wasInCache, _openLoads );
        if ( image._texture == INVALID_HANDLE<Texture> )
        {
            _problem = LOAD_PROBLEM;
            return;
        }
        _loading.push_back( image );
    }

    void MaterialImagePicker::finishImports()
    {
        erase_if( _imports, [this]( const std::shared_ptr<Import>& import )
        {
            if ( !import->_done.load( std::memory_order_acquire ) )
            {
                return false;
            }

            const Image& target = import->_target;
            const bool isWanted = target._nodeGUID != -1 && ResourceCache::Inspect( target._material )._state == ResourceState::RES_LOADED;
            if ( isWanted && import->_error == FileError::NONE )
            {
                startLoading( import->_asset, target );
            }
            else if ( isWanted )
            {
                _problem = READ_PROBLEM;
            }
            return true;
        } );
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

        finishImports();
        const auto it = std::ranges::find_if( _loading, [this]( const Image& image ) { return !isStillLoading( image._texture ); } );
        if ( it == _loading.end() )
        {
            return std::nullopt;
        }
        const Image image = *it;
        _loading.erase( it );
        if ( ResourceCache::Inspect( image._texture )._state == ResourceState::RES_LOADED && !Get( image._texture )->isPlaceholder() )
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
        const auto isFor = [nodeGUID, slot]( const Image& image ) { return image._nodeGUID == nodeGUID && image._slot == slot; };
        return std::ranges::any_of( _loading, isFor ) ||
               std::ranges::any_of( _imports, [&isFor]( const auto& import ) { return isFor( import->_target ); } );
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
        _imports.clear();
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
