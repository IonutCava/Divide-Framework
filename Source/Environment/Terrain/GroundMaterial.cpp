// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/GroundMaterial.h"

#include "Headers/TerrainFolder.h"

#include "EngineConfig.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Utility/Headers/ImageTools.h"
#include "Utility/Headers/Localization.h"

namespace Divide
{
    namespace
    {
        // FindImage finds them with either extension
        constexpr const char* COLOUR_FILE = "Albedo_roughness.png";
        constexpr const char* NORMAL_FILE = "Normal.jpg";
        constexpr const char* HEIGHT_FILE = "Displacement.png";

        using FolderFiles = vector<vector<TerrainFile>>; ///< One list for each folder

        template<typename T>
        struct TileImage
        {
            vector<T> _pixels; ///< RGBA8 or grey 16-bit. Empty without a file
            U16       _side = 0u;
        };

        template<typename T>
        [[nodiscard]] bool LoadTile( const string& file, TileImage<T>& imageOut, string& errorOut )
        {
            if ( file.empty() )
            {
                return true;
            }

            const ResourcePath path{ file };
            U16                height = 0u;
            bool               loaded = false;
            if constexpr ( std::is_same_v<T, U16> )
            {
                loaded = ImageTools::LoadGrey16( path, imageOut._pixels, imageOut._side, height );
            }
            else
            {
                const FileNameAndPath source = splitPathToNameAndLocation( path );
                loaded = ImageTools::LoadRGBA8( source._path, source._fileName, imageOut._pixels, imageOut._side, height );
            }
            if ( !loaded )
            {
                errorOut = Util::StringFormat( LOCALE_TEXT( "EDITOR_GROUND_ERR_READ_IMAGE" ), file );
                return false;
            }
            if ( imageOut._side != height )
            {
                errorOut = Util::StringFormat( LOCALE_TEXT( "EDITOR_GROUND_ERR_IMAGE_SHAPE" ), file, imageOut._side, height );
                return false;
            }
            return true;
        }

        [[nodiscard]] U8 ToGrey8( const U16 value ) noexcept
        {
            return to_U8( ( value + 128u ) / 257u );
        }

        [[nodiscard]] bool AddColour( const GroundMaterialSettings& settings, const std::span<const GroundMaterialFolder> folders, FolderFiles& filesOut, string& errorOut )
        {
            TileImage<U8>  colour;
            TileImage<U16> roughness;
            if ( !LoadTile( settings._colourFile, colour, errorOut ) || !LoadTile( settings._roughnessFile, roughness, errorOut ) )
            {
                return false;
            }

            const U8 plainRoughness = to_U8( std::lround( std::clamp( settings._roughness, 0.f, 1.f ) * to_F32( U8_MAX ) ) );
            for ( size_t i = 0u; i < folders.size(); ++i )
            {
                const U16         side   = folders[i]._side;
                vector<U8>        pixels = ImageTools::ResizeTileRGBA8( colour._pixels, colour._side, side, true );
                const vector<U16> alpha  = roughness._pixels.empty() ? vector<U16>{} : ImageTools::ResizeTileGrey16( roughness._pixels, roughness._side, side );
                if ( alpha.empty() && !roughness._pixels.empty() )
                {
                    pixels.clear(); // No image is an error, a wrong one isn't seen
                }
                for ( size_t pixel = 0u; pixel < pixels.size() / 4u; ++pixel )
                {
                    pixels[pixel * 4u + 3u] = alpha.empty() ? plainRoughness : ToGrey8( alpha[pixel] );
                }
                filesOut[i].push_back( { ._name = COLOUR_FILE, ._bytes = ImageTools::EncodeRGBA8PNG( pixels, side, side ) } );
            }
            return true;
        }

