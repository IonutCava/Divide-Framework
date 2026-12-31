// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/TerrainFolder.h"

#include "Headers/TerrainDescriptor.h"

#include "Platform/File/Headers/FileManagement.h"
#include "Utility/Headers/ImageTools.h"
#include "Utility/Headers/Localization.h"

namespace Divide
{
    namespace
    {
        constexpr const char*                DESCRIPTOR_FILE     = "descriptor.xml";
        constexpr const char*                ALPHA_MAPS_FILE     = "alpha_maps.xml";
        constexpr const char*                HEIGHT_SAMPLES_FILE = "heightfield.raw";
        constexpr const char*                HEIGHT_TEXTURE_FILE = "heightfield.png";
        constexpr std::array<const char*, 4> CHANNEL_NAMES       = { "red", "green", "blue", "alpha" };
        constexpr size_t                     MAX_NAME_LENGTH     = 48u;

        struct BlendImage
        {
            vector<U8> _pixels; ///< RGBA8
            U16        _width   = 0u;
            U16        _height  = 0u;
            bool       _changed = false;
        };

        [[nodiscard]] vector<Byte> ToBytes( const std::span<const Byte> bytes )
        {
            return vector<Byte>( bytes.data(), bytes.data() + bytes.size() );
        }

        [[nodiscard]] vector<Byte> ToBytes( const std::string_view text )
        {
            return ToBytes( std::as_bytes( std::span{ text.data(), text.size() } ) );
        }

        void SetNumber( const XML::Node& node, const std::string_view attribute, const F32 value )
        {
            node.setAttribute( attribute, std::string_view{ Util::StringFormat( "{}", value ) } );
        }

        /// A terrain can name a file of another terrain, also through a link
        [[nodiscard]] bool IsInFolder( const ResourcePath& folder, const string& file )
        {
            ResourcePath root;
            ResourcePath path;
            if ( getCanonicalPath( folder, root ) != FileError::NONE || getCanonicalPath( folder / file, path ) != FileError::NONE )
            {
                return false;
            }
            const std::filesystem::path relative = path.fileSystemPath().lexically_relative( root.fileSystemPath() );
            return !relative.empty() && relative != "." && *relative.begin() != "..";
        }

        [[nodiscard]] F32 TileFactor( const F32 tileSize, const U16 side ) noexcept
        {
            return to_F32( side ) / ( to_F32( Config::Terrain::TEXTURE_TILE_REPEATS ) * tileSize );
        }

        [[nodiscard]] XML::Node FindTileFactor( const XML::Node& alphaMapsElement, const U32 blendMap, const U32 channel )
        {
            for ( const XML::Node element : alphaMapsElement.children( "tileFactor" ) )
            {
                if ( element.attribute<U32>( "material", 0u ) == blendMap && element.attribute<U32>( "channel", 0u ) == channel )
                {
                    return element;
                }
            }
            return {};
        }

        [[nodiscard]] XML::Node FindLayer( const XML::Node& layerList, const U32 channel )
        {
            for ( const XML::Node layer : layerList.children( "Layer" ) )
            {
                if ( layer.child( "LayerColour" ).text() == CHANNEL_NAMES[channel] )
                {
                    return layer;
                }
            }
            return {};
        }

        [[nodiscard]] string LayerMaterial( const XML::Node& layer )
        {
            return string{ layer.child( "MtlList" ).firstChild().text() };
        }

        void WriteTileFactor( const XML::Node& alphaMapsElement, const U32 blendMap, const U32 channel, const float2 factor, const bool newMaterial )
        {
            XML::Node element = FindTileFactor( alphaMapsElement, blendMap, channel );
            if ( element && newMaterial )
            {
                // Its other attributes describe the previous material
                alphaMapsElement.removeChild( element );
                element = {};
            }
            if ( COMPARE_TOLERANCE( element.attribute( "s", 1.f ), factor.s, factor.s * 1e-4f ) &&
                 COMPARE_TOLERANCE( element.attribute( "t", 1.f ), factor.t, factor.t * 1e-4f ) )
            {
                return;
            }
            if ( !element )
            {
                element = alphaMapsElement.appendChild( "tileFactor" );
                element.setAttribute( "material", blendMap );
                element.setAttribute( "channel", channel );
            }
            SetNumber( element, "s", factor.s );
            SetNumber( element, "t", factor.t );
        }

        [[nodiscard]] vector<XML::Node> CollectChildren( const XML::Node& parent, const std::string_view name )
        {
            vector<XML::Node> children;
            for ( const XML::Node child : parent.children( name ) )
            {
                children.push_back( child );
            }
            return children;
        }

