// Copyright (c) 2026 DIVIDE-Studio
#include "TemporaryDirectory.h"

#include "Networking/Headers/FileTransfer.h"

#include <cstdlib>

namespace Divide::Networking
{
    namespace
    {
        [[nodiscard]] FileTransferError Resolve( const std::string_view folder, const std::string_view fileName )
        {
            TransferPath path;
            return ResolveTransferPath( ResourcePath{ "root" }, folder, fileName, path );
        }

        [[nodiscard]] std::span<const Byte> AsBytes( const std::string_view text )
        {
            return { reinterpret_cast<const Byte*>( text.data() ), text.size() };
        }

        [[nodiscard]] FileTransferError Receive( FileReceiver& receiver, const U32 requestID, const std::string_view folder, const std::string_view fileName, const std::string_view contents )
        {
            TransferPath path;
            const FileTransferError error = receiver.takeRequest( requestID, folder, fileName, path );
            return error == FileTransferError::NONE ? receiver.store( path, AsBytes( contents ) ) : error;
        }

        const boost::asio::ip::address CLIENT = boost::asio::ip::address_v4::loopback();

        enum class LinkType : U8
        {
            SYMLINK,
            JUNCTION
        };

        /// False if this machine cannot create that kind of link
        [[nodiscard]] bool LinkDirectory( const LinkType type, const ResourcePath& target, const ResourcePath& link )
        {
            if ( type == LinkType::SYMLINK )
            {
                return createSymlink( target, link ) == FileError::NONE;
            }

#if defined(IS_WINDOWS_BUILD)
            const std::string command = "mklink /J \"" + link.fileSystemPath().string() + "\" \"" + target.fileSystemPath().string() + "\" >nul";
            return std::system( command.c_str() ) == 0;
#else
            return false;
#endif
        }
    }

    TEST_CASE( "File transfer paths stay below the root", "[networking_tests][file_transfer]" )
    {
        TransferPath path;
        const ResourcePath root{ "root" };

        REQUIRE( ResolveTransferPath( root, "", "scene.xml", path ) == FileTransferError::NONE );
        CHECK( path._filePath == root / "scene.xml" );
        CHECK( path._folder.empty() );

        // Both slash styles separate folders on every platform and leave in one form
        REQUIRE( ResolveTransferPath( root, "nodes\\props/oak", "Leaf 01.PNG", path ) == FileTransferError::NONE );
        CHECK( path._filePath == root / "nodes" / "props" / "oak" / "Leaf 01.PNG" );
        CHECK( path._folder == "nodes/props/oak" );
        CHECK( path._fileName == "Leaf 01.PNG" );

        CHECK( ResolveTransferPath( ResourcePath{}, "", "scene.xml", path ) == FileTransferError::NO_SCENE_FOLDER );
    }

