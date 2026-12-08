// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"

#include "Platform/File/Headers/FileManagement.h"

#include <catch2/reporters/catch_reporter_event_listener.hpp>
#include <catch2/reporters/catch_reporter_registrars.hpp>
#include <iostream>

namespace Divide
{

TEST_CASE( "File Existence Check" "[file_management]" )
{
    platformInitRunListener::PlatformInit();

    const ResourcePath invalidFileName{ "abc.cba" };

    const Divide::SysInfo& systemInfo = Divide::const_sysInfo();
    const ResourcePath workingPath = systemInfo._workingDirectory;

    CHECK_TRUE(Divide::pathExists(workingPath));
    CHECK_FALSE(Divide::fileExists(invalidFileName));
}

TEST_CASE( "Path Existence Check" "[file_management]" )
{
    platformInitRunListener::PlatformInit();

    const ResourcePath invalidPath{"abccba"};

    CHECK_TRUE(Divide::pathExists(Divide::Paths::g_assetsLocation));
    CHECK_FALSE(Divide::pathExists(invalidPath));
}

TEST_CASE( "Creating files preserves existing contents unless overwrite is requested", "[file_management]" )
{
    platformInitRunListener::PlatformInit();
    const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path directory = std::filesystem::temp_directory_path() /
                                            ( "divide-create-file-" + std::to_string( suffix ) );
    REQUIRE( std::filesystem::create_directory( directory ) );
    SCOPE_EXIT
    {
        std::error_code error;
        std::filesystem::remove( directory / "nested" / "file.txt", error );
        std::filesystem::remove( directory / "nested", error );
        std::filesystem::remove( directory / "blocker", error );
        std::filesystem::remove( directory, error );
    };

    const std::filesystem::path file = directory / "nested" / "file.txt";
    const ResourcePath filePath{ file.string() };
    REQUIRE( createFile( filePath, false ) );
    REQUIRE( std::filesystem::is_regular_file( file ) );
    {
        std::ofstream output{ file };
        output << "preserve";
        REQUIRE( output.good() );
    }
    REQUIRE( createFile( filePath, false ) );
    {
        std::ifstream input{ file };
        std::string contents;
        input >> contents;
        CHECK( contents == "preserve" );
    }
    REQUIRE( createFile( filePath, true ) );
    CHECK( std::filesystem::file_size( file ) == 0u );

    const std::filesystem::path blocker = directory / "blocker";
    {
        std::ofstream output{ blocker };
        REQUIRE( output.good() );
    }
    CHECK_FALSE( createFile( ResourcePath{ ( blocker / "file.txt" ).string() }, false ) );
}

TEST_CASE( "Replacing writes, write times and directory listings go through the wrappers", "[file_management]" )
{
    platformInitRunListener::PlatformInit();

    const ResourcePath tempRoot = getTemporaryDirectory();
    REQUIRE_FALSE( tempRoot.empty() );
    const ResourcePath directory = tempRoot / Util::StringFormat( "divide-file-wrappers-{}", std::chrono::steady_clock::now().time_since_epoch().count() );
    REQUIRE( createDirectory( directory / "child-a" ) == FileError::NONE );
    REQUIRE( createDirectory( directory / "child-b" ) == FileError::NONE );
    SCOPE_EXIT
    {
        CHECK( removeDirectory( directory ) == FileError::NONE );
        CHECK_FALSE( pathExists( directory ) );
    };

    const std::array<Byte, 3> header{ { Byte{ 1u }, Byte{ 2u }, Byte{ 3u } } };
    const std::array<Byte, 2> payload{ { Byte{ 4u }, Byte{ 5u } } };
    const std::array<std::span<const Byte>, 2> parts{ { std::span<const Byte>{ header }, std::span<const Byte>{ payload } } };
    REQUIRE( writeFileReplacing( directory, "data.bin", parts ) == FileError::NONE );
    CHECK_FALSE( fileExists( directory, "data.bin.tmp" ) );

    std::array<Byte, 8> readBack{};
    size_t readSize = readBack.size();
    REQUIRE( readFile( directory, "data.bin", FileType::BINARY, readBack.data(), readSize ) == FileError::NONE );
    REQUIRE( readSize == 5u );
    CHECK( std::equal( header.begin(), header.end(), readBack.begin() ) );
    CHECK( std::equal( payload.begin(), payload.end(), readBack.begin() + 3 ) );

    // A second write replaces the file in place
    const std::array<std::span<const Byte>, 1> shorter{ { std::span<const Byte>{ payload } } };
    REQUIRE( writeFileReplacing( directory, "data.bin", shorter ) == FileError::NONE );
    readSize = readBack.size();
    REQUIRE( readFile( directory, "data.bin", FileType::BINARY, readBack.data(), readSize ) == FileError::NONE );
    CHECK( readSize == 2u );
    CHECK( writeFileReplacing( directory, "empty.bin", {} ) != FileError::NONE );
    CHECK_FALSE( fileExists( directory, "empty.bin" ) );

    vector<ResourcePath> directories;
    REQUIRE( getAllDirectoriesInDirectory( directory, directories ) );
    eastl::sort( directories.begin(), directories.end(), []( const ResourcePath& lhs, const ResourcePath& rhs ) { return lhs.string() < rhs.string(); } );
    REQUIRE( directories.size() == 2u );
    CHECK( directories[0].string() == "child-a" );
    CHECK( directories[1].string() == "child-b" );

    vector<ResourcePath> files;
    REQUIRE( getFilesInDirectory( directory, files ) );
    REQUIRE( files.size() == 1u );
    CHECK( files[0].string() == "data.bin" );

    // Directories and files both carry a write time that can be set back and read again
    const I64 now = fileSystemTimeNow();
    const I64 lastWeek = now - 7 * 24 * 60 * 60;
    for ( const ResourcePath& target : { directory / "child-a", directory / "data.bin" } )
    {
        REQUIRE( setPathLastWriteTime( target, lastWeek ) == FileError::NONE );
        I64 readTime = 0;
        REQUIRE( pathLastWriteTime( target, readTime ) == FileError::NONE );
        CHECK( readTime == lastWeek );
    }

    I64 missingTime = 0;
    CHECK( pathLastWriteTime( directory / "missing", missingTime ) == FileError::FILE_NOT_FOUND );
    CHECK( setPathLastWriteTime( directory / "missing", now ) == FileError::FILE_NOT_FOUND );
    vector<ResourcePath> none;
    CHECK_FALSE( getAllDirectoriesInDirectory( directory / "missing", none ) );
    CHECK_FALSE( getFilesInDirectory( directory / "missing", none ) );
    CHECK( none.empty() );
}

TEST_CASE( "Extension Check" "[file_management]" )
{
    const ResourcePath file1{"temp.xyz"};
    const ResourcePath file2{"folder/temp.st"};
    const ResourcePath file3{"folder/temp"};
    const char* ext1 = "xyz";
    const char* ext2 = "st";

    CHECK_TRUE(Divide::hasExtension(file1, ext1));
    CHECK_TRUE(Divide::hasExtension(file2, ext2));
    CHECK_FALSE(Divide::hasExtension(file1, ext2));
    CHECK_FALSE(Divide::hasExtension(file3, ext2));
}

TEST_CASE( "Lexically Normal Path Compare" "[file_management]" )
{
    const ResourcePath path1_in{"foo/./bar/.."};
    const ResourcePath path2_in{"foo/.///bar/../"};

    const ResourcePath path_out{"foo/"};

    CHECK_EQUAL(path1_in, path_out);
    CHECK_EQUAL(path2_in, path_out);
}

} //namespace Divide