        [[nodiscard]] bool ReadRawHeights( const ResourcePath& file, vector<U16>& heightsOut, U16& sideOut )
        {
            const FileNameAndPath source = splitPathToNameAndLocation( file );
            string                content;
            if ( readFile( source._path, source._fileName, FileType::BINARY, content ) != FileError::NONE )
            {
                return false;
            }
            const size_t sampleCount = content.size() / sizeof( U16 );
            const size_t side        = to_size( std::lround( std::sqrt( to_D64( sampleCount ) ) ) );
            if ( side == 0u || side > U16_MAX || side * side * sizeof( U16 ) != content.size() )
            {
                return false;
            }
            static_assert( std::endian::native == std::endian::little );
            heightsOut.resize( sampleCount );
            std::memcpy( heightsOut.data(), content.data(), content.size() );
            sideOut = to_U16( side );
            return true;
        }

        [[nodiscard]] bool ReadHeights( const ResourcePath& file, vector<U16>& heightsOut, U16& sideOut, string& errorOut )
        {
            if ( hasExtension( file, "raw" ) || hasExtension( file, "r16" ) )
            {
                if ( ReadRawHeights( file, heightsOut, sideOut ) )
                {
                    return true;
                }
                errorOut = Util::StringFormat( LOCALE_TEXT( "EDITOR_TERRAIN_ERR_RAW_HEIGHTMAP" ), file.string() );
                return false;
            }

            U16 height = 0u;
            if ( !ImageTools::LoadGrey16( file, heightsOut, sideOut, height ) )
            {
                errorOut = Util::StringFormat( LOCALE_TEXT( "EDITOR_TERRAIN_ERR_READ_HEIGHTMAP" ), file.string() );
                return false;
            }
            if ( sideOut != height )
            {
                errorOut = Util::StringFormat( LOCALE_TEXT( "EDITOR_TERRAIN_ERR_HEIGHTMAP_SHAPE" ), sideOut, height );
                return false;
            }
            return true;
        }

        [[nodiscard]] bool BuildHeights( const ResourcePath& folder,
                                         const TerrainSettings& settings,
                                         const XML::Node& descriptor,
                                         vector<TerrainFile>& filesOut,
                                         string& errorOut )
        {
            const string samplesFile{ descriptor.child( "heightfield" ).text() };
            const string textureFile{ descriptor.child( "heightfieldTex" ).text() };
            const bool   sameSide = descriptor.child( "heightfieldResolution" ).attribute<U16>( "x", 0u ) == settings._side;
            if ( settings._heightSource == TerrainHeightSource::CURRENT && sameSide )
            {
                return true;
            }

            vector<U16> heights;
            if ( settings._heightSource == TerrainHeightSource::FLAT )
            {
                heights.resize( to_size( settings._side ) * settings._side, U16_ZERO );
            }
            else
            {
                const bool current = settings._heightSource == TerrainHeightSource::CURRENT;
                U16        side    = 0u;
                if ( !ReadHeights( current ? folder / samplesFile : ResourcePath{ settings._heightFile }, heights, side, errorOut ) )
                {
                    return false;
                }
                if ( side != settings._side )
                {
                    heights = ImageTools::ResizeGrey16( heights, side, side, settings._side, settings._side );
                }
            }

            filesOut.push_back( { ._name = samplesFile, ._bytes = ToBytes( std::as_bytes( std::span{ heights.data(), heights.size() } ) ) } );
            filesOut.push_back( { ._name = textureFile, ._bytes = ImageTools::EncodeGrey16PNG( heights, settings._side, settings._side ) } );
            return true;
        }

        [[nodiscard]] bool ReadBlendImage( const ResourcePath& file, const bool imported, BlendImage& imageOut, string& errorOut )
        {
            const FileNameAndPath source       = splitPathToNameAndLocation( file );
            U8                    channelCount = 0u;
            if ( !ImageTools::LoadRGBA8( source._path,     //path
                                         source._fileName, //name
                                         imageOut._pixels, //pixelsOut
                                         imageOut._width,  //widthOut
                                         imageOut._height, //heightOut
                                         &channelCount ) ) //sourceChannelsOut
            {
                errorOut = Util::StringFormat( LOCALE_TEXT( "EDITOR_TERRAIN_ERR_READ_BLEND_MAP" ), file.string() );
                return false;
            }

            // The decoder repeats grey in every colour and makes images without alpha opaque, which would paint those layers everywhere.
            // A terrain's own image keeps what the engine shows of it
            const bool clearsColour = channelCount == 1u || ( imported && channelCount == 2u );
            const bool clearsAlpha  = imported && ( channelCount == 1u || channelCount == 3u );
            if ( clearsColour || clearsAlpha )
            {
                for ( size_t i = 0u; i < imageOut._pixels.size(); i += 4u )
                {
                    if ( clearsColour )
                    {
                        imageOut._pixels[i + 1u] = 0u;
                        imageOut._pixels[i + 2u] = 0u;
                    }
                    if ( clearsAlpha )
                    {
                        imageOut._pixels[i + 3u] = 0u;
                    }
                }
            }
            return true;
        }

