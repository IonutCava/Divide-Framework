// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "Environment/Terrain/Headers/TerrainDescriptor.h"
#include "Environment/Terrain/Headers/TerrainFolder.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Utility/Headers/ImageTools.h"

namespace Divide
{
    namespace
    {
        class TemporaryFolder
        {
        public:
            TemporaryFolder()
                : _path( getTemporaryDirectory() / Util::StringFormat( "divide-terrain-{}", std::chrono::steady_clock::now().time_since_epoch().count() ) )
            {
                REQUIRE( createDirectory( _path ) == FileError::NONE );
            }

            ~TemporaryFolder()
            {
                const FileError removed = removeDirectory( _path );
                DIVIDE_UNUSED( removed );
            }

            const ResourcePath _path;
        };

        void Write( const ResourcePath& folder, const std::string_view name, const vector<Byte>& content )
        {
            const std::array<std::span<const Byte>, 1u> parts{ { std::span{ content.data(), content.size() } } };
            REQUIRE( writeFileReplacing( folder, name, parts ) == FileError::NONE );
        }

        [[nodiscard]] TerrainSettings PlainSettings()
        {
            TerrainSettings settings;
            settings._side         = 64u;
            settings._heightSource = TerrainHeightSource::FLAT;
            settings._blendMaps.emplace_back()._layers[0]._material = "std_grass";
            return settings;
        }

        [[nodiscard]] const TerrainFile* FindFile( const vector<TerrainFile>& files, const std::string_view name )
        {
            const auto it = std::ranges::find_if( files, [name]( const TerrainFile& file ) { return file._name == name; } );
            return it != files.end() ? &*it : nullptr;
        }

        [[nodiscard]] U16 ReadSample( const TerrainFile& file, const size_t side, const size_t position )
        {
            U16 sample = 0u;
            std::memcpy( &sample, file._bytes.data() + ( position * side + position ) * sizeof( U16 ), sizeof( U16 ) );
            return sample;
        }
    }

    TEST_CASE( "Sixteen-bit heightmaps survive a PNG round trip", "[terrain][image]" )
    {
        platformInitRunListener::PlatformInit();
        const TemporaryFolder folder;

        constexpr U16 width  = 7u;
        constexpr U16 height = 5u;
        vector<U16> pixels( to_size( width ) * height );
        for ( size_t i = 0u; i < pixels.size(); ++i )
        {
            pixels[i] = to_U16( i * 1871u );
        }
        Write( folder._path, "heights.png", ImageTools::EncodeGrey16PNG( pixels, width, height ) );

        vector<U16> loaded;
        U16         loadedWidth  = 0u;
        U16         loadedHeight = 0u;
        REQUIRE( ImageTools::LoadGrey16( folder._path / "heights.png", loaded, loadedWidth, loadedHeight ) );
        CHECK( loadedWidth == width );
        CHECK( loadedHeight == height );
        CHECK( loaded == pixels );
    }