        [[nodiscard]] bool AddNormal( const GroundMaterialSettings& settings, const std::span<const GroundMaterialFolder> folders, FolderFiles& filesOut, string& errorOut )
        {
            TileImage<U8> normal;
            if ( !LoadTile( settings._normalFile, normal, errorOut ) )
            {
                return false;
            }
            if ( normal._pixels.empty() )
            {
                normal._pixels = { 128u, 128u, U8_MAX, U8_MAX };
                normal._side   = 1u;
            }

            const F32 greenSign = settings._isGreenDown ? -1.f : 1.f;
            for ( size_t i = 0u; i < folders.size(); ++i )
            {
                const U16  side   = folders[i]._side;
                vector<U8> pixels = ImageTools::ResizeTileRGBA8( normal._pixels, normal._side, side, false );
                for ( size_t pixel = 0u; pixel < pixels.size(); pixel += 4u )
                {
                    float3 direction( to_F32( pixels[pixel] ) - 127.5f, ( to_F32( pixels[pixel + 1u] ) - 127.5f ) * greenSign, to_F32( pixels[pixel + 2u] ) - 127.5f );
                    direction.normalize();
                    for ( size_t channel = 0u; channel < 3u; ++channel )
                    {
                        pixels[pixel + channel] = to_U8( std::lround( ( direction[channel] + 1.f ) * 127.5f ) );
                    }
                }
                filesOut[i].push_back( { ._name = NORMAL_FILE, ._bytes = ImageTools::EncodeRGBA8JPG( pixels, side, side ) } );
            }
            return true;
        }

        /// Moves the average to the middle without losing the highest or lowest parts
        void CentreHeights( vector<U16>& heights ) noexcept
        {
            constexpr D64 MIDDLE = U16_MAX * 0.5;

            U64 sum = 0u;
            for ( const U16 height : heights )
            {
                sum += height;
            }
            const auto [lowest, highest] = std::ranges::minmax( heights );
            const D64 average            = to_D64( sum ) / to_D64( heights.size() );
            const D64 reach              = std::max( to_D64( highest ) - average, average - to_D64( lowest ) );
            const D64 scale              = reach > MIDDLE ? MIDDLE / reach : 1.0;
            for ( U16& height : heights )
            {
                height = to_U16( std::lround( std::clamp( MIDDLE + ( to_D64( height ) - average ) * scale, 0.0, to_D64( U16_MAX ) ) ) );
            }
        }

        [[nodiscard]] bool AddHeight( const GroundMaterialSettings& settings, const std::span<const GroundMaterialFolder> folders, FolderFiles& filesOut, string& errorOut )
        {
            TileImage<U16> height;
            if ( !LoadTile( settings._heightFile, height, errorOut ) )
            {
                return false;
            }
            if ( height._pixels.empty() )
            {
                height._pixels = { U16_ZERO };
                height._side   = 1u;
            }
            CentreHeights( height._pixels );

            for ( size_t i = 0u; i < folders.size(); ++i )
            {
                const U16         side    = folders[i]._side;
                const vector<U16> resized = ImageTools::ResizeTileGrey16( height._pixels, height._side, side );
                vector<U8>        pixels( resized.size() );
                std::ranges::transform( resized, pixels.begin(), ToGrey8 );
                filesOut[i].push_back( { ._name = HEIGHT_FILE, ._bytes = ImageTools::EncodeGrey8PNG( pixels, side, side ) } );
            }
            return true;
        }

        /// Empty if the material has no such image
        [[nodiscard]] ResourcePath FindImage( const ResourcePath& location, const std::string_view material, const std::string_view image, const std::string_view usualExtension )
        {
            const std::string_view otherExtension = usualExtension == "png" ? "jpg" : "png";
            for ( const std::string_view extension : { usualExtension, otherExtension } )
            {
                ResourcePath file = ResourcePath{ material } / Util::StringFormat( "{}.{}", image, extension );
                if ( fileExists( location / file ) )
                {
                    return file;
                }
            }
            return {};
        }
    }

    const char* GroundMaterialProblem( const GroundMaterialSettings& settings )
    {
        return settings._colourFile.empty() ? LOCALE_TEXT( "EDITOR_GROUND_PROBLEM_NO_COLOUR" ) : nullptr;
    }