        /// "mask.png" and "./Mask.png" can be the same file
        [[nodiscard]] bool SameFile( const ResourcePath& folder, const string& name, const string& other )
        {
            ResourcePath path;
            ResourcePath otherPath;
            return getCanonicalPath( folder / name, path ) == FileError::NONE &&
                   getCanonicalPath( folder / other, otherPath ) == FileError::NONE &&
                   Util::CompareIgnoreCase( path.string(), otherPath.string() );
        }

        [[nodiscard]] string NewBlendMapName( const vector<TerrainBlendMap>& blendMaps, const ResourcePath& folder )
        {
            for ( U32 i = 1u;; ++i )
            {
                string     name  = Util::StringFormat( "blend_map_{}.png", i );
                const bool taken = std::ranges::any_of( blendMaps, [&name]( const TerrainBlendMap& blendMap ) { return blendMap._file == name; } );
                if ( !taken && !fileExists( folder / name ) )
                {
                    return name;
                }
            }
        }

        [[nodiscard]] bool BuildBlendMaps( const ResourcePath& folder, TerrainSettings& settings, vector<TerrainFile>& filesOut, string& errorOut )
        {
            vector<BlendImage> images( settings._blendMaps.size() );
            const bool changed = std::ranges::any_of( settings._blendMaps, []( const TerrainBlendMap& blendMap ) { return blendMap._file.empty() || !blendMap._source.empty(); } );
            if ( !changed )
            {
                return true;
            }

            U16 width  = 0u;
            U16 height = 0u;
            for ( size_t i = 0u; i < images.size(); ++i )
            {
                const TerrainBlendMap& blendMap = settings._blendMaps[i];
                BlendImage&            image    = images[i];
                image._changed = blendMap._file.empty() || !blendMap._source.empty();
                if ( blendMap._file.empty() && blendMap._source.empty() )
                {
                    continue;
                }
                const bool imported = !blendMap._source.empty();
                if ( !ReadBlendImage( imported ? ResourcePath{ blendMap._source } : folder / blendMap._file, imported, image, errorOut ) )
                {
                    return false;
                }
                width  = std::max( width, image._width );
                height = std::max( height, image._height );
            }
            if ( width == 0u )
            {
                constexpr U16 PLAIN_SIDE = 4u;
                width = height = PLAIN_SIDE;
            }

            for ( size_t i = 0u; i < images.size(); ++i )
            {
                BlendImage& image = images[i];
                if ( image._pixels.empty() )
                {
                    image._pixels.resize( to_size( width ) * height * 4u, U8_ZERO );
                    for ( size_t pixel = 0u; pixel < image._pixels.size(); pixel += 4u )
                    {
                        image._pixels[pixel] = U8_MAX;
                    }
                }
                else if ( image._width != width || image._height != height )
                {
                    // One texture array holds every blend map
                    image._pixels  = ImageTools::ResizeRGBA8( image._pixels, image._width, image._height, width, height );
                    image._changed = true;
                }
                if ( !image._changed )
                {
                    continue;
                }

                TerrainBlendMap& blendMap = settings._blendMaps[i];
                const auto usesFile = [&folder, &blendMap]( const TerrainBlendMap& other ) { return SameFile( folder, other._file, blendMap._file ); };
                const bool isShared = std::ranges::count_if( settings._blendMaps, usesFile ) > 1;
                if ( isShared || !hasExtension( blendMap._file, "png" ) )
                {
                    blendMap._file = NewBlendMapName( settings._blendMaps, folder );
                }
                filesOut.push_back( { ._name = blendMap._file, ._bytes = ImageTools::EncodeRGBA8PNG( image._pixels, width, height ) } );
            }
            return true;
        }