    TEST_CASE( "A new terrain folder loads and reads back as it was asked for", "[terrain][serialization]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const TemporaryFolder folder;

        TerrainSettings settings = PlainSettings();
        settings._altitudeRange.set( -5.5f, 75.13f );
        settings._blendMaps[0]._layers[0]._tileSize.set( 8.f, 8.f );
        settings._blendMaps[0]._layers[2] = { ._material = "std_mud", ._tileSize = { 0.5f, 2.f } };

        vector<TerrainFile> files;
        string              error;
        REQUIRE( BuildTerrainFiles( folder._path, settings, files, error ) );
        const TerrainFile* samples = FindFile( files, "heightfield.raw" );
        REQUIRE( samples != nullptr );
        CHECK( samples->_bytes.size() == 64u * 64u * sizeof( U16 ) );
        REQUIRE( SwapTerrainFiles( folder._path, files, error ) );

        TerrainSettings loaded;
        REQUIRE( LoadTerrainSettings( folder._path, loaded ) );
        CHECK( loaded._side == 64u );
        CHECK( loaded._altitudeRange == settings._altitudeRange );
        REQUIRE( loaded._blendMaps.size() == 1u );
        CHECK( loaded._blendMaps[0]._layers[0]._material == "std_grass" );
        CHECK( loaded._blendMaps[0]._layers[0]._tileSize.s == Catch::Approx( 8.f ) );
        CHECK( loaded._blendMaps[0]._layers[1]._material.empty() );
        CHECK( loaded._blendMaps[0]._layers[2]._material == "std_mud" );
        CHECK( loaded._blendMaps[0]._layers[2]._tileSize.s == Catch::Approx( 0.5f ) );
        CHECK( loaded._blendMaps[0]._layers[2]._tileSize.t == Catch::Approx( 2.f ) );

        SECTION( "Applying what was read changes no file" )
        {
            REQUIRE( BuildTerrainFiles( folder._path, loaded, files, error ) );
            CHECK( files.empty() );
        }

        SECTION( "Without a blend image the first channel covers everything" )
        {
            vector<U8> pixels;
            U16        width  = 0u;
            U16        height = 0u;
            REQUIRE( ImageTools::LoadRGBA8( folder._path, loaded._blendMaps[0]._file, pixels, width, height ) );
            for ( size_t i = 0u; i < pixels.size(); i += 4u )
            {
                CHECK( pixels[i] == U8_MAX );
                CHECK( ( pixels[i + 1u] | pixels[i + 2u] | pixels[i + 3u] ) == 0u );
            }
        }

        SECTION( "Changes can be undone and redone" )
        {
            loaded._blendMaps.emplace_back()._layers[0]._material = "std_cliffs";
            loaded._altitudeRange.y = 20.f;
            REQUIRE( BuildTerrainFiles( folder._path, loaded, files, error ) );
            REQUIRE( SwapTerrainFiles( folder._path, files, error ) );
            TerrainSettings changed;
            REQUIRE( LoadTerrainSettings( folder._path, changed ) );
            REQUIRE( changed._blendMaps.size() == 2u );
            CHECK( changed._altitudeRange.y == 20.f );
            CHECK( changed._blendMaps[0]._file != changed._blendMaps[1]._file );
            const ResourcePath addedImage = folder._path / changed._blendMaps[1]._file;
            CHECK( fileExists( addedImage ) );

            REQUIRE( SwapTerrainFiles( folder._path, files, error ) );
            CHECK_FALSE( fileExists( addedImage ) );
            TerrainSettings undone;
            REQUIRE( LoadTerrainSettings( folder._path, undone ) );
            CHECK( undone._blendMaps.size() == 1u );
            CHECK( undone._altitudeRange == settings._altitudeRange );

            REQUIRE( SwapTerrainFiles( folder._path, files, error ) );
            CHECK( fileExists( addedImage ) );
            TerrainSettings redone;
            REQUIRE( LoadTerrainSettings( folder._path, redone ) );
            CHECK( redone == changed );
        }

        SECTION( "A change that can't be written leaves the folder as it was" )
        {
            loaded._altitudeRange.y = 20.f;
            REQUIRE( BuildTerrainFiles( folder._path, loaded, files, error ) );
            REQUIRE( createDirectory( folder._path / "blocked" ) == FileError::NONE );
            files.push_back( { ._name = "blocked", ._bytes = vector<Byte>( 4u ) } );
            CHECK_FALSE( SwapTerrainFiles( folder._path, files, error ) );
            CHECK_FALSE( error.empty() );
            TerrainSettings kept;
            REQUIRE( LoadTerrainSettings( folder._path, kept ) );
            CHECK( kept._altitudeRange == settings._altitudeRange );
            FileList   staged;
            const bool hasFolders = getAllFilesInDirectory( folder._path, staged, "staged" );
            DIVIDE_UNUSED( hasFolders );
            CHECK( staged.empty() );
        }

        SECTION( "A file left from a failed change is never overwritten or deleted" )
        {
            loaded._heightSource    = TerrainHeightSource::FLAT;
            loaded._altitudeRange.y = 20.f;
            REQUIRE( BuildTerrainFiles( folder._path, loaded, files, error ) );
            REQUIRE( files.front()._name != "descriptor.xml" );

            Write( folder._path, "descriptor.xml.staged", vector<Byte>( 4u, Byte{ 7u } ) );
            REQUIRE( createDirectory( folder._path / ( files.front()._name + ".staged" ) ) == FileError::NONE );
            CHECK_FALSE( SwapTerrainFiles( folder._path, files, error ) );
            CHECK( error.find( "descriptor.xml.staged" ) != string::npos );
            string content;
            REQUIRE( readFile( folder._path, "descriptor.xml.staged", FileType::BINARY, content ) == FileError::NONE );
            CHECK( content == string( 4u, char{ 7 } ) );

            REQUIRE( removeDirectory( folder._path / ( files.front()._name + ".staged" ) ) == FileError::NONE );
            REQUIRE( deleteFile( folder._path, "descriptor.xml.staged" ) == FileError::NONE );
            REQUIRE( SwapTerrainFiles( folder._path, files, error ) );
            TerrainSettings changed;
            REQUIRE( LoadTerrainSettings( folder._path, changed ) );
            CHECK( changed._altitudeRange.y == 20.f );
        }

        SECTION( "An empty file comes back when its change is undone" )
        {
            REQUIRE( createFile( folder._path / "heightfield.raw", true ) );
            loaded._heightSource = TerrainHeightSource::FLAT;
            REQUIRE( BuildTerrainFiles( folder._path, loaded, files, error ) );
            REQUIRE( SwapTerrainFiles( folder._path, files, error ) );
            CHECK_FALSE( fileIsEmpty( folder._path / "heightfield.raw" ) );
            REQUIRE( SwapTerrainFiles( folder._path, files, error ) );
            CHECK( fileExists( folder._path / "heightfield.raw" ) );
            CHECK( fileIsEmpty( folder._path / "heightfield.raw" ) );
        }

        SECTION( "Blend maps that share an image get their own when one changes" )
        {
            loaded._blendMaps.push_back( loaded._blendMaps[0] );
            loaded._blendMaps[1]._index = U32_MAX;
            REQUIRE( BuildTerrainFiles( folder._path, loaded, files, error ) );
            REQUIRE( SwapTerrainFiles( folder._path, files, error ) );
            REQUIRE( LoadTerrainSettings( folder._path, loaded ) );
            REQUIRE( loaded._blendMaps.size() == 2u );
            REQUIRE( loaded._blendMaps[0]._file == loaded._blendMaps[1]._file );

            const string                 folderName = folder._path.fileSystemPath().filename().string().c_str();
            const std::array<string, 3u> prefixes{ "", "./", "../" + folderName + "/" };
            const string                 otherName = prefixes[GENERATE( 0u, 1u, 2u )] + loaded._blendMaps[1]._file;
            string alphaMaps;
            REQUIRE( readFile( folder._path, "alpha_maps.xml", FileType::TEXT, alphaMaps ) == FileError::NONE );
            alphaMaps.replace( alphaMaps.rfind( loaded._blendMaps[1]._file ), loaded._blendMaps[1]._file.size(), otherName );
            REQUIRE( writeFile( folder._path, "alpha_maps.xml", alphaMaps.c_str(), alphaMaps.size(), FileType::TEXT ) == FileError::NONE );
            REQUIRE( LoadTerrainSettings( folder._path, loaded ) );
            REQUIRE( loaded._blendMaps[1]._file == otherName );

            const auto hasPixels = [&folder]( const TerrainBlendMap& blendMap, const vector<U8>& expected )
            {
                vector<U8> pixels;
                U16        width  = 0u;
                U16        height = 0u;
                return ImageTools::LoadRGBA8( folder._path, blendMap._file, pixels, width, height ) && pixels == expected;
            };

            constexpr U16 SIDE = 4u;
            vector<U8>    oldPixels;
            U16           width  = 0u;
            U16           height = 0u;
            REQUIRE( ImageTools::LoadRGBA8( folder._path, loaded._blendMaps[0]._file, oldPixels, width, height ) );
            REQUIRE( width == SIDE );

            const TemporaryFolder images;
            vector<vector<U8>>    expected{ oldPixels, oldPixels };
            const size_t          changedCount = GENERATE( 1u, 2u );
            for ( size_t i = 0u; i < changedCount; ++i )
            {
                const string name = Util::StringFormat( "{}.png", i );
                expected[i] = vector<U8>( oldPixels.size(), to_U8( 50u + i ) );
                Write( images._path, name, ImageTools::EncodeRGBA8PNG( expected[i], SIDE, SIDE ) );
                loaded._blendMaps[i]._source = ( images._path / name ).string();
            }
            REQUIRE( BuildTerrainFiles( folder._path, loaded, files, error ) );
            REQUIRE( SwapTerrainFiles( folder._path, files, error ) );
            REQUIRE( LoadTerrainSettings( folder._path, loaded ) );
            CHECK( hasPixels( loaded._blendMaps[0], expected[0] ) );
            CHECK( hasPixels( loaded._blendMaps[1], expected[1] ) );

            REQUIRE( SwapTerrainFiles( folder._path, files, error ) );
            REQUIRE( LoadTerrainSettings( folder._path, loaded ) );
            CHECK( hasPixels( loaded._blendMaps[0], oldPixels ) );
            CHECK( hasPixels( loaded._blendMaps[1], oldPixels ) );
        }

        SECTION( "A terrain that isn't square is refused" )
        {
            XML::Document descriptor;
            REQUIRE( XML::readXML( folder._path / "descriptor.xml", descriptor ) );
            descriptor.root().child( "heightfieldResolution" ).setAttribute( "y", 128u );
            REQUIRE( XML::writeXML( folder._path / "descriptor.xml", descriptor ) );
            CHECK_FALSE( LoadTerrainSettings( folder._path, loaded ) );
        }

        SECTION( "Another size keeps the heights" )
        {
            Write( folder._path, "heights.png", ImageTools::EncodeGrey16PNG( vector<U16>( 64u * 64u, 40000u ), 64u, 64u ) );
            loaded._heightSource = TerrainHeightSource::FILE;
            loaded._heightFile   = ( folder._path / "heights.png" ).string();
            REQUIRE( BuildTerrainFiles( folder._path, loaded, files, error ) );
            REQUIRE( SwapTerrainFiles( folder._path, files, error ) );

            REQUIRE( LoadTerrainSettings( folder._path, loaded ) );
            loaded._side = 128u;
            REQUIRE( BuildTerrainFiles( folder._path, loaded, files, error ) );
            const TerrainFile* resized = FindFile( files, "heightfield.raw" );
            REQUIRE( resized != nullptr );
            REQUIRE( resized->_bytes.size() == 128u * 128u * sizeof( U16 ) );
            CHECK( std::abs( to_I32( ReadSample( *resized, 128u, 64u ) ) - 40000 ) <= 1 );
        }

        SECTION( "Removing a blend map moves the tile sizes of the later ones" )
        {
            loaded._blendMaps.emplace_back()._layers[1] = { ._material = "std_cliffs", ._tileSize = { 2.f, 2.f } };
            REQUIRE( BuildTerrainFiles( folder._path, loaded, files, error ) );
            REQUIRE( SwapTerrainFiles( folder._path, files, error ) );

            REQUIRE( LoadTerrainSettings( folder._path, loaded ) );
            loaded._blendMaps.erase( loaded._blendMaps.begin() );
            REQUIRE( BuildTerrainFiles( folder._path, loaded, files, error ) );
            REQUIRE( SwapTerrainFiles( folder._path, files, error ) );

            TerrainSettings remaining;
            REQUIRE( LoadTerrainSettings( folder._path, remaining ) );
            REQUIRE( remaining._blendMaps.size() == 1u );
            CHECK( remaining._blendMaps[0]._file == loaded._blendMaps[0]._file );
            CHECK( remaining._blendMaps[0]._layers[0]._material.empty() );
            CHECK( remaining._blendMaps[0]._layers[1]._material == "std_cliffs" );
            CHECK( remaining._blendMaps[0]._layers[1]._tileSize.s == Catch::Approx( 2.f ) );
        }
    }