    TEST_CASE( "File transfer refuses paths that could leave the root or mean different things per platform", "[networking_tests][file_transfer]" )
    {
        const std::string longName = std::string( Config::Networking::MAX_FILE_NAME_LENGTH, 'a' ) + ".xml";

        // Each entry is tried as a folder and as a file name
        const std::string_view components[] = {
            ".", "..", "...", "a.", "a ", " ", "a:b", "C:", "a.xml:stream", "a*", "a?", "a\"", "a<", "a>", "a|", "LONGNA~1",
            "con", "CON", "nul", "Aux.xml", "prn.a.xml", "nul .xml", "com1", "COM0.xml", "lpt9.xml", "conin$", "CONOUT$.xml", "clock$",
            "a\nb", "a\tb", "a\x7f", "caf\xc3\xa9", "\xff\xfe", longName
        };
        for ( const std::string_view component : components )
        {
            CAPTURE( component );
            CHECK( Resolve( component, "a.xml" ) == FileTransferError::INVALID_PATH );
            CHECK( Resolve( "", component ) == FileTransferError::INVALID_PATH );
            CHECK( Resolve( "ok/" + std::string{ component } + "/ok", "a.xml" ) == FileTransferError::INVALID_PATH );
        }

        const std::string_view folders[] = {
            "/", "\\", "/etc", "\\Windows", "//server/share", "\\\\server\\share", "\\\\?\\C:\\a", "\\\\.\\pipe\\a", "C:/a", "C:a", "C:\\a",
            "../a", "..\\a", "a/..", "a\\..\\..\\b", "a/../b", "./a", "a/./b", "a//b", "a\\/b", "a/", "a\\"
        };
        for ( const std::string_view folder : folders )
        {
            CAPTURE( folder );
            CHECK( Resolve( folder, "a.xml" ) == FileTransferError::INVALID_PATH );
        }

        for ( const std::string_view fileName : { "", "a/b.xml", "a\\b.xml", "/a.xml", "\\a.xml", "../a.xml", "..\\a.xml" } )
        {
            CAPTURE( fileName );
            CHECK( Resolve( "", fileName ) == FileTransferError::INVALID_PATH );
        }

        // An embedded terminator would cut the name short for the operating system
        CHECK( Resolve( "", std::string_view{ "a.exe\0.xml", 10u } ) == FileTransferError::INVALID_PATH );

        std::string deepFolder = "a";
        while ( deepFolder.size() <= Config::Networking::MAX_FILE_PATH_LENGTH )
        {
            deepFolder += "/a";
        }
        CHECK( Resolve( deepFolder, "a.xml" ) == FileTransferError::INVALID_PATH );

        // The slash between the folder and the file name counts too
        const std::string halfFolder( 99u, 'a' );
        const std::string halfName = std::string( Config::Networking::MAX_FILE_PATH_LENGTH - halfFolder.size() - 5u, 'b' ) + ".xml";
        CHECK( Resolve( halfFolder, halfName ) == FileTransferError::NONE );
        CHECK( Resolve( halfFolder + "a", halfName ) == FileTransferError::INVALID_PATH );

        // Names that only look like the refused ones
        for ( const std::string_view fileName : { "console.xml", "com10.xml", "comx.xml", "a..b.xml", ".hidden.xml", "nul_.xml" } )
        {
            CAPTURE( fileName );
            CHECK( Resolve( "", fileName ) == FileTransferError::NONE );
        }
    }

    TEST_CASE( "A string without its terminator is not a whole string", "[networking_tests][file_transfer]" )
    {
        using namespace std::string_view_literals;

        CHECK( StartsWithStrings( {}, 0u ) );
        CHECK( StartsWithStrings( AsBytes( "\0\0"sv ), 2u ) );
        CHECK( StartsWithStrings( AsBytes( "props\0tree.dds\0"sv ), 2u ) );
        CHECK( StartsWithStrings( AsBytes( "props\0tree.dds\0data"sv ), 2u ) );
        CHECK_FALSE( StartsWithStrings( {}, 1u ) );
        CHECK_FALSE( StartsWithStrings( AsBytes( "props"sv ), 1u ) );
        CHECK_FALSE( StartsWithStrings( AsBytes( "props\0"sv ), 2u ) );
        CHECK_FALSE( StartsWithStrings( AsBytes( "props\0tree.dds"sv ), 2u ) );
    }

    TEST_CASE( "File transfer carries only data files", "[networking_tests][file_transfer]" )
    {
        for ( const std::string_view extension : Config::Networking::FILE_EXTENSIONS )
        {
            CAPTURE( extension );
            CHECK( Resolve( "", "file." + std::string{ extension } ) == FileTransferError::NONE );
        }

        for ( const std::string_view fileName : { "a.exe", "a.dll", "a.so", "a.dylib", "a.bat", "a.cmd", "a.ps1", "a.sh", "a.py", "a.vbs", "a.js", "a.lnk",
                                                  "a.url", "a.scr", "a.com", "a.msi", "a.luau", "a.lua", "a.LUAU", "a.chai", "a.xml.exe", "a", ".xml", "xml" } )
        {
            CAPTURE( fileName );
            CHECK( Resolve( "", fileName ) == FileTransferError::FILE_TYPE_NOT_ALLOWED );
        }
    }