        void WriteNewDescriptor( const XML::Node& descriptor )
        {
            descriptor.ensureChild( "heightfield" ).setText( HEIGHT_SAMPLES_FILE );
            descriptor.ensureChild( "heightfieldTex" ).setText( HEIGHT_TEXTURE_FILE );
            descriptor.ensureChild( "heightfieldResolution" );
            const XML::Node tileSettings = descriptor.ensureChild( "tileSettings" );
            tileSettings.setAttribute( "startWidth", "0.25" );
            tileSettings.setAttribute( "ringCount", 4 );
            tileSettings.setAttribute( "ring1", 8 );
            tileSettings.setAttribute( "ring2", 16 );
            tileSettings.setAttribute( "ring3", 16 );
            tileSettings.setAttribute( "ring4", 24 );
            descriptor.ensureChild( "alphaMaps" ).setAttribute( "file", ALPHA_MAPS_FILE );
        }

        [[nodiscard]] bool ReadDocuments( const ResourcePath& folder, XML::Document& descriptorOut, XML::Document& alphaMapsOut, string& alphaMapsFileOut )
        {
            if ( !XML::readXML( folder / DESCRIPTOR_FILE, descriptorOut ) )
            {
                return false;
            }
            alphaMapsFileOut = descriptorOut.root().child( "alphaMaps" ).attribute( "file" ).value_or( "" );
            return !alphaMapsFileOut.empty() && XML::readXML( folder / alphaMapsFileOut, alphaMapsOut );
        }

        [[nodiscard]] bool ReadFiles( const ResourcePath& folder, const vector<TerrainFile>& files, vector<TerrainFile>& currentOut )
        {
            currentOut.clear();
            for ( const TerrainFile& file : files )
            {
                TerrainFile& current = currentOut.emplace_back();
                current._name   = file._name;
                current._exists = fileExists( folder / file._name );
                if ( current._exists )
                {
                    std::string     content;
                    const FileError read = readFile( folder, file._name, FileType::BINARY, content );
                    if ( read != FileError::NONE && read != FileError::FILE_EMPTY )
                    {
                        return false;
                    }
                    current._bytes = ToBytes( content );
                }
            }
            return true;
        }

        [[nodiscard]] string StagedName( const TerrainFile& file )
        {
            return file._name + ".staged";
        }

        /// Writes the file next to the one it replaces
        [[nodiscard]] bool StageFile( const ResourcePath& folder, const TerrainFile& file )
        {
            if ( !file._exists )
            {
                return true;
            }
            if ( file._bytes.empty() )
            {
                return createFile( folder / StagedName( file ), true );
            }
            const std::array<std::span<const Byte>, 1u> parts{ { std::span{ file._bytes.data(), file._bytes.size() } } };
            return writeFileReplacing( folder, StagedName( file ), parts ) == FileError::NONE;
        }

        [[nodiscard]] bool PutStagedFile( const ResourcePath& folder, const TerrainFile& file )
        {
            if ( file._exists )
            {
                return moveFile( folder, StagedName( file ), folder, file._name ) == FileError::NONE;
            }
            return !fileExists( folder / file._name ) || deleteFile( folder, file._name ) == FileError::NONE;
        }

        void DeleteStagedFile( const ResourcePath& folder, const TerrainFile& file )
        {
            const ResourcePath staged = folder / StagedName( file );
            if ( fileExists( staged ) )
            {
                const FileError deleted = deleteFile( staged );
                DIVIDE_UNUSED( deleted );
            }
        }

        [[nodiscard]] vector<string> SubfolderNames( const ResourcePath& folder )
        {
            vector<ResourcePath> folders;
            const bool           found = getAllDirectoriesInDirectory( folder, folders );
            DIVIDE_UNUSED( found );
            vector<string> names;
            for ( const ResourcePath& subfolder : folders )
            {
                names.emplace_back( subfolder.string() );
            }
            std::ranges::sort( names );
            return names;
        }

        void DeleteStagedFiles( const ResourcePath& folder )
        {
            vector<ResourcePath> files;
            const bool           found = getFilesInDirectory( folder, files );
            DIVIDE_UNUSED( found );
            for ( const ResourcePath& file : files )
            {
                if ( hasExtension( file, "staged" ) )
                {
                    const FileError deleted = deleteFile( folder / file );
                    DIVIDE_UNUSED( deleted );
                }
            }
            for ( const string& subfolder : SubfolderNames( folder ) )
            {
                DeleteStagedFiles( folder / subfolder );
            }
        }

