// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "Platform/File/Headers/FileManagement.h"

#include "Core/Headers/Configuration.h"
#include "Utility/Headers/XMLParser.h"

namespace Divide
{
    TEST_CASE( "XML configuration loading reports errors and restores backups", "[configuration][xml]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const std::filesystem::path directory = getTemporaryDirectory().fileSystemPath() /
                                                ( "divide-xml-loading-" + std::to_string( suffix ) );
        REQUIRE( createDirectory( ResourcePath{ directory } ) == FileError::NONE );
        constexpr const char* fileName = "config{failure}.xml";
        const std::filesystem::path file = directory / fileName;
        const std::filesystem::path backup = directory / "config{failure}.xml.bak";
        SCOPE_EXIT
        {
            const FileError removeError = removeDirectory( ResourcePath{ directory } );
            DIVIDE_UNUSED( removeError );
        };

        const ResourcePath path{ directory.string() };
        Configuration config{};
        config.runtime.assetLoaderThreads = 3;

        SECTION( "an explicit legacy Off overrides inherited High quality" )
        {
            constexpr std::string_view legacy = "<config><terrain><parallaxMode>0</parallaxMode></terrain></config>";
            REQUIRE( writeFile( path, fileName, legacy.data(), legacy.size(), FileType::TEXT ) == FileError::NONE );
            config.rendering.parallax.quality = 2u;
            REQUIRE( XML::loadFromXML( config, path, fileName ) );
            CHECK( config.rendering.parallax.quality == 0u );
        }

        SECTION( "terrain can disable height blending while keeping occlusion mapping" )
        {
            constexpr std::string_view legacy = "<config><terrain><parallaxMode>2</parallaxMode></terrain></config>";
            REQUIRE( writeFile( path, fileName, legacy.data(), legacy.size(), FileType::TEXT ) == FileError::NONE );
            REQUIRE( XML::loadFromXML( config, path, fileName ) );
            CHECK( config.terrain.heightBlend );
            CHECK( config.rendering.parallax.quality == 2u );
            config.rendering.parallax.quality    = 1u;
            config.rendering.parallax.selfShadow = true;
            config.terrain.heightBlend = false;
            REQUIRE( XML::saveToXML( config, path, fileName ) );
            Configuration restored{};
            REQUIRE( XML::loadFromXML( restored, path, fileName ) );
            CHECK_FALSE( restored.terrain.heightBlend );
            CHECK( restored.rendering.parallax.quality == 1u );
            CHECK( restored.rendering.parallax.selfShadow );
        }

        SECTION( "a directory without a backup fails" )
        {
            REQUIRE( createDirectory( ResourcePath{ file } ) == FileError::NONE );
            CHECK_FALSE( XML::loadFromXML( config, path, fileName ) );
            CHECK( pathExists( ResourcePath{ file } ) );
            CHECK( config.runtime.assetLoaderThreads == 3 );
        }

        SECTION( "a directory remains intact when its backup cannot be restored" )
        {
            REQUIRE( createDirectory( ResourcePath{ file } ) == FileError::NONE );
            {
                std::ofstream output{ backup };
                output << "<config><runtime><assetLoaderThreads>7</assetLoaderThreads></runtime></config>";
                REQUIRE( output.good() );
            }
            CHECK_FALSE( XML::loadFromXML( config, path, fileName ) );
            CHECK( pathExists( ResourcePath{ file } ) );
            CHECK( fileExists( ResourcePath{ backup } ) );
            CHECK( config.runtime.assetLoaderThreads == 3 );
        }

        SECTION( "a directory cannot be overwritten by an XML save" )
        {
            REQUIRE( createDirectory( ResourcePath{ file } ) == FileError::NONE );
            CHECK_FALSE( XML::saveToXML( config, path, fileName ) );
            CHECK( pathExists( ResourcePath{ file } ) );
        }

        SECTION( "a direct XML read reports an I/O failure and keeps the document" )
        {
            REQUIRE( createDirectory( ResourcePath{ file } ) == FileError::NONE );
            XML::Document document;
            document.root().appendChild( "existing" ).setValue( 11 );
            CHECK_FALSE( XML::readXML( ResourcePath{ file.string() }, document ) );
            CHECK( document.root().child( "existing" ).value( 0 ) == 11 );
        }

        SECTION( "a missing file is restored from its backup" )
        {
            {
                std::ofstream output{ backup };
                output << "<config><runtime><assetLoaderThreads>7</assetLoaderThreads></runtime></config>";
                REQUIRE( output.good() );
            }
            REQUIRE( XML::loadFromXML( config, path, fileName ) );
            CHECK( fileExists( ResourcePath{ file } ) );
            CHECK( config.runtime.assetLoaderThreads == 7 );
        }

        SECTION( "malformed XML fails without changing the configuration" )
        {
            {
                std::ofstream output{ file };
                output << "<config><runtime>";
                REQUIRE( output.good() );
            }
            CHECK_FALSE( XML::loadFromXML( config, path, fileName ) );
            CHECK( config.runtime.assetLoaderThreads == 3 );
        }
    }