    TEST_CASE( "The server reads only allowed files inside the scene folder", "[networking_tests][file_transfer]" )
    {
        platformInitRunListener::PlatformInit();
        const TemporaryDirectory directory( "divide-transfer-read" );
        const ResourcePath scene = directory._path / "scene";
        WriteBinary( scene / "props", "tree.xml", "contents" );
        WriteBinary( scene, "script.luau", "script" );
        WriteBinary( directory._path, "secret.xml", "secret" );

        SentFileBytes sent;
        vector<Byte> data;
        REQUIRE( ReadTransferFile( scene, "props", "tree.xml", CLIENT, sent, data ) == FileTransferError::NONE );
        CHECK( std::ranges::equal( std::span<const Byte>{ data }, AsBytes( "contents" ) ) );

        data.clear();
        CHECK( ReadTransferFile( scene, "..", "secret.xml", CLIENT, sent, data ) == FileTransferError::INVALID_PATH );
        CHECK( ReadTransferFile( scene, directory._path.string(), "secret.xml", CLIENT, sent, data ) == FileTransferError::INVALID_PATH );
        CHECK( ReadTransferFile( scene, "", "script.luau", CLIENT, sent, data ) == FileTransferError::FILE_TYPE_NOT_ALLOWED );
        CHECK( ReadTransferFile( scene, "", "missing.xml", CLIENT, sent, data ) == FileTransferError::FILE_UNAVAILABLE );
        CHECK( ReadTransferFile( ResourcePath{}, "props", "tree.xml", CLIENT, sent, data ) == FileTransferError::NO_SCENE_FOLDER );
        REQUIRE( createDirectory( scene / "folder.xml" ) == FileError::NONE );
        CHECK( ReadTransferFile( scene, "", "folder.xml", CLIENT, sent, data ) == FileTransferError::FILE_UNAVAILABLE );

        const std::string large( Config::Networking::MAX_FILE_BYTES + 1u, 'x' );
        WriteBinary( scene, "large.txt", large );
        WriteBinary( scene, "largest.txt", std::string_view{ large }.substr( 1u ) );
        CHECK( ReadTransferFile( scene, "", "large.txt", CLIENT, sent, data ) == FileTransferError::FILE_TOO_LARGE );
        CHECK( data.empty() );
        CHECK( ReadTransferFile( scene, "", "largest.txt", CLIENT, sent, data ) == FileTransferError::NONE );

        // Only sent files count
        CHECK( sent.check( CLIENT, Config::Networking::MAX_SESSION_FILE_BYTES - 8u - Config::Networking::MAX_FILE_BYTES ) == FileTransferError::NONE );

        data.clear();
        sent.add( CLIENT, Config::Networking::MAX_SESSION_FILE_BYTES - 8u - Config::Networking::MAX_FILE_BYTES - 7u );
        CHECK( ReadTransferFile( scene, "props", "tree.xml", CLIENT, sent, data ) == FileTransferError::SESSION_LIMIT_REACHED );
        CHECK( data.empty() );
        CHECK( sent.check( CLIENT, 7u ) == FileTransferError::NONE );
    }

    TEST_CASE( "The server counts sent files per client network and in total", "[networking_tests][file_transfer]" )
    {
        constexpr U64 clientLimit = Config::Networking::MAX_SESSION_FILE_BYTES;
        constexpr U64 serverLimit = Config::Networking::MAX_SERVER_FILE_BYTES;
        const auto address        = []( const std::string_view text ) { return boost::asio::ip::make_address( text ); };

        SentFileBytes sent;
        CHECK( sent.check( address( "192.0.2.1" ), clientLimit ) == FileTransferError::NONE );
        CHECK( sent.check( address( "192.0.2.1" ), clientLimit + 1u ) == FileTransferError::SESSION_LIMIT_REACHED );
        sent.add( address( "192.0.2.1" ), clientLimit );
        CHECK( sent.check( address( "192.0.2.1" ), 1u ) == FileTransferError::SESSION_LIMIT_REACHED );
        CHECK( sent.check( address( "::ffff:192.0.2.1" ), 1u ) == FileTransferError::SESSION_LIMIT_REACHED );
        CHECK( sent.check( address( "192.0.2.2" ), clientLimit ) == FileTransferError::NONE );

        // A new address below the same prefix is the same client
        sent.add( address( "2001:db8:0:1::1" ), clientLimit );
        CHECK( sent.check( address( "2001:db8:0:1:ffff:ffff:ffff:ffff" ), 1u ) == FileTransferError::SESSION_LIMIT_REACHED );
        CHECK( sent.check( address( "2001:db8:0:2::1" ), clientLimit ) == FileTransferError::NONE );

        for ( U32 i = 0u; i < serverLimit / clientLimit - 2u; ++i )
        {
            const boost::asio::ip::address_v4 client{ 0x0A000000u + i };
            REQUIRE( sent.check( client, clientLimit ) == FileTransferError::NONE );
            sent.add( client, clientLimit );
        }
        CHECK( sent.check( address( "192.0.2.2" ), 1u ) == FileTransferError::SERVER_LIMIT_REACHED );

        SentFileBytes manyClients;
        for ( U32 i = 0u; i < Config::Networking::MAX_FILE_CLIENT_NETWORKS; ++i )
        {
            const boost::asio::ip::address_v4 client{ 0x0A000000u + i };
            REQUIRE( manyClients.check( client, 1u ) == FileTransferError::NONE );
            manyClients.add( client, 1u );
        }
        CHECK( manyClients.check( address( "192.0.2.1" ), 1u ) == FileTransferError::SERVER_LIMIT_REACHED );
        CHECK( manyClients.check( address( "10.0.0.0" ), 1u ) == FileTransferError::NONE );
    }