    const char* GroundMaterialNameProblem( const std::string_view name )
    {
        if ( Util::CompareIgnoreCase( name, "none" ) )
        {
            return LOCALE_TEXT( "EDITOR_GROUND_PROBLEM_NAME_NONE" );
        }
        for ( const ResourcePath& location : { Paths::g_climatesLowResLocation, Paths::g_climatesMedResLocation, Paths::g_climatesHighResLocation } )
        {
            if ( const char* problem = FolderNameProblem( name, SubfolderNames( location ) ); problem != nullptr )
            {
                return problem;
            }
        }
        return nullptr;
    }

    vector<GroundMaterialFolder> GroundMaterialFolders( const std::string_view name )
    {
        // GroundMaterialNames looks for the colour of the last one, which is written last
        return {
            { ._path = Paths::g_climatesHighResLocation / name, ._side = Config::Terrain::GROUND_IMAGE_SIDES[2] },
            { ._path = Paths::g_climatesMedResLocation / name, ._side = Config::Terrain::GROUND_IMAGE_SIDES[1] },
            { ._path = Paths::g_climatesLowResLocation / name, ._side = Config::Terrain::GROUND_IMAGE_SIDES[0] },
        };
    }

    bool WriteGroundMaterial( const GroundMaterialSettings& settings, const std::span<const GroundMaterialFolder> folders, string& errorOut )
    {
        if ( const char* problem = GroundMaterialProblem( settings ) )
        {
            errorOut = problem;
            return false;
        }
        for ( const GroundMaterialFolder& folder : folders )
        {
            if ( pathExists( folder._path ) )
            {
                errorOut = Util::StringFormat( LOCALE_TEXT( "EDITOR_TERRAIN_ERR_EXISTS" ), folder._path.string() );
                return false;
            }
        }

        FolderFiles files( folders.size() );
        if ( !AddNormal( settings, folders, files, errorOut ) || !AddHeight( settings, folders, files, errorOut ) || !AddColour( settings, folders, files, errorOut ) )
        {
            return false;
        }

        for ( const vector<TerrainFile>& folderFiles : files )
        {
            const auto failed = std::ranges::find_if( folderFiles, []( const TerrainFile& file ) { return file._bytes.empty(); } );
            if ( failed != folderFiles.end() )
            {
                errorOut = Util::StringFormat( LOCALE_TEXT( "EDITOR_TERRAIN_ERR_MAKE_IMAGE" ), failed->_name );
                return false;
            }
        }

        for ( size_t i = 0u; i < folders.size(); ++i )
        {
            const bool isNew = createNewDirectory( folders[i]._path );
            if ( isNew && SwapTerrainFiles( folders[i]._path, files[i], errorOut ) )
            {
                continue;
            }
            if ( !isNew )
            {
                errorOut = Util::StringFormat( LOCALE_TEXT( "EDITOR_TERRAIN_ERR_CREATE_FOLDER" ), folders[i]._path.string() );
            }
            for ( const GroundMaterialFolder& folder : folders.first( isNew ? i + 1u : i ) )
            {
                const FileError removed = removeDirectory( folder._path );
                DIVIDE_UNUSED( removed );
            }
            return false;
        }
        return true;
    }

    vector<string> GroundMaterialNames()
    {
        return GroundMaterialNames( Paths::g_climatesLowResLocation );
    }

    vector<string> GroundMaterialNames( const ResourcePath& location )
    {
        vector<string> names = SubfolderNames( location );
        dvd_erase_if( names, [&location]( const string& name ) { return FindImage( location, name, "Albedo_roughness", "png" ).empty(); } );
        return names;
    }

    ResourcePath GroundImage( const ResourcePath& location, const std::string_view material, const std::string_view image, const std::string_view usualExtension )
    {
        constexpr std::string_view FALLBACK = "std_default";

        for ( const std::string_view folder : { material, FALLBACK } )
        {
            if ( ResourcePath file = FindImage( location, folder, image, usualExtension ); !file.empty() )
            {
                return file;
            }
        }
        return ResourcePath{ FALLBACK } / Util::StringFormat( "{}.{}", image, usualExtension );
    }
}