    TEST_CASE( "A new terrain that can't be written leaves no folder behind", "[terrain][serialization]" )
    {
        platformInitRunListener::PlatformInit();
        const TemporaryFolder folder;
        const ResourcePath    terrain = folder._path / "terrain";

        vector<TerrainFile> files;
        string              error;
        REQUIRE( BuildTerrainFiles( terrain, PlainSettings(), files, error ) );
        files.push_back( { ._name = "missing/file.png", ._bytes = vector<Byte>( 4u ) } );
        CHECK_FALSE( SwapTerrainFiles( terrain, files, error ) );
        CHECK_FALSE( error.empty() );
        CHECK_FALSE( pathExists( terrain ) );
    }

    TEST_CASE( "A terrain saved under a new name leaves the first one alone", "[terrain][serialization]" )
    {
        platformInitRunListener::PlatformInit();
        const TemporaryFolder folder;
        const ResourcePath    source = folder._path / "source";
        const ResourcePath    copy   = folder._path / "copy";

        vector<TerrainFile> files;
        string              error;
        REQUIRE( BuildTerrainFiles( source, PlainSettings(), files, error ) );
        REQUIRE( SwapTerrainFiles( source, files, error ) );
        Write( source, "tree_map.png", vector<Byte>( 4u ) );
        TerrainSettings saved;
        REQUIRE( LoadTerrainSettings( source, saved ) );

        TerrainSettings changed = saved;
        changed._altitudeRange.y = 20.f;
        changed._blendMaps[0]._layers[1]._material = "std_mud";

        SECTION( "The copy gets the changes and the files the editor doesn't know" )
        {
            REQUIRE( CopyTerrainFolder( source, copy, changed, error ) );
            TerrainSettings loaded;
            REQUIRE( LoadTerrainSettings( copy, loaded ) );
            CHECK( loaded == changed );
            CHECK( fileExists( copy / "tree_map.png" ) );
            REQUIRE( LoadTerrainSettings( source, loaded ) );
            CHECK( loaded == saved );
        }

        SECTION( "Files left from a failed change stay with the first one" )
        {
            REQUIRE( createDirectory( source / "masks" ) == FileError::NONE );
            for ( const char* name : { "descriptor.xml.staged", "masks/mask.png.staged" } )
            {
                Write( source, name, vector<Byte>( 4u ) );
            }
            REQUIRE( CopyTerrainFolder( source, copy, changed, error ) );
            for ( const char* name : { "descriptor.xml.staged", "masks/mask.png.staged" } )
            {
                CHECK( fileExists( source / name ) );
                CHECK_FALSE( fileExists( copy / name ) );
            }
        }

        SECTION( "A folder that exists is not touched" )
        {
            REQUIRE( createDirectory( copy ) == FileError::NONE );
            CHECK_FALSE( CopyTerrainFolder( source, copy, changed, error ) );
            CHECK_FALSE( error.empty() );
            CHECK( pathExists( copy ) );
            CHECK_FALSE( fileExists( copy / "tree_map.png" ) );
        }

        SECTION( "A file the copy shares with another terrain is not changed" )
        {
            XML::Document descriptor;
            REQUIRE( XML::readXML( source / "descriptor.xml", descriptor ) );
            descriptor.root().child( "heightfield" ).setText( "../source/heightfield.raw" );
            REQUIRE( XML::writeXML( source / "descriptor.xml", descriptor ) );
            const vector<Byte> samples( 64u * 64u * sizeof( U16 ), Byte{ 7u } );
            Write( source, "heightfield.raw", samples );
            REQUIRE( CopyTerrainFolder( source, folder._path / "same heights", changed, error ) );

            changed._heightSource = TerrainHeightSource::FLAT;
            CHECK_FALSE( CopyTerrainFolder( source, copy, changed, error ) );
            CHECK_FALSE( error.empty() );
            CHECK_FALSE( pathExists( copy ) );
            string kept;
            REQUIRE( readFile( source, "heightfield.raw", FileType::BINARY, kept ) == FileError::NONE );
            CHECK( ( kept.size() == samples.size() && std::memcmp( kept.data(), samples.data(), samples.size() ) == 0 ) );
        }

        SECTION( "A copy that fails leaves no folder behind" )
        {
            changed._blendMaps[0]._source = ( folder._path / "missing.png" ).string();
            CHECK_FALSE( CopyTerrainFolder( source, copy, changed, error ) );
            CHECK_FALSE( error.empty() );
            CHECK_FALSE( pathExists( copy ) );
        }
    }