        [[nodiscard]] bool IsAlphanumeric( const char c ) noexcept
        {
            return ( c >= 'a' && c <= 'z' ) || ( c >= 'A' && c <= 'Z' ) || ( c >= '0' && c <= '9' );
        }

        [[nodiscard]] bool IsNameCharacter( const char c ) noexcept
        {
            return IsAlphanumeric( c ) || c == ' ' || c == '_' || c == '-';
        }

        /// Windows keeps these names for devices
        [[nodiscard]] bool IsDeviceName( const std::string_view name ) noexcept
        {
            constexpr std::array<std::string_view, 4> devices = { "con", "prn", "aux", "nul" };
            if ( std::ranges::any_of( devices, [name]( const std::string_view device ) { return Util::CompareIgnoreCase( name, device ); } ) )
            {
                return true;
            }
            return name.size() == 4u && name[3] >= '0' && name[3] <= '9' &&
                   ( Util::CompareIgnoreCase( name.substr( 0u, 3u ), "com" ) || Util::CompareIgnoreCase( name.substr( 0u, 3u ), "lpt" ) );
        }
    }

    const char* TerrainSettingsProblem( const TerrainSettings& settings )
    {
        if ( settings._side < Config::Terrain::MIN_SIDE || settings._side > Config::Physics::MAX_TERRAIN_HEIGHTFIELD_SIDE || !std::has_single_bit( settings._side ) )
        {
            return LOCALE_TEXT( "EDITOR_TERRAIN_PROBLEM_SIZE" );
        }
        if ( !TerrainAltitudeRangeIsValid( settings._altitudeRange ) || settings._altitudeRange.x >= settings._altitudeRange.y )
        {
            return LOCALE_TEXT( "EDITOR_TERRAIN_PROBLEM_ALTITUDE" );
        }
        if ( settings._heightSource == TerrainHeightSource::FILE && settings._heightFile.empty() )
        {
            return LOCALE_TEXT( "EDITOR_TERRAIN_PROBLEM_NO_HEIGHTMAP" );
        }
        if ( settings._blendMaps.empty() || settings._blendMaps.size() > Config::Terrain::MAX_BLEND_MAPS )
        {
            return LOCALE_TEXT( "EDITOR_TERRAIN_PROBLEM_BLEND_MAP_COUNT" );
        }

        bool hasMaterial = false;
        for ( const TerrainBlendMap& blendMap : settings._blendMaps )
        {
            for ( const TerrainGroundLayer& layer : blendMap._layers )
            {
                if ( layer._material.empty() )
                {
                    continue;
                }
                hasMaterial = true;
                const auto [smallest, largest] = std::minmax( { layer._tileSize.s, layer._tileSize.t } );
                if ( !( smallest > 0.f && largest <= to_F32( settings._side ) ) )
                {
                    return LOCALE_TEXT( "EDITOR_TERRAIN_PROBLEM_TILE_SIZE" );
                }
            }
        }
        return hasMaterial ? nullptr : LOCALE_TEXT( "EDITOR_TERRAIN_PROBLEM_NO_MATERIAL" );
    }

    string UsableFolderName( const std::string_view text )
    {
        constexpr size_t MAX_NUMBER_LENGTH = 8u;

        string name;
        for ( const char c : text )
        {
            if ( name.size() < MAX_NAME_LENGTH - MAX_NUMBER_LENGTH && ( !name.empty() || IsAlphanumeric( c ) ) )
            {
                name.push_back( IsNameCharacter( c ) ? c : '_' );
            }
        }
        while ( !name.empty() && !IsAlphanumeric( name.back() ) )
        {
            name.pop_back();
        }
        return name.empty() ? "Terrain" : name;
    }

    const char* TerrainNameProblem( const std::string_view name )
    {
        if ( name.empty() || !IsAlphanumeric( name.front() ) || !IsAlphanumeric( name.back() ) )
        {
            return LOCALE_TEXT( "EDITOR_TERRAIN_PROBLEM_NAME_ENDS" );
        }
        if ( name.size() > MAX_NAME_LENGTH )
        {
            return LOCALE_TEXT( "EDITOR_TERRAIN_PROBLEM_NAME_LENGTH" );
        }
        if ( !std::ranges::all_of( name, IsNameCharacter ) )
        {
            return LOCALE_TEXT( "EDITOR_TERRAIN_PROBLEM_NAME_CHARACTERS" );
        }
        if ( IsDeviceName( name ) )
        {
            return LOCALE_TEXT( "EDITOR_TERRAIN_PROBLEM_NAME_DEVICE" );
        }
        const vector<string> folders = SubfolderNames( Paths::g_heightmapLocation );
        const bool           taken   = std::ranges::any_of( folders, [name]( const string& folder ) { return Util::CompareIgnoreCase( std::string_view{ folder }, name ); } );
        return taken ? LOCALE_TEXT( "EDITOR_TERRAIN_PROBLEM_NAME_TAKEN" ) : nullptr;
    }