    TEST_CASE( "The server keeps node saves and received files to itself", "[networking_tests][file_transfer]" )
    {
        platformInitRunListener::PlatformInit();
        const TemporaryDirectory directory( "divide-transfer-private" );
        const ResourcePath& scene = directory._path;
        WriteBinary( scene / "nodes", "save.xml", "save" );
        WriteBinary( scene / "nodes" / "deep", "save.xml", "save" );
        WriteBinary( scene / Config::Networking::RECEIVED_FOLDER_NAME, "other.xml", "other" );
        WriteBinary( scene / "props" / "nodes", "shared.xml", "shared" );
        WriteBinary( scene, "nodes.xml", "shared" );

        SentFileBytes sent;
        vector<Byte> data;
        const auto read = [&]( const std::string_view folder, const std::string_view fileName )
        {
            return ReadTransferFile( scene, folder, fileName, CLIENT, sent, data );
        };
        CHECK( read( "nodes", "save.xml" ) == FileTransferError::PRIVATE_FOLDER );
        CHECK( read( "nodes/deep", "save.xml" ) == FileTransferError::PRIVATE_FOLDER );
        CHECK( read( Config::Networking::RECEIVED_FOLDER_NAME, "other.xml" ) == FileTransferError::PRIVATE_FOLDER );
        // Missing on a disk that tells the two spellings apart
        CHECK( read( "NODES", "save.xml" ) != FileTransferError::NONE );
        CHECK( read( "received", "other.xml" ) != FileTransferError::NONE );
        CHECK( data.empty() );

        CHECK( read( "props/nodes", "shared.xml" ) == FileTransferError::NONE );
        CHECK( read( "", "nodes.xml" ) == FileTransferError::NONE );

        if ( !LinkDirectory( LinkType::JUNCTION, scene / "nodes", scene / "link" ) &&
             !LinkDirectory( LinkType::SYMLINK, scene / "nodes", scene / "link" ) )
        {
            SKIP( "This machine cannot create links" );
        }
        CHECK( read( "link", "save.xml" ) == FileTransferError::PRIVATE_FOLDER );
    }

    TEST_CASE( "Links and junctions cannot lead a file transfer out of the scene folder", "[networking_tests][file_transfer]" )
    {
        platformInitRunListener::PlatformInit();
        const TemporaryDirectory directory( "divide-transfer-links" );
        const ResourcePath scene   = directory._path / "scene";
        const ResourcePath outside = directory._path / "outside";
        WriteBinary( scene, "own.xml", "own" );
        WriteBinary( outside, "secret.xml", "secret" );

        const LinkType type = GENERATE( LinkType::SYMLINK, LinkType::JUNCTION );
        CAPTURE( to_base( type ) );
        const ResourcePath received = scene / Config::Networking::RECEIVED_FOLDER_NAME;

        SECTION( "Reading through a link" )
        {
            if ( !LinkDirectory( type, outside, scene / "link" ) )
            {
                SKIP( "This machine cannot create that kind of link" );
            }
            REQUIRE( fileExists( scene / "link" / "secret.xml" ) );
            SentFileBytes sent;
            vector<Byte> data;
            CHECK( ReadTransferFile( scene, "link", "secret.xml", CLIENT, sent, data ) == FileTransferError::OUTSIDE_SCENE_FOLDER );
            CHECK( data.empty() );
        }

        SECTION( "Writing through a link" )
        {
            // The link to the scene itself stays inside it but would let a received file replace one of the project's own
            const auto [target, link, folder] = GENERATE( table<std::string_view, std::string_view, std::string_view>( {
                { "outside", "", "" },
                { "outside", "", "new/deep" },
                { "scene", "", "" },
                { "outside", "nodes", "nodes" },
                { "outside", "nodes", "nodes/new" } } ) );
            CAPTURE( target, link, folder );

            if ( !link.empty() )
            {
                REQUIRE( createDirectory( received ) == FileError::NONE );
            }
            if ( !LinkDirectory( type, directory._path / target, link.empty() ? received : received / link ) )
            {
                SKIP( "This machine cannot create that kind of link" );
            }

            FileReceiver receiver;
            receiver.sceneFolder( scene );
            FileRequest request;
            REQUIRE( receiver.request( folder, "own.xml", request ) == FileTransferError::NONE );
            CHECK( Receive( receiver, request._id, folder, "own.xml", "attack" ) == FileTransferError::OUTSIDE_SCENE_FOLDER );
            CHECK( ReadBinary( scene, "own.xml" ) == "own" );
            CHECK( numberOfFilesInDirectory( outside ) == 1u );
            CHECK_FALSE( pathExists( outside / "new" ) );
        }
    }