    TEST_CASE( "Blend maps get one size, and channels an image lacks stay empty", "[terrain][image]" )
    {
        platformInitRunListener::PlatformInit();
        const TemporaryFolder folder;
        const ResourcePath    terrain = folder._path / "terrain";
        Write( folder._path, "small.png", ImageTools::EncodeRGBA8PNG( vector<U8>( 8u * 8u * 4u, 100u ), 8u, 8u ) );
        Write( folder._path, "grey.png", ImageTools::EncodeGrey16PNG( vector<U16>( 16u * 16u, U16_MAX ), 16u, 16u ) );

        TerrainSettings settings = PlainSettings();
        settings._blendMaps[0]._source             = ( folder._path / "small.png" ).string();
        settings._blendMaps.emplace_back()._source = ( folder._path / "grey.png" ).string();

        vector<TerrainFile> files;
        string              error;
        REQUIRE( BuildTerrainFiles( terrain, settings, files, error ) );
        REQUIRE( SwapTerrainFiles( terrain, files, error ) );
        TerrainSettings loaded;
        REQUIRE( LoadTerrainSettings( terrain, loaded ) );
        REQUIRE( loaded._blendMaps.size() == 2u );

        vector<U8> pixels;
        U16        width  = 0u;
        U16        height = 0u;
        REQUIRE( ImageTools::LoadRGBA8( terrain, loaded._blendMaps[0]._file, pixels, width, height ) );
        CHECK( width == 16u );
        CHECK( height == 16u );
        CHECK( std::ranges::all_of( pixels, []( const U8 value ) { return value == 100u; } ) );

        REQUIRE( ImageTools::LoadRGBA8( terrain, loaded._blendMaps[1]._file, pixels, width, height ) );
        CHECK( width == 16u );
        U32 wrong = 0u;
        for ( size_t i = 0u; i < pixels.size(); i += 4u )
        {
            wrong += pixels[i] != U8_MAX || ( pixels[i + 1u] | pixels[i + 2u] | pixels[i + 3u] ) != 0u ? 1u : 0u;
        }
        CHECK( wrong == 0u );

        // The engine shows a grey image as opaque red, so resizing it for a larger one keeps it that way
        Write( terrain, loaded._blendMaps[1]._file, ImageTools::EncodeGrey16PNG( vector<U16>( 16u * 16u, U16_MAX ), 16u, 16u ) );
        Write( folder._path, "large.png", ImageTools::EncodeRGBA8PNG( vector<U8>( 32u * 32u * 4u, 100u ), 32u, 32u ) );
        loaded._blendMaps[0]._source = ( folder._path / "large.png" ).string();
        REQUIRE( BuildTerrainFiles( terrain, loaded, files, error ) );
        REQUIRE( SwapTerrainFiles( terrain, files, error ) );
        REQUIRE( ImageTools::LoadRGBA8( terrain, loaded._blendMaps[1]._file, pixels, width, height ) );
        CHECK( width == 32u );
        wrong = 0u;
        for ( size_t i = 0u; i < pixels.size(); i += 4u )
        {
            wrong += ( pixels[i] & pixels[i + 3u] ) != U8_MAX || ( pixels[i + 1u] | pixels[i + 2u] ) != 0u ? 1u : 0u;
        }
        CHECK( wrong == 0u );
    }