    TEST_CASE( "XML save snapshots write their files later and honour backup policies", "[xml][scene_save]" )
    {
        platformInitRunListener::PlatformInit();
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const std::filesystem::path directory = getTemporaryDirectory().fileSystemPath() /
                                                ( "divide-xml-snapshot-" + std::to_string( suffix ) );
        REQUIRE( createDirectory( ResourcePath{ directory } ) == FileError::NONE );
        SCOPE_EXIT
        {
            const FileError removeError = removeDirectory( ResourcePath{ directory } );
            DIVIDE_UNUSED( removeError );
        };

        const ResourcePath folder{ directory.string() };
        const auto writeText = [&]( const char* name, const char* text )
        {
            std::ofstream output{ directory / name };
            output << text;
            REQUIRE( output.good() );
        };
        const auto readValue = [&]( const char* name )
        {
            XML::Document document;
            if ( !XML::readXML( folder / name, document ) )
            {
                return -1;
            }
            return document.root().child( "value" ).value( -1 );
        };

        writeText( "existing.xml", "<value>1</value>" );

        XML::SaveSnapshot snapshot{};
        snapshot._directories.emplace_back( folder / "nested" );
        {
            XML::FileSnapshot& file = snapshot._files.emplace_back();
            file._folder = folder;
            file._fileName = "existing.xml";
            file._backupSource = file._fileName;
            file._backup = XML::FileSnapshot::Backup::IF_PRESENT;
            file._progressMessage = "existing";
            file._document.root().appendChild( "value" ).setValue( 2 );
        }
        {
            XML::FileSnapshot& file = snapshot._files.emplace_back();
            file._folder = folder;
            file._fileName = "new.xml";
            file._backupSource = file._fileName;
            file._backup = XML::FileSnapshot::Backup::IF_PRESENT;
            file._document.root().appendChild( "value" ).setValue( 3 );
        }
        {
            XML::FileSnapshot& file = snapshot._files.emplace_back();
            file._folder = folder / "nested";
            file._fileName = "node.xml";
            file._progressMessage = "node";
            file._document.root().appendChild( "value" ).setValue( 4 );
        }
        {
            XML::FileSnapshot& file = snapshot._files.emplace_back();
            file._folder = folder;
            file._fileName = "needsBackup.xml";
            file._backupSource = "missingSource.xml";
            file._backup = XML::FileSnapshot::Backup::REQUIRED_TO_WRITE;
            file._document.root().appendChild( "value" ).setValue( 5 );
        }

        CHECK( readValue( "existing.xml" ) == 1 );
        CHECK_FALSE( entryExists( ResourcePath{ directory / "nested" } ) );

        vector<string> messages;
        CHECK( XML::writeSnapshot( snapshot, [&messages]( const std::string_view message )
        {
            messages.emplace_back( message.data(), message.size() );
        } ) == XML::WriteResult::COMPLETE );

        CHECK( messages == vector<string>{ "existing", "node" } );
        CHECK( readValue( "existing.xml" ) == 2 );
        CHECK( readValue( "existing.xml.bak" ) == 1 );
        CHECK( readValue( "new.xml" ) == 3 );
        CHECK_FALSE( entryExists( ResourcePath{ directory / "new.xml.bak" } ) );
        CHECK( readValue( "nested/node.xml" ) == 4 );
        CHECK_FALSE( entryExists( ResourcePath{ directory / "needsBackup.xml" } ) );

        writeText( "missingSource.xml", "<value>6</value>" );
        CHECK( XML::writeSnapshot( snapshot, {} ) == XML::WriteResult::COMPLETE );
        CHECK( readValue( "needsBackup.xml" ) == 5 );
        CHECK( readValue( "missingSource.xml.bak" ) == 6 );
    }