    TerrainSettings ReadTerrainSettings( const XML::Node& descriptor, const XML::Node& alphaMaps )
    {
        TerrainSettings settings;
        settings._side = descriptor.child( "heightfieldResolution" ).attribute<U16>( "x", 0u );
        const XML::Node altitudeRange = descriptor.child( "altitudeRange" );
        settings._altitudeRange.set( altitudeRange.attribute( "min", 0.f ), altitudeRange.attribute( "max", 255.f ) );

        const XML::Node tileFactors = descriptor.child( "alphaMaps" );
        for ( const XML::Node image : alphaMaps.child( "AlphaData" ).child( "ImageList" ).children( "Image" ) )
        {
            TerrainBlendMap& blendMap = settings._blendMaps.emplace_back();
            blendMap._index = to_U32( settings._blendMaps.size() - 1u );
            blendMap._file  = stripQuotes( image.child( "FileName" ).text() );
            for ( U32 channel = 0u; channel < CHANNEL_NAMES.size(); ++channel )
            {
                TerrainGroundLayer& layer = blendMap._layers[channel];
                layer._material = LayerMaterial( FindLayer( image.child( "LayerList" ), channel ) );

                const XML::Node factor = FindTileFactor( tileFactors, blendMap._index, channel );
                if ( factor || !layer._material.empty() )
                {
                    layer._tileSize.set( TileFactor( std::max( factor.attribute( "s", 1.f ), EPSILON_F32 ), settings._side ),
                                         TileFactor( std::max( factor.attribute( "t", 1.f ), EPSILON_F32 ), settings._side ) );
                }
            }
        }
        return settings;
    }

    void WriteTerrainSettings( const TerrainSettings& settings, const XML::Node& descriptor, const XML::Node& alphaMaps )
    {
        const XML::Node resolution = descriptor.ensureChild( "heightfieldResolution" );
        if ( resolution.attribute<U16>( "x", 0u ) != settings._side || resolution.attribute<U16>( "y", 0u ) != settings._side )
        {
            resolution.setAttribute( "x", settings._side );
            resolution.setAttribute( "y", settings._side );
        }

        const XML::Node altitudeRange = descriptor.ensureChild( "altitudeRange" );
        if ( altitudeRange.tryAttribute<F32>( "min" ) != settings._altitudeRange.x )
        {
            SetNumber( altitudeRange, "min", settings._altitudeRange.x );
        }
        if ( altitudeRange.tryAttribute<F32>( "max" ) != settings._altitudeRange.y )
        {
            SetNumber( altitudeRange, "max", settings._altitudeRange.y );
        }

        const U32       blendMapCount = to_U32( settings._blendMaps.size() );
        const XML::Node tileFactors   = descriptor.ensureChild( "alphaMaps" );
        const XML::Node alphaData     = alphaMaps.ensureChild( "AlphaData" );
        if ( alphaData.child( "nImages" ).value<U32>( 0u ) != blendMapCount )
        {
            alphaData.ensureChild( "nImages" ).setValue( blendMapCount );
        }
        if ( alphaData.child( "nLayers" ).value<U32>( 0u ) == 0u )
        {
            alphaData.ensureChild( "nLayers" ).setValue( to_U32( CHANNEL_NAMES.size() ) );
        }

        const XML::Node         imageList = alphaData.ensureChild( "ImageList" );
        const vector<XML::Node> images    = CollectChildren( imageList, "Image" );
        const auto newIndex = [&settings]( const U32 oldIndex ) // The count for a removed one
        {
            const auto it = std::ranges::find( settings._blendMaps, oldIndex, &TerrainBlendMap::_index );
            return to_U32( std::distance( settings._blendMaps.begin(), it ) );
        };
        for ( const XML::Node factor : CollectChildren( tileFactors, "tileFactor" ) )
        {
            const U32 oldIndex = factor.attribute<U32>( "material", 0u );
            const U32 index    = oldIndex < images.size() ? newIndex( oldIndex ) : oldIndex;
            if ( oldIndex < images.size() && index == blendMapCount )
            {
                tileFactors.removeChild( factor );
            }
            else if ( index != oldIndex )
            {
                factor.setAttribute( "material", index );
            }
        }
        for ( U32 i = 0u; i < images.size(); ++i )
        {
            if ( newIndex( i ) == blendMapCount )
            {
                imageList.removeChild( images[i] );
            }
        }

        for ( U32 i = 0u; i < blendMapCount; ++i )
        {
            const TerrainBlendMap& blendMap = settings._blendMaps[i];
            const XML::Node        image    = blendMap._index < images.size() ? images[blendMap._index] : imageList.appendChild( "Image" );
            if ( stripQuotes( image.child( "FileName" ).text() ) != blendMap._file )
            {
                image.ensureChild( "FileName" ).setText( Util::StringFormat( "\"{}\"", blendMap._file ) );
            }

            const XML::Node layerList = image.ensureChild( "LayerList" );
            for ( U32 channel = 0u; channel < CHANNEL_NAMES.size(); ++channel )
            {
                const TerrainGroundLayer& layer   = blendMap._layers[channel];
                XML::Node                 element = FindLayer( layerList, channel );
                if ( layer._material.empty() )
                {
                    if ( element )
                    {
                        layerList.removeChild( element );
                    }
                    continue;
                }

                const bool newMaterial = LayerMaterial( element ) != layer._material;
                if ( newMaterial )
                {
                    if ( !element )
                    {
                        element = layerList.appendChild( "Layer" );
                        element.appendChild( "LayerColour" ).setText( CHANNEL_NAMES[channel] );
                    }
                    // Only the first material counts
                    if ( const XML::Node previous = element.child( "MtlList" ) )
                    {
                        element.removeChild( previous );
                    }
                    element.appendChild( "MtlList" ).appendChild( "MtlName" ).setText( layer._material );
                }
                WriteTileFactor( tileFactors,
                                 i,
                                 channel,
                                 { TileFactor( layer._tileSize.s, settings._side ), TileFactor( layer._tileSize.t, settings._side ) },
                                 newMaterial );
            }
        }
    }