    TEST_CASE( "The engine loads a terrain folder the editor wrote", "[terrain][serialization]" )
    {
        platformInitRunListener::PlatformInit();
        const TemporaryFolder folder;

        TerrainSettings settings = PlainSettings();
        settings._altitudeRange.set( 2.f, 30.f );
        settings._blendMaps[0]._layers[0]._tileSize.set( 16.f );
        settings._blendMaps.emplace_back()._layers[3]._material = "std_mud";
        vector<TerrainFile> files;
        string              error;
        REQUIRE( BuildTerrainFiles( folder._path, settings, files, error ) );
        REQUIRE( SwapTerrainFiles( folder._path, files, error ) );

        XML::Document node;
        node.root().appendChild( "descriptor" ).setText( folder._path.string() );
        const auto resource = TerrainResourceDescriptor( node.root(), "Terrain", 0u );
        REQUIRE( resource.has_value() );

        const TerrainDescriptor& terrain = resource->_propertyDescriptor;
        CHECK_FALSE( terrain._hasVegetation );
        CHECK( terrain._dimensions == vec2<U16>( 64u, 64u ) );
        CHECK( terrain._altitudeRange == settings._altitudeRange );
        CHECK( terrain._textureLayers == 2u );
        CHECK( GetVariable( terrain, "red0_mat" ) == "std_grass" );
        CHECK( GetVariable( terrain, "alpha1_mat" ) == "std_mud" );
        const F32 tileSize = 64.f / ( Config::Terrain::TEXTURE_TILE_REPEATS * terrain._layerDataEntries[0][0].s );
        CHECK( tileSize == Catch::Approx( 16.f ) );

        const auto reloaded = TerrainResourceDescriptor( node.root(), "Terrain", 1u );
        REQUIRE( reloaded.has_value() );
        CHECK( GetHash( *reloaded ) != GetHash( *resource ) );

        XML::Document      alphaMaps;
        const ResourcePath alphaMapsFile = folder._path / "alpha_maps.xml";
        REQUIRE( XML::readXML( alphaMapsFile, alphaMaps ) );
        alphaMaps.root().child( "AlphaData" ).child( "nImages" ).setValue( Config::Terrain::MAX_BLEND_MAPS + 1u );
        REQUIRE( XML::writeXML( alphaMapsFile, alphaMaps ) );
        CHECK_FALSE( TerrainResourceDescriptor( node.root(), "Terrain", 2u ).has_value() );
    }