    TEST_CASE( "A link cannot give a script an allowed file type", "[networking_tests][file_transfer]" )
    {
        platformInitRunListener::PlatformInit();
        const TemporaryDirectory directory( "divide-transfer-file-link" );
        WriteBinary( directory._path, "script.luau", "script" );
        WriteBinary( directory._path, "data.txt", "data" );
        if ( createSymlink( directory._path / "script.luau", directory._path / "script.xml" ) != FileError::NONE )
        {
            SKIP( "This machine cannot create symbolic links" );
        }
        REQUIRE( createSymlink( directory._path / "data.txt", directory._path / "alias.xml" ) == FileError::NONE );

        SentFileBytes sent;
        vector<Byte> data;
        CHECK( ReadTransferFile( directory._path, "", "script.xml", CLIENT, sent, data ) == FileTransferError::FILE_TYPE_NOT_ALLOWED );
        CHECK( ReadTransferFile( directory._path, "", "alias.xml", CLIENT, sent, data ) == FileTransferError::NONE );
        CHECK( std::ranges::equal( std::span<const Byte>{ data }, AsBytes( "data" ) ) );
    }

    TEST_CASE( "A client stores each requested file once and apart from the project's files", "[networking_tests][file_transfer]" )
    {
        platformInitRunListener::PlatformInit();
        const TemporaryDirectory directory( "divide-transfer-store" );
        const ResourcePath scene    = directory._path / "scene";
        const ResourcePath received = scene / Config::Networking::RECEIVED_FOLDER_NAME;
        WriteBinary( scene, "own.xml", "own" );

        FileReceiver receiver;
        FileRequest request;
        CHECK( receiver.request( "", "own.xml", request ) == FileTransferError::NO_SCENE_FOLDER );
        receiver.sceneFolder( scene );

        CHECK( Receive( receiver, request._id, "", "own.xml", "early" ) == FileTransferError::NOT_REQUESTED );
        REQUIRE( receiver.request( "", "own.xml", request ) == FileTransferError::NONE );
        CHECK( receiver.request( "", "own.xml", request ) == FileTransferError::ALREADY_REQUESTED );

        // A different file does not use up the request
        CHECK( Receive( receiver, request._id, "", "other.xml", "x" ) == FileTransferError::NOT_REQUESTED );
        CHECK( Receive( receiver, request._id, "nodes", "own.xml", "x" ) == FileTransferError::NOT_REQUESTED );
        CHECK( Receive( receiver, request._id, "", "OWN.xml", "x" ) == FileTransferError::NOT_REQUESTED );
        CHECK( Receive( receiver, request._id, "..", "own.xml", "x" ) == FileTransferError::INVALID_PATH );
        CHECK_FALSE( entryExists( received ) );

        CHECK( Receive( receiver, request._id, "", "own.xml", "first" ) == FileTransferError::NONE );
        CHECK( Receive( receiver, request._id, "", "own.xml", "second" ) == FileTransferError::NOT_REQUESTED );
        CHECK( ReadBinary( received, "own.xml" ) == "first" );
        CHECK( ReadBinary( scene, "own.xml" ) == "own" );

        // Asking again replaces the received copy and leaves no temporary file
        REQUIRE( receiver.request( "", "own.xml", request ) == FileTransferError::NONE );
        CHECK( Receive( receiver, request._id, "", "own.xml", "third" ) == FileTransferError::NONE );
        CHECK( ReadBinary( received, "own.xml" ) == "third" );
        CHECK( numberOfFilesInDirectory( received ) == 1u );

        // The request belongs to the scene that made it
        REQUIRE( receiver.request( "", "late.xml", request ) == FileTransferError::NONE );
        receiver.sceneFolder( directory._path / "next" );
        const U32 lateID = request._id;
        CHECK( Receive( receiver, lateID, "", "late.xml", "late" ) == FileTransferError::NOT_REQUESTED );

        // A late reply cannot answer a newer request for the same name either, not even after joining again
        const bool joinsAgain = GENERATE( false, true );
        CAPTURE( joinsAgain );
        if ( joinsAgain )
        {
            receiver.reset();
        }
        REQUIRE( receiver.request( "", "late.xml", request ) == FileTransferError::NONE );
        CHECK( Receive( receiver, lateID, "", "late.xml", "late" ) == FileTransferError::NOT_REQUESTED );
        CHECK( Receive( receiver, request._id, "", "late.xml", "new" ) == FileTransferError::NONE );
        CHECK( ReadBinary( directory._path / "next" / Config::Networking::RECEIVED_FOLDER_NAME, "late.xml" ) == "new" );
    }