    bool LoadTerrainSettings( const ResourcePath& folder, TerrainSettings& settingsOut )
    {
        XML::Document descriptor;
        XML::Document alphaMaps;
        string        alphaMapsFile;
        if ( !ReadDocuments( folder, descriptor, alphaMaps, alphaMapsFile ) )
        {
            return false;
        }
        settingsOut = ReadTerrainSettings( descriptor.root(), alphaMaps.root() );
        return descriptor.root().child( "heightfieldResolution" ).attribute<U16>( "y", 0u ) == settingsOut._side;
    }

    bool BuildTerrainFiles( const ResourcePath& folder, const TerrainSettings& settings, vector<TerrainFile>& filesOut, string& errorOut )
    {
        filesOut.clear();
        if ( const char* problem = TerrainSettingsProblem( settings ) )
        {
            errorOut = problem;
            return false;
        }

        XML::Document descriptor;
        XML::Document alphaMaps;
        string        alphaMapsFile = ALPHA_MAPS_FILE;
        const bool    isNew         = !fileExists( folder / DESCRIPTOR_FILE );
        if ( isNew )
        {
            WriteNewDescriptor( descriptor.root() );
        }
        else if ( !ReadDocuments( folder, descriptor, alphaMaps, alphaMapsFile ) )
        {
            errorOut = Util::StringFormat( LOCALE_TEXT( "EDITOR_TERRAIN_ERR_READ_FILES" ), folder.string() );
            return false;
        }
        const string oldDescriptor = isNew ? string{} : descriptor.toString( XML::Indent::FOUR_SPACES );
        const string oldAlphaMaps  = isNew ? string{} : alphaMaps.toString( XML::Indent::FOUR_SPACES );

        TerrainSettings written = settings;
        if ( !BuildHeights( folder, written, descriptor.root(), filesOut, errorOut ) ||
             !BuildBlendMaps( folder, written, filesOut, errorOut ) )
        {
            return false;
        }

        WriteTerrainSettings( written, descriptor.root(), alphaMaps.root() );
        if ( const string text = alphaMaps.toString( XML::Indent::FOUR_SPACES ); text != oldAlphaMaps )
        {
            filesOut.push_back( { ._name = alphaMapsFile, ._bytes = ToBytes( text ) } );
        }
        if ( const string text = descriptor.toString( XML::Indent::FOUR_SPACES ); text != oldDescriptor )
        {
            filesOut.push_back( { ._name = DESCRIPTOR_FILE, ._bytes = ToBytes( text ) } );
        }

        for ( const TerrainFile& file : filesOut )
        {
            if ( file._bytes.empty() )
            {
                errorOut = Util::StringFormat( LOCALE_TEXT( "EDITOR_TERRAIN_ERR_MAKE_IMAGE" ), file._name );
                return false;
            }
            if ( !IsInFolder( folder, file._name ) )
            {
                errorOut = Util::StringFormat( LOCALE_TEXT( "EDITOR_TERRAIN_ERR_OUTSIDE_FOLDER" ), file._name );
                return false;
            }
        }
        return true;
    }