    TEST_CASE( "New terrain folders need a free name that works on every system", "[terrain]" )
    {
        platformInitRunListener::PlatformInit();
        CHECK( TerrainNameProblem( "Green Hills_2-b" ) == nullptr );
        CHECK( TerrainNameProblem( "main" ) != nullptr );
        CHECK( TerrainNameProblem( "Con 2" ) == nullptr );
        CHECK( TerrainNameProblem( "COM10" ) == nullptr );
        for ( const char* name : { "", " Hills", "Hills ", "../Hills", "a/b", "a:b", "Hills.", "Main", "con", "NUL", "Com1", "LPT9" } )
        {
            CAPTURE( name );
            CHECK( TerrainNameProblem( name ) != nullptr );
        }
    }

    TEST_CASE( "Any text gives a terrain folder name that a number can follow", "[terrain]" )
    {
        platformInitRunListener::PlatformInit();
        const std::string tooLong( 200u, 'a' );
        for ( const std::string_view text : { "Hills", "_Hills (old).v2", "...", "", "con", "\xC3\x89t\xC3\xA9", tooLong.c_str() } )
        {
            CAPTURE( text );
            CHECK( TerrainNameProblem( UsableFolderName( text ) + " 123456" ) == nullptr );
        }
        CHECK( UsableFolderName( "Hills" ) == "Hills" );
        CHECK( UsableFolderName( "_Hills (old).v2" ) == "Hills _old__v2" );
    }