    TEST_CASE( "An XML save snapshot names the nodes whose files were written", "[xml][scene_save]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const ResourcePath folder = getTemporaryDirectory() / ( "divide-xml-written-nodes-" + std::to_string( suffix ) );
        REQUIRE( createDirectory( folder ) == FileError::NONE );
        SCOPE_EXIT
        {
            const FileError removeError = removeDirectory( folder );
            DIVIDE_UNUSED( removeError );
        };

        XML::SaveSnapshot snapshot{};
        const auto addFile = [&]( const I64 nodeGUID, const ResourcePath& fileFolder ) -> XML::FileSnapshot&
        {
            XML::FileSnapshot& file = snapshot._files.emplace_back();
            file._folder = fileFolder;
            file._fileName = ( "node" + std::to_string( nodeGUID ) + ".xml" ).c_str();
            file._nodeGUID = nodeGUID;
            file._transformFileID = to_U64( nodeGUID + 100 );
            file._document.root().appendChild( "value" ).setValue( 1 );
            return file;
        };

        addFile( 9, folder );
        XML::FileSnapshot& skipped = addFile( 3, folder );
        skipped._backupSource = "missingSource.xml";
        skipped._backup = XML::FileSnapshot::Backup::REQUIRED_TO_WRITE;
        addFile( -1, folder );

        // A skipped file is no failure, but it was not written
        CHECK( XML::writeSnapshot( snapshot, {} ) == XML::WriteResult::COMPLETE );
        CHECK( *snapshot._writtenNodes == vector<XML::WrittenNode>{ { 9, 109u } } );

        addFile( 7, folder / "missingFolder" );
        addFile( 5, folder );
        CHECK( XML::writeSnapshot( snapshot, {} ) == XML::WriteResult::FAILED );
        CHECK( *snapshot._writtenNodes == vector<XML::WrittenNode>{ { 5, 105u }, { 9, 109u } } );

        // Two nodes with the same file name: the file has the values of the later one
        addFile( 4, folder )._fileName = "node9.xml";
        CHECK( XML::writeSnapshot( snapshot, {} ) == XML::WriteResult::FAILED );
        CHECK( *snapshot._writtenNodes == vector<XML::WrittenNode>{ { 4, 104u }, { 5, 105u }, { 9, 104u } } );

        dvd_erase_if( snapshot._files, []( const XML::FileSnapshot& file ) { return file._nodeGUID == 7; } );
        CHECK( XML::writeSnapshot( snapshot, {} ) == XML::WriteResult::COMPLETE );
        XML::FileSnapshot& replaced = snapshot._files.front();
        REQUIRE( replaced._nodeGUID == 9 );
        replaced._transformEdited = true;
        CHECK( XML::writeSnapshot( snapshot, {} ) == XML::WriteResult::EDIT_REPLACED );
        replaced._transformFileID = 104u;
        CHECK( XML::writeSnapshot( snapshot, {} ) == XML::WriteResult::COMPLETE );
    }

    TEST_CASE( "Scene asset entries read generated marks and count repeated sibling names", "[xml][scene_load]" )
    {
        const std::string_view assets{ R"(<node name="Root" type="TRANSFORM">
            <node name="Soldier" type="MESH">
                <node name="Soldier_0" type="SUBMESH"/>
                <node name="spine" type="TRANSFORM"/>
                <node name="spine" type="TRANSFORM" generated="true">
                    <node name="neck" type="TRANSFORM" generated="true"/>
                </node>
                <node name="spine" type="TRANSFORM" generated="true"/>
                <node name="Probe" type="TRANSFORM"/>
            </node>
        </node>)" };
        XML::Document document;
        REQUIRE( document.parse( assets, XML::Whitespace::TRIM, "assets" ) );

        XML::SceneNode root{};
        XML::ReadSceneNode( document.root().child( "node" ), root );

        CHECK( root.name == "Root" );
        CHECK( root.typeHash == _ID( "TRANSFORM" ) );
        CHECK_FALSE( root.generated );
        REQUIRE( root.children.size() == 1u );

        const XML::SceneNode& mesh = root.children[0];
        CHECK( mesh.typeHash == _ID( "MESH" ) );
        REQUIRE( mesh.children.size() == 5u );

        CHECK_FALSE( mesh.children[0].generated );
        CHECK( mesh.children[0].typeHash == _ID( "SUBMESH" ) );

        // A hand-added node named like a generated one does not shift the generated nodes' indices
        CHECK( mesh.children[1].name == "spine" );
        CHECK_FALSE( mesh.children[1].generated );
        CHECK( mesh.children[1].sameNameIndex == 0u );

        CHECK( mesh.children[2].generated );
        CHECK( mesh.children[2].sameNameIndex == 0u );
        REQUIRE( mesh.children[2].children.size() == 1u );
        CHECK( mesh.children[2].children[0].name == "neck" );
        CHECK( mesh.children[2].children[0].generated );

        CHECK( mesh.children[3].name == "spine" );
        CHECK( mesh.children[3].generated );
        CHECK( mesh.children[3].sameNameIndex == 1u );

        CHECK( mesh.children[4].name == "Probe" );
        CHECK_FALSE( mesh.children[4].generated );
        CHECK( mesh.children[4].sameNameIndex == 0u );
    }
}