    bool SwapTerrainFiles( const ResourcePath& folder, vector<TerrainFile>& files, string& errorOut )
    {
        const auto leftOver = std::ranges::find_if( files, [&folder]( const TerrainFile& file ) { return fileExists( folder / StagedName( file ) ); } );
        if ( leftOver != files.end() )
        {
            errorOut = Util::StringFormat( LOCALE_TEXT( "EDITOR_TERRAIN_ERR_LEFT_OVER" ), StagedName( *leftOver ), leftOver->_name );
            return false;
        }

        const bool          isNew = !pathExists( folder );
        vector<TerrainFile> previous;
        if ( !ReadFiles( folder, files, previous ) )
        {
            errorOut = Util::StringFormat( LOCALE_TEXT( "EDITOR_TERRAIN_ERR_READ_FILES" ), folder.string() );
            return false;
        }
        if ( isNew && createDirectory( folder ) != FileError::NONE )
        {
            errorOut = Util::StringFormat( LOCALE_TEXT( "EDITOR_TERRAIN_ERR_CREATE_FOLDER" ), folder.string() );
            return false;
        }

        // A full disk stops the change before anything is replaced
        size_t staged = 0u;
        while ( staged < files.size() && StageFile( folder, files[staged] ) )
        {
            ++staged;
        }
        size_t written = 0u;
        while ( staged == files.size() && written < files.size() && PutStagedFile( folder, files[written] ) )
        {
            ++written;
        }
        if ( written == files.size() )
        {
            files = MOV( previous );
            return true;
        }

        errorOut = Util::StringFormat( LOCALE_TEXT( "EDITOR_TERRAIN_ERR_WRITE" ), files[staged == files.size() ? written : staged]._name, folder.string() );
        if ( isNew )
        {
            if ( removeDirectory( folder ) != FileError::NONE )
            {
                errorOut = Util::StringFormat( LOCALE_TEXT( "EDITOR_TERRAIN_ERR_REMOVE_FOLDER" ), errorOut );
            }
            return false;
        }
        for ( size_t i = written; i < files.size(); ++i )
        {
            DeleteStagedFile( folder, files[i] );
        }
        for ( size_t i = 0u; i < written; ++i )
        {
            if ( !StageFile( folder, previous[i] ) || !PutStagedFile( folder, previous[i] ) )
            {
                errorOut = Util::StringFormat( LOCALE_TEXT( "EDITOR_TERRAIN_ERR_PUT_BACK" ), errorOut, previous[i]._name, StagedName( previous[i] ) );
            }
        }
        return false;
    }

    bool CopyTerrainFolder( const ResourcePath& source, const ResourcePath& target, const TerrainSettings& settings, string& errorOut )
    {
        if ( pathExists( target ) )
        {
            errorOut = Util::StringFormat( LOCALE_TEXT( "EDITOR_TERRAIN_ERR_EXISTS" ), target.string() );
            return false;
        }

        vector<TerrainFile> files;
        if ( copyDirectory( source, target, true, false ) != FileError::NONE )
        {
            errorOut = Util::StringFormat( LOCALE_TEXT( "EDITOR_TERRAIN_ERR_COPY" ), source.string(), target.string() );
        }
        else
        {
            DeleteStagedFiles( target ); // A failed change of the source left them
            if ( BuildTerrainFiles( target, settings, files, errorOut ) && SwapTerrainFiles( target, files, errorOut ) )
            {
                return true;
            }
        }

        const FileError removed = removeDirectory( target );
        DIVIDE_UNUSED( removed );
        return false;
    }

    vector<string> TerrainFolderNames()
    {
        vector<string> names = SubfolderNames( Paths::g_heightmapLocation );
        erase_if( names, []( const string& name ) { return !fileExists( Paths::g_heightmapLocation / name / DESCRIPTOR_FILE ); } );
        return names;
    }

    vector<string> GroundMaterialNames()
    {
        return SubfolderNames( Paths::g_climatesLowResLocation );
    }
}