    TEST_CASE( "Imported heightmaps are resized to the terrain and refused when they are not square", "[terrain][image]" )
    {
        platformInitRunListener::PlatformInit();
        const TemporaryFolder folder;
        const ResourcePath    terrain = folder._path / "terrain";

        TerrainSettings settings = PlainSettings();
        settings._heightSource = TerrainHeightSource::FILE;
        vector<TerrainFile> files;
        string              error;

        SECTION( "Image" )
        {
            Write( folder._path, "source.png", ImageTools::EncodeGrey16PNG( vector<U16>( 32u * 32u, 40000u ), 32u, 32u ) );
            settings._heightFile = ( folder._path / "source.png" ).string();
            REQUIRE( BuildTerrainFiles( terrain, settings, files, error ) );
        }
        SECTION( "RAW" )
        {
            const vector<U16> heights( 128u * 128u, 40000u );
            const std::span<const Byte> bytes = std::as_bytes( std::span{ heights.data(), heights.size() } );
            Write( folder._path, "source.raw", vector<Byte>( bytes.data(), bytes.data() + bytes.size() ) );
            settings._heightFile = ( folder._path / "source.raw" ).string();
            REQUIRE( BuildTerrainFiles( terrain, settings, files, error ) );
        }
        SECTION( "Not square" )
        {
            Write( folder._path, "source.png", ImageTools::EncodeGrey16PNG( vector<U16>( 32u * 16u, 40000u ), 32u, 16u ) );
            settings._heightFile = ( folder._path / "source.png" ).string();
            CHECK_FALSE( BuildTerrainFiles( terrain, settings, files, error ) );
            CHECK_FALSE( error.empty() );
            return;
        }

        const TerrainFile* samples = FindFile( files, "heightfield.raw" );
        REQUIRE( samples != nullptr );
        REQUIRE( samples->_bytes.size() == 64u * 64u * sizeof( U16 ) );
        CHECK( std::abs( to_I32( ReadSample( *samples, 64u, 32u ) ) - 40000 ) <= 1 );
    }

