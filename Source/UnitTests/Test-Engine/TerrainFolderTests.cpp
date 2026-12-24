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
            settings._side = 64u;
            settings._heightSource = TerrainHeightSource::FLAT;
            settings._blendMaps.emplace_back()._layers[0]._material = "std_grass";
            return settings;
        }

        [[nodiscard]] const TerrainFile* FindFile( const vector<TerrainFile>& files, const std::string_view name )
        {
            const auto it = std::ranges::find_if( files, [name]( const TerrainFile& file ) { return file._name == name; } );
            return it != files.end() ? &*it : nullptr;
        }
    }

    TEST_CASE( "Sixteen-bit heightmaps survive a PNG round trip", "[terrain][image]" )
    {
        platformInitRunListener::PlatformInit();
        const TemporaryFolder folder;

        constexpr U16 width = 7u;
        constexpr U16 height = 5u;
        vector<U16> pixels( to_size( width ) * height );
        for ( size_t i = 0u; i < pixels.size(); ++i )
        {
            pixels[i] = to_U16( i * 1871u );
        }
        Write( folder._path, "heights.png", ImageTools::EncodeGrey16PNG( pixels, width, height ) );

        vector<U16> loaded;
        U16 loadedWidth = 0u;
        U16 loadedHeight = 0u;
        REQUIRE( ImageTools::LoadGrey16( folder._path / "heights.png", loaded, loadedWidth, loadedHeight ) );
        CHECK( loadedWidth == width );
        CHECK( loadedHeight == height );
        CHECK( loaded == pixels );
    }

    TEST_CASE( "A new terrain folder loads and reads back as it was asked for", "[terrain][serialization]" )
    {
        platformInitRunListener::PlatformInit();
        const TemporaryFolder folder;

        TerrainSettings settings = PlainSettings();
        settings._altitudeRange.set( -5.5f, 75.13f );
        settings._blendMaps[0]._layers[0]._tileSize.set( 8.f, 8.f );
        settings._blendMaps[0]._layers[2] = { ._material = "std_mud", ._tileSize = { 0.5f, 2.f } };

        vector<TerrainFile> files;
        string error;
        REQUIRE( BuildTerrainFiles( folder._path, settings, files, error ) );
        REQUIRE( WriteTerrainFiles( folder._path, files ) );

        const TerrainFile* samples = FindFile( files, "heightfield.raw" );
        REQUIRE( samples != nullptr );
        CHECK( samples->_bytes.size() == 64u * 64u * sizeof( U16 ) );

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
            U16 width = 0u;
            U16 height = 0u;
            REQUIRE( ImageTools::LoadRGBA8( folder._path, loaded._blendMaps[0]._file, pixels, width, height ) );
            for ( size_t i = 0u; i < pixels.size(); i += 4u )
            {
                CHECK( pixels[i] == U8_MAX );
                CHECK( ( pixels[i + 1u] | pixels[i + 2u] | pixels[i + 3u] ) == 0u );
            }
        }

        SECTION( "Undoing a change restores every file and removes the new ones" )
        {
            vector<TerrainFile> before;
            loaded._blendMaps.emplace_back()._layers[0]._material = "std_cliffs";
            loaded._altitudeRange.y = 20.f;
            REQUIRE( BuildTerrainFiles( folder._path, loaded, files, error ) );
            REQUIRE( ReadTerrainFiles( folder._path, files, before ) );
            REQUIRE( WriteTerrainFiles( folder._path, files ) );

            TerrainSettings changed;
            REQUIRE( LoadTerrainSettings( folder._path, changed ) );
            REQUIRE( changed._blendMaps.size() == 2u );
            CHECK( changed._altitudeRange.y == 20.f );
            CHECK( changed._blendMaps[0]._file != changed._blendMaps[1]._file );
            CHECK( fileExists( folder._path / changed._blendMaps[1]._file ) );

            REQUIRE( WriteTerrainFiles( folder._path, before ) );
            CHECK_FALSE( fileExists( folder._path / changed._blendMaps[1]._file ) );
            TerrainSettings restored;
            REQUIRE( LoadTerrainSettings( folder._path, restored ) );
            CHECK( restored._blendMaps.size() == 1u );
            CHECK( restored._altitudeRange == settings._altitudeRange );
        }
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
        string error;
        REQUIRE( BuildTerrainFiles( folder._path, settings, files, error ) );
        REQUIRE( WriteTerrainFiles( folder._path, files ) );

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

        XML::Document alphaMaps;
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
        for ( const char* name : { "", " Hills", "Hills ", "../Hills", "a/b", "a:b", "Hills." } )
        {
            CAPTURE( name );
            CHECK( TerrainNameProblem( name ) != nullptr );
        }
    }

    TEST_CASE( "Imported heightmaps are resized to the terrain and refused when they are not square", "[terrain][image]" )
    {
        platformInitRunListener::PlatformInit();
        const TemporaryFolder folder;
        const ResourcePath terrain = folder._path / "terrain";

        TerrainSettings settings = PlainSettings();
        settings._heightSource = TerrainHeightSource::FILE;
        vector<TerrainFile> files;
        string error;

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
        U16 centre = 0u;
        std::memcpy( &centre, samples->_bytes.data() + ( 32u * 64u + 32u ) * sizeof( U16 ), sizeof( U16 ) );
        CHECK( std::abs( to_I32( centre ) - 40000 ) <= 1 );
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
        CHECK( text.find( "max=\"20\"" ) != string::npos );
        CHECK( alphaMaps.toString( XML::Indent::FOUR_SPACES ).find( "<TexList" ) != string::npos );
        CHECK( ReadTerrainSettings( descriptor.root(), alphaMaps.root() )._blendMaps[0]._layers[1]._material == "std_cliffs" );
    }
}