    TEST_CASE( "A client limits the size and number of received files", "[networking_tests][file_transfer]" )
    {
        platformInitRunListener::PlatformInit();
        const TemporaryDirectory directory( "divide-transfer-limits" );

        FileReceiver receiver;
        receiver.sceneFolder( directory._path );
        FileRequest request;

        std::array<U32, Config::Networking::MAX_OPEN_FILE_REQUESTS> requestIDs{};
        for ( size_t i = 0u; i < requestIDs.size(); ++i )
        {
            REQUIRE( receiver.request( "", std::to_string( i ) + ".txt", request ) == FileTransferError::NONE );
            requestIDs[i] = request._id;
        }
        CHECK( receiver.request( "", "more.txt", request ) == FileTransferError::TOO_MANY_REQUESTS );
        CHECK( Receive( receiver, requestIDs[0], "", "0.txt", "" ) == FileTransferError::FILE_UNAVAILABLE );
        CHECK( receiver.request( "", "more.txt", request ) == FileTransferError::NONE );

        const std::string large( Config::Networking::MAX_FILE_BYTES + 1u, 'x' );
        CHECK( Receive( receiver, requestIDs[1], "", "1.txt", large ) == FileTransferError::FILE_TOO_LARGE );

        const std::string_view largest = std::string_view{ large }.substr( 1u );
        const size_t fileCount         = to_size( Config::Networking::MAX_SESSION_FILE_BYTES / largest.size() );
        for ( size_t i = 2u; i < fileCount + 2u; ++i )
        {
            REQUIRE( Receive( receiver, requestIDs[i], "", std::to_string( i ) + ".txt", largest ) == FileTransferError::NONE );
        }
        CHECK( Receive( receiver, requestIDs[20], "", "20.txt", "x" ) == FileTransferError::SESSION_LIMIT_REACHED );
        CHECK_FALSE( fileExists( directory._path / Config::Networking::RECEIVED_FOLDER_NAME / "20.txt" ) );

        receiver.reset();
        CHECK( Receive( receiver, requestIDs[21], "", "21.txt", "x" ) == FileTransferError::NOT_REQUESTED );
        // Joining again allows new transfers, but no more disk space
        const ResourcePath received = directory._path / Config::Networking::RECEIVED_FOLDER_NAME;
        REQUIRE( receiver.request( "", "21.txt", request ) == FileTransferError::NONE );
        CHECK( Receive( receiver, request._id, "", "21.txt", "x" ) == FileTransferError::RECEIVED_FOLDER_FULL );
        CHECK_FALSE( fileExists( received / "21.txt" ) );
        REQUIRE( receiver.request( "", "2.txt", request ) == FileTransferError::NONE );
        CHECK( Receive( receiver, request._id, "", "2.txt", largest ) == FileTransferError::NONE );

        // A shorter replacement frees the difference, files in subfolders count too
        REQUIRE( receiver.request( "", "2.txt", request ) == FileTransferError::NONE );
        CHECK( Receive( receiver, request._id, "", "2.txt", largest.substr( 2u ) ) == FileTransferError::NONE );
        REQUIRE( receiver.request( "props", "21.txt", request ) == FileTransferError::NONE );
        CHECK( Receive( receiver, request._id, "props", "21.txt", "xy" ) == FileTransferError::NONE );
        receiver.reset();
        REQUIRE( receiver.request( "", "22.txt", request ) == FileTransferError::NONE );
        CHECK( Receive( receiver, request._id, "", "22.txt", "x" ) == FileTransferError::RECEIVED_FOLDER_FULL );
    }
}