    TEST_CASE( "Editing a terrain keeps the parts of its files the editor does not know", "[terrain][serialization]" )
    {
        platformInitRunListener::PlatformInit();
        XML::Document descriptor;
        XML::Document alphaMaps;
        REQUIRE( descriptor.parse( R"(<!-- Hand written -->
<heightfield>custom.raw</heightfield>
<heightfieldResolution x="64" y="64"/>
<altitudeRange min="0" max="13"/>
<alphaMaps file="alpha_maps.xml">
    <tileFactor material="0" channel="0" s="4" t="4" futureDetail="7"/>
    <tileFactor material="0" channel="1" s="2" t="2" futureDetail="8"/>
</alphaMaps>
<vegetation cameraPush="false"><treeMap>trees.png</treeMap></vegetation>)", XML::Whitespace::KEEP, "descriptor" ) );
        REQUIRE( alphaMaps.parse( R"(<AlphaData><nImages>1</nImages><nLayers>4</nLayers><ImageList><Image>
<FileName>"blend.png"</FileName><LayerList>
<Layer><LayerColour>red</LayerColour><TexList/><MtlList><MtlName>std_grass</MtlName></MtlList></Layer>
<Layer><LayerColour>green</LayerColour><MtlList><MtlName>std_mud</MtlName></MtlList></Layer>
<Layer><LayerColour>blue</LayerColour><MtlList><MtlName>std_grass</MtlName></MtlList></Layer>
</LayerList></Image></ImageList></AlphaData>)", XML::Whitespace::KEEP, "alphaMaps" ) );

        TerrainSettings settings = ReadTerrainSettings( descriptor.root(), alphaMaps.root() );
        REQUIRE( settings._blendMaps.size() == 1u );
        CHECK( settings._blendMaps[0]._file == "blend.png" );
        settings._blendMaps[0]._layers[1]._material = "std_cliffs";
        settings._altitudeRange.y = 20.f;
        WriteTerrainSettings( settings, descriptor.root(), alphaMaps.root() );

        const string text = descriptor.toString( XML::Indent::FOUR_SPACES );
        CHECK( text.find( "Hand written" ) != string::npos );
        CHECK( text.find( "<treeMap>trees.png</treeMap>" ) != string::npos );
        CHECK( text.find( "futureDetail=\"7\"" ) != string::npos );
        CHECK( text.find( "futureDetail=\"8\"" ) == string::npos );
        CHECK( text.find( "channel=\"2\"" ) == string::npos );
        CHECK( text.find( "max=\"20\"" ) != string::npos );
        CHECK( alphaMaps.toString( XML::Indent::FOUR_SPACES ).find( "<TexList" ) != string::npos );
        CHECK( ReadTerrainSettings( descriptor.root(), alphaMaps.root() )._blendMaps[0]._layers[1]._material == "std_cliffs" );
    }

    TEST_CASE( "A blend map keeps what the editor does not know when the one before it is removed", "[terrain][serialization]" )
    {
        platformInitRunListener::PlatformInit();
        XML::Document descriptor;
        XML::Document alphaMaps;
        REQUIRE( descriptor.parse( R"(<heightfieldResolution x="64" y="64"/>
<alphaMaps file="alpha_maps.xml">
    <tileFactor material="0" channel="0" s="4" t="4" futureDetail="7"/>
    <tileFactor material="1" channel="0" s="2" t="2" futureDetail="8"/>
</alphaMaps>)", XML::Whitespace::KEEP, "descriptor" ) );
        REQUIRE( alphaMaps.parse( R"(<AlphaData><nImages>2</nImages><nLayers>4</nLayers><ImageList>
<Image future="first"><FileName>"first.png"</FileName><LayerList><Layer><LayerColour>red</LayerColour><MtlList><MtlName>std_grass</MtlName></MtlList></Layer></LayerList></Image>
<Image future="second"><FileName>"second.png"</FileName><LayerList><Layer><LayerColour>red</LayerColour><MtlList><MtlName>std_mud</MtlName></MtlList></Layer></LayerList></Image>
</ImageList></AlphaData>)", XML::Whitespace::KEEP, "alphaMaps" ) );

        TerrainSettings settings = ReadTerrainSettings( descriptor.root(), alphaMaps.root() );
        REQUIRE( settings._blendMaps.size() == 2u );
        const TerrainBlendMap second = settings._blendMaps[1];
        settings._blendMaps.erase( settings._blendMaps.begin() );
        settings._blendMaps[0]._file = "converted.png";
        settings._blendMaps.emplace_back()._file = "new.png";
        WriteTerrainSettings( settings, descriptor.root(), alphaMaps.root() );

        const string factors = descriptor.toString( XML::Indent::FOUR_SPACES );
        CHECK( factors.find( "futureDetail=\"7\"" ) == string::npos );
        CHECK( factors.find( "futureDetail=\"8\"" ) != string::npos );
        const string images = alphaMaps.toString( XML::Indent::FOUR_SPACES );
        CHECK( images.find( "future=\"first\"" ) == string::npos );
        CHECK( images.find( "future=\"second\"" ) != string::npos );

        const TerrainSettings written = ReadTerrainSettings( descriptor.root(), alphaMaps.root() );
        REQUIRE( written._blendMaps.size() == 2u );
        CHECK( written._blendMaps[0]._file == "converted.png" );
        CHECK( written._blendMaps[0]._layers == second._layers );
        CHECK( written._blendMaps[1]._file == "new.png" );
        CHECK( written._blendMaps[1]._layers[0]._material.empty() );
    }

    TEST_CASE( "A ground texture can't be larger than its terrain", "[terrain]" )
    {
        TerrainSettings settings = PlainSettings();
        settings._blendMaps[0]._layers[0]._tileSize.set( 64.f );
        CHECK( TerrainSettingsProblem( settings ) == nullptr );
        settings._blendMaps[0]._layers[0]._tileSize.t = 65.f;
        CHECK( TerrainSettingsProblem( settings ) != nullptr );
    }
}
