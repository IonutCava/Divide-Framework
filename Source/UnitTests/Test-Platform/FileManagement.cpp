// Copyright (c) 2026 DIVIDE-Studio
#include "TemporaryDirectory.h"

#include <catch2/reporters/catch_reporter_event_listener.hpp>
#include <catch2/reporters/catch_reporter_registrars.hpp>
#include <iostream>

namespace Divide
{

namespace
{
    void WriteText( const ResourcePath& directory, const std::string_view fileName, const std::string_view text )
    {
        REQUIRE( writeFile( directory, fileName, text.data(), text.size(), FileType::TEXT ) == FileError::NONE );
    }

    [[nodiscard]] bool ContainsEntry( const vector<DirectoryEntry>& entries, const std::string_view relativePath, const FileSystemEntryType type )
    {
        return std::any_of( entries.cbegin(), entries.cend(), [&]( const DirectoryEntry& entry )
        {
            return entry._path == relativePath && entry._type == type;
        });
    }

    // Any name in the standard file system namespace other than the path value type is a file system operation
    [[nodiscard]] bool UsesFileSystemDirectly( const std::string_view text, const bool mayIncludeHeader )
    {
        constexpr std::string_view fileSystemNamespace = "std::" "filesystem";
        constexpr std::string_view fileSystemInclude = "<" "filesystem>";
        constexpr std::string_view allowedName = "path";

        if ( !mayIncludeHeader && text.find( fileSystemInclude ) != std::string_view::npos )
        {
            return true;
        }

        const auto isIdentifierChar = []( const char c ) noexcept
        {
            return ( c >= 'a' && c <= 'z' ) || ( c >= 'A' && c <= 'Z' ) || ( c >= '0' && c <= '9' ) || c == '_';
        };

        for ( size_t position = text.find( fileSystemNamespace ); position != std::string_view::npos; position = text.find( fileSystemNamespace, position + 1u ) )
        {
            const std::string_view rest = text.substr( position + fileSystemNamespace.size() );
            if ( !rest.starts_with( "::" ) )
            {
                // A namespace alias or using-directive hides every later call from this scan
                const size_t next = rest.find_first_not_of( " \t" );
                if ( next != std::string_view::npos && rest[next] == ';' )
                {
                    return true;
                }
                continue;
            }

            const std::string_view name = rest.substr( 2u );
            if ( !name.starts_with( allowedName ) || ( name.size() > allowedName.size() && isIdentifierChar( name[allowedName.size()] ) ) )
            {
                return true;
            }
        }

        return false;
    }
}

TEST_CASE( "Creating files preserves existing contents unless overwrite is requested", "[file_management]" )
{
    platformInitRunListener::PlatformInit();
    const TemporaryDirectory temporary( "divide-create-file" );
    const ResourcePath& directory = temporary._path;

    const ResourcePath nestedDirectory = directory / "nested";
    const ResourcePath filePath = nestedDirectory / "file.txt";
    REQUIRE( createFile( filePath, false ) );
    REQUIRE( fileExists( filePath ) );
    WriteText( nestedDirectory, "file.txt", "preserve" );
    REQUIRE( createFile( filePath, false ) );
    string contents;
    REQUIRE( readFile( nestedDirectory, "file.txt", FileType::TEXT, contents ) == FileError::NONE );
    CHECK( contents == "preserve" );
    REQUIRE( createFile( filePath, true ) );
    U64 size = 1u;
    REQUIRE( fileSize( filePath, size ) == FileError::NONE );
    CHECK( size == 0u );

    WriteText( directory, "blocker", "x" );
    CHECK_FALSE( createFile( directory / "blocker" / "file.txt", false ) );
}

TEST_CASE( "createNewFile claims a path only when nothing already exists", "[file_management]" )
{
    platformInitRunListener::PlatformInit();
    const TemporaryDirectory temporary( "divide-create-new-file" );
    const ResourcePath& directory = temporary._path;

    const ResourcePath filePath = directory / "exclusive.txt";
    REQUIRE( createNewFile( filePath ) );
    REQUIRE( fileExists( filePath ) );
    CHECK_FALSE( createNewFile( filePath ) );
    WriteText( directory, "exclusive.txt", "owned" );
    CHECK_FALSE( createNewFile( filePath ) );
    string contents;
    REQUIRE( readFile( directory, "exclusive.txt", FileType::TEXT, contents ) == FileError::NONE );
    CHECK( contents == "owned" );
}

TEST_CASE( "copyFileIntoFolder keeps the files that are already there", "[file_management]" )
{
    platformInitRunListener::PlatformInit();
    const TemporaryDirectory temporary( "divide-copy-into-folder" );
    const ResourcePath& directory = temporary._path;
    const ResourcePath folder = directory / "assets" / "images";
    REQUIRE( createDirectory( directory / "other" ) == FileError::NONE );
    WriteText( directory, "leaf.txt", "first" );
    WriteText( directory / "other", "leaf.txt", "second" );

    bool isNew = false;
    string name = "leaf.txt";
    REQUIRE( copyFileIntoFolder( directory / "leaf.txt", folder, name, isNew ) == FileError::NONE );
    CHECK( name == "leaf.txt" );
    CHECK( isNew );

    // The same content again needs no second copy
    REQUIRE( copyFileIntoFolder( directory / "leaf.txt", folder, name, isNew ) == FileError::NONE );
    CHECK( name == "leaf.txt" );
    CHECK_FALSE( isNew );
    CHECK( numberOfFilesInDirectory( folder ) == 1u );
    if ( fileExists( folder / "LEAF.txt" ) )
    {
        name = "LEAF.txt";
        REQUIRE( copyFileIntoFolder( directory / "leaf.txt", folder, name, isNew ) == FileError::NONE );
        CHECK( name == "leaf.txt" );
    }

    for ( U32 i = 0u; i < 2u; ++i )
    {
        name = "leaf.txt";
        REQUIRE( copyFileIntoFolder( directory / "other" / "leaf.txt", folder, name, isNew ) == FileError::NONE );
        CHECK( name == "leaf_1.txt" );
    }
    CHECK( numberOfFilesInDirectory( folder ) == 2u );
    string contents;
    REQUIRE( readFile( folder, "leaf.txt", FileType::BINARY, contents ) == FileError::NONE );
    CHECK( contents == "first" );
    REQUIRE( readFile( folder, "leaf_1.txt", FileType::BINARY, contents ) == FileError::NONE );
    CHECK( contents == "second" );

    CHECK( copyFileIntoFolder( directory / "missing.txt", folder, name, isNew ) == FileError::FILE_NOT_FOUND );
}

TEST_CASE( "copyFileIntoFolder never takes a symbolic link for a copy", "[file_management]" )
{
    platformInitRunListener::PlatformInit();
    const TemporaryDirectory temporary( "divide-copy-beside-link" );
    const ResourcePath& directory = temporary._path;
    const ResourcePath folder = directory / "images";
    REQUIRE( createDirectory( folder ) == FileError::NONE );
    WriteText( directory, "leaf.txt", "first" );
    WriteText( directory, "gone.txt", "second" );
    if ( createSymlink( directory / "leaf.txt", folder / "leaf.txt" ) != FileError::NONE )
    {
        SKIP( "This machine cannot create symbolic links" );
    }
    REQUIRE( createSymlink( directory / "gone.txt", folder / "gone.txt" ) == FileError::NONE );
    REQUIRE( deleteFile( directory / "gone.txt" ) == FileError::NONE );

    bool isNew = false;
    string name = "leaf.txt";
    REQUIRE( copyFileIntoFolder( directory / "leaf.txt", folder, name, isNew ) == FileError::NONE );
    CHECK( name == "leaf_1.txt" );
    CHECK( isNew );
    name = "gone.txt";
    REQUIRE( copyFileIntoFolder( directory / "leaf.txt", folder, name, isNew ) == FileError::NONE );
    CHECK( name == "gone_1.txt" );
}

TEST_CASE( "createNewDirectory claims a path only when nothing already exists", "[file_management]" )
{
    platformInitRunListener::PlatformInit();
    const TemporaryDirectory temporary( "divide-create-new-directory" );
    const ResourcePath& directory = temporary._path;

    REQUIRE( createNewDirectory( directory / "claimed" ) );
    CHECK( pathExists( directory / "claimed" ) );
    CHECK_FALSE( createNewDirectory( directory / "claimed" ) );

    WriteText( directory, "file", "x" );
    CHECK_FALSE( createNewDirectory( directory / "file" ) );
    CHECK( fileExists( directory / "file" ) );

    CHECK_FALSE( createNewDirectory( directory / "missing" / "nested" ) );
    CHECK_FALSE( entryExists( directory / "missing" ) );
}

TEST_CASE( "Reading a complete native path preserves Unicode filenames and binary contents", "[file_management]" )
{
    platformInitRunListener::PlatformInit();
    const TemporaryDirectory temporary( "divide-read-path" );
    const ResourcePath& directory = temporary._path;

    const ResourcePath file{ directory.fileSystemPath() / u8"\u753b\u50cf 1.bin" };
    std::string bytes;
    CHECK( readFile( file, FileType::BINARY, bytes ) == FileError::FILE_NOT_FOUND );
    constexpr std::string_view DATA{ "a\0b\r\n", 5u };
    REQUIRE( writeFile( directory, "source.bin", DATA.data(), DATA.size(), FileType::BINARY ) == FileError::NONE );
    REQUIRE( movePath( directory / "source.bin", file ) == FileError::NONE );
    REQUIRE( readFile( file, FileType::BINARY, bytes ) == FileError::NONE );
    CHECK( bytes == DATA );

    const ResourcePath empty = directory / "empty.bin";
    REQUIRE( createFile( empty, true ) );
    CHECK( readFile( empty, FileType::BINARY, bytes ) == FileError::FILE_EMPTY );
    CHECK( bytes.empty() );
}

TEST_CASE( "writeNewFile never replaces a file or writes through a link", "[file_management]" )
{
    platformInitRunListener::PlatformInit();
    const TemporaryDirectory temporary( "divide-write-new-file" );
    const ResourcePath& directory = temporary._path;

    const std::array<Byte, 3> content{ { Byte{ 'n' }, Byte{ 'e' }, Byte{ 'w' } } };
    REQUIRE( writeNewFile( directory, "new.txt", content ) == FileError::NONE );
    string contents;
    REQUIRE( readFile( directory, "new.txt", FileType::BINARY, contents ) == FileError::NONE );
    CHECK( contents == "new" );

    WriteText( directory, "old.txt", "old" );
    CHECK( writeNewFile( directory, "old.txt", content ) == FileError::FILE_CREATE_ERROR );
    REQUIRE( readFile( directory, "old.txt", FileType::BINARY, contents ) == FileError::NONE );
    CHECK( contents == "old" );

    CHECK( writeNewFile( directory, "empty.txt", {} ) == FileError::FILE_NOT_FOUND );
    CHECK( writeNewFile( directory / "missing", "new.txt", content ) == FileError::FILE_NOT_FOUND );
    CHECK_FALSE( entryExists( directory / "missing" ) );

    CHECK( createSymlink( directory / "missing.txt", directory / "link.txt" ) == FileError::FILE_NOT_FOUND );
    WriteText( directory, "target.txt", "target" );
    if ( createSymlink( directory / "target.txt", directory / "link.txt" ) != FileError::NONE )
    {
        SKIP( "This machine cannot create symbolic links" );
    }
    CHECK( pathsAreEquivalent( directory / "target.txt", directory / "link.txt" ) );

    // A relative target means the same file wherever the link lies. No relative path leads to another drive.
    const std::filesystem::path relative = ( directory / "target.txt" ).fileSystemPath().lexically_relative( getWorkingDirectory().fileSystemPath() );
    if ( !relative.empty() )
    {
        REQUIRE( createDirectory( directory / "sub" ) == FileError::NONE );
        REQUIRE( createSymlink( ResourcePath{ relative }, directory / "sub" / "relative.txt" ) == FileError::NONE );
        CHECK( pathsAreEquivalent( directory / "target.txt", directory / "sub" / "relative.txt" ) );
    }

    CHECK( writeNewFile( directory, "link.txt", content ) == FileError::FILE_CREATE_ERROR );

    // A link to nothing must not create its target either
    REQUIRE( deleteFile( directory, "target.txt" ) == FileError::NONE );
    CHECK( writeNewFile( directory, "link.txt", content ) == FileError::FILE_CREATE_ERROR );
    CHECK_FALSE( createNewFile( directory / "link.txt" ) );
    CHECK_FALSE( entryExists( directory / "target.txt" ) );
}

TEST_CASE( "Buffer reads report the bytes actually read", "[file_management]" )
{
    platformInitRunListener::PlatformInit();
    const TemporaryDirectory temporary( "divide-read-buffer" );
    const ResourcePath& directory = temporary._path;

    WriteText( directory, "data.bin", "abcdef" );

    std::array<Byte, 16> buffer{};
    size_t size = buffer.size();
    REQUIRE( readFile( directory, "data.bin", FileType::BINARY, buffer.data(), size ) == FileError::NONE );
    CHECK( size == 6u );
    CHECK( std::memcmp( buffer.data(), "abcdef", 6u ) == 0 );
    CHECK( buffer[6] == Byte{ 0 } );

    size = 4u;
    REQUIRE( readFile( directory, "data.bin", FileType::BINARY, buffer.data(), size ) == FileError::NONE );
    CHECK( size == 4u );

    REQUIRE( createFile( directory / "empty.bin", true ) );
    size = buffer.size();
    CHECK( readFile( directory, "empty.bin", FileType::BINARY, buffer.data(), size ) == FileError::FILE_EMPTY );
    size = 0u;
    CHECK( readFile( directory, "data.bin", FileType::BINARY, buffer.data(), size ) == FileError::FILE_TARGET_BUFFER_ERROR );
}

TEST_CASE( "Entry types, sizes, moves and deletes report error codes", "[file_management]" )
{
    platformInitRunListener::PlatformInit();
    const TemporaryDirectory temporary( "divide-file-entries" );
    const ResourcePath& directory = temporary._path;

    REQUIRE( createDirectory( directory / "sub" ) == FileError::NONE );
    WriteText( directory, "a.txt", "hello" );
    const ResourcePath missing = directory / "missing";

    FileSystemEntryType type = FileSystemEntryType::COUNT;
    CHECK( getEntryType( directory / "a.txt", type ) == FileError::NONE );
    CHECK( type == FileSystemEntryType::FILE );
    CHECK( getEntryType( directory / "sub", type ) == FileError::NONE );
    CHECK( type == FileSystemEntryType::DIRECTORY );
    CHECK( getEntryType( missing, type ) == FileError::NONE );
    CHECK( type == FileSystemEntryType::NONE );
    CHECK( getEntryType( directory / "a.txt" / "child", type ) == FileError::NONE );
    CHECK( type == FileSystemEntryType::NONE );

    CHECK( entryExists( directory / "a.txt" ) );
    CHECK( entryExists( directory / "sub" ) );
    CHECK_FALSE( entryExists( missing ) );

    U64 size = 0u;
    CHECK( fileSize( directory / "a.txt", size ) == FileError::NONE );
    CHECK( size == 5u );
    CHECK( fileSize( directory / "sub", size ) == FileError::FILE_NOT_FOUND );
    CHECK( fileSize( missing, size ) == FileError::FILE_NOT_FOUND );

    CHECK_FALSE( fileIsExecutable( directory / "sub" ) );
    CHECK_FALSE( fileIsExecutable( missing ) );
#if defined(IS_WINDOWS_BUILD)
    CHECK( fileIsExecutable( directory / "a.txt" ) );
#else
    CHECK_FALSE( fileIsExecutable( directory / "a.txt" ) );
#endif

    I64 seconds = 0;
    I64 fileSeconds = 0;
    I64 microseconds = 0;
    REQUIRE( setPathLastWriteTime( directory / "a.txt", fileSystemTimeNow() - 60 ) == FileError::NONE );
    REQUIRE( pathLastWriteTime( directory / "a.txt", seconds ) == FileError::NONE );
    REQUIRE( fileLastWriteTime( directory, "a.txt", fileSeconds ) == FileError::NONE );
    REQUIRE( pathLastWriteTimeMicroseconds( directory / "a.txt", microseconds ) == FileError::NONE );
    CHECK( fileSeconds == seconds );
    CHECK( microseconds == seconds * 1000000 );
    CHECK( fileLastWriteTime( directory / "sub", fileSeconds ) == FileError::FILE_NOT_FOUND );
    CHECK( pathLastWriteTimeMicroseconds( missing, microseconds ) == FileError::FILE_NOT_FOUND );

    REQUIRE( movePath( directory / "a.txt", directory / "b.txt" ) == FileError::NONE );
    CHECK_FALSE( fileExists( directory / "a.txt" ) );
    CHECK( fileExists( directory / "b.txt" ) );
    WriteText( directory, "c.txt", "xy" );
    REQUIRE( movePath( directory / "c.txt", directory / "b.txt" ) == FileError::NONE );
    CHECK( fileSize( directory / "b.txt", size ) == FileError::NONE );
    CHECK( size == 2u );
    REQUIRE( movePath( directory / "sub", directory / "renamed" ) == FileError::NONE );
    CHECK_FALSE( pathExists( directory / "sub" ) );
    CHECK( pathExists( directory / "renamed" ) );
    CHECK( movePath( missing, directory / "other" ) == FileError::FILE_NOT_FOUND );

    CHECK( pathsAreEquivalent( directory / "renamed", directory / "renamed" / ".." / "renamed" ) );
    CHECK_FALSE( pathsAreEquivalent( directory / "renamed", directory / "b.txt" ) );
    CHECK_FALSE( pathsAreEquivalent( missing, missing ) );

    CHECK( deleteFile( directory / "renamed" ) == FileError::FILE_NOT_FOUND );
    CHECK( deleteFile( directory / "b.txt" ) == FileError::NONE );
    CHECK( deleteFile( directory / "b.txt" ) == FileError::FILE_NOT_FOUND );
    CHECK( deleteFile( directory, "" ) == FileError::FILE_NOT_FOUND );
}

TEST_CASE( "Paths resolve against the working directory without losing native names", "[file_management]" )
{
    platformInitRunListener::PlatformInit();

    const ResourcePath workingDirectory = getWorkingDirectory();
    REQUIRE_FALSE( workingDirectory.empty() );
    ResourcePath absolutePath;
    REQUIRE( getAbsolutePath( ResourcePath{ "relative/file.txt" }, absolutePath ) == FileError::NONE );
    CHECK( absolutePath.fileSystemPath().is_absolute() );
    CHECK( absolutePath == workingDirectory / "relative" / "file.txt" );

    ResourcePath canonicalPath;
    REQUIRE( getCanonicalPath( workingDirectory, canonicalPath ) == FileError::NONE );
    CHECK( canonicalPath.fileSystemPath().is_absolute() );
    CHECK( pathsAreEquivalent( canonicalPath, workingDirectory ) );

    CHECK( ResourcePath{ "a/b/c" }.getRelative( ResourcePath{ "a" } ) == ResourcePath{ "b/c" } );

    // U+65E5 has no mapping in the Windows ANSI code pages, so a narrow string round trip would throw there
    const std::filesystem::path nativeName{ u8"\u65e5\u672c" };
    const ResourcePath unicode{ nativeName };
    CHECK( unicode.fileSystemPath() == nativeName );
    CHECK( ( workingDirectory / unicode ).fileSystemPath() == workingDirectory.fileSystemPath() / nativeName );
    CHECK( ( unicode / "child" ).fileSystemPath() == nativeName / "child" );

    const TemporaryDirectory temporary( "divide-file-unicode" );
    const ResourcePath& directory = temporary._path;
    REQUIRE( createDirectory( directory / unicode ) == FileError::NONE );
    CHECK( pathExists( directory / unicode ) );
    vector<DirectoryEntry> entries;
    REQUIRE( listDirectory( directory, false, entries ) == FileError::NONE );
    REQUIRE( entries.size() == 1u );
    CHECK( entries[0]._path.fileSystemPath() == nativeName );
}

TEST_CASE( "Directory listings report relative paths and never throw", "[file_management]" )
{
    platformInitRunListener::PlatformInit();
    const TemporaryDirectory temporary( "divide-file-listing" );
    const ResourcePath& directory = temporary._path;

    REQUIRE( createDirectory( directory / "sub" ) == FileError::NONE );
    WriteText( directory / "sub", "inner.txt", "inner" );
    WriteText( directory, "top.txt", "top" );
    WriteText( directory, "noext", "none" );
    WriteText( directory, "cache.keep", "keep" );

    vector<DirectoryEntry> entries;
    REQUIRE( listDirectory( directory, false, entries ) == FileError::NONE );
    CHECK( entries.size() == 4u );
    CHECK( ContainsEntry( entries, "sub", FileSystemEntryType::DIRECTORY ) );
    CHECK( ContainsEntry( entries, "top.txt", FileSystemEntryType::FILE ) );
    CHECK_FALSE( ContainsEntry( entries, "sub/inner.txt", FileSystemEntryType::FILE ) );

    entries.clear();
    REQUIRE( listDirectory( directory, true, entries ) == FileError::NONE );
    CHECK( entries.size() == 5u );
    CHECK( ContainsEntry( entries, "sub/inner.txt", FileSystemEntryType::FILE ) );

    vector<DirectoryEntry> none;
    CHECK( listDirectory( directory / "missing", true, none ) == FileError::FILE_NOT_FOUND );
    CHECK( listDirectory( directory / "top.txt", false, none ) == FileError::FILE_NOT_FOUND );
    CHECK( none.empty() );

    CHECK( numberOfFilesInDirectory( directory ) == 3u );
    CHECK( numberOfFilesInDirectory( directory / "missing" ) == 0u );

    string foundPath;
    REQUIRE( findFile( directory, "inner.txt", foundPath ) == FileError::NONE );
    CHECK( ResourcePath{ foundPath } == directory / "sub" / "inner.txt" );
    CHECK( findFile( directory / "missing", "inner.txt", foundPath ) == FileError::FILE_NOT_FOUND );

    FileList files;
    REQUIRE( getAllFilesInDirectory( directory, files, "txt" ) );
    CHECK( files.size() == 2u );
    files.clear();
    REQUIRE( getAllFilesInDirectory( directory, files ) );
    CHECK( files.size() == 4u );
    files.clear();
    CHECK_FALSE( getAllFilesInDirectory( directory / "missing", files ) );

    // Files without an extension are deleted too; only the skipped extension survives
    CHECK( deleteAllFiles( directory, nullptr, "keep" ) );
    CHECK_FALSE( fileExists( directory, "noext" ) );
    CHECK_FALSE( fileExists( directory, "top.txt" ) );
    CHECK_FALSE( fileExists( directory / "sub", "inner.txt" ) );
    CHECK( fileExists( directory, "cache.keep" ) );
    CHECK( pathExists( directory / "sub" ) );
    CHECK_FALSE( deleteAllFiles( directory / "missing" ) );
}

TEST_CASE( "Extension filters compare non-ASCII names without undefined behaviour", "[file_management]" )
{
    platformInitRunListener::PlatformInit();
    const TemporaryDirectory temporary( "divide-file-extension" );
    const ResourcePath& directory = temporary._path;

    // Both UTF-8 bytes of U+00E9 are negative as signed chars, and the extension has the filter's byte length
    REQUIRE( createFile( directory / ResourcePath{ std::filesystem::path{ u8"item.\u00e9\u00e9" } }, false ) );

    FileList matches;
    CHECK_FALSE( getAllFilesInDirectory( directory, matches, "abcd" ) );
    CHECK( matches.empty() );
    CHECK( getAllFilesInDirectory( directory, matches, "\xC3\xA9\xC3\xA9" ) );
    CHECK( matches.size() == 1u );

    CHECK( Util::CompareIgnoreCase( std::string_view{ "\xC3\xA9" }, std::string_view{ "\xC3\xA9" } ) );
    CHECK_FALSE( Util::CompareIgnoreCase( std::string_view{ "\xC3\xA9" }, std::string_view{ "\xC3\x89" } ) );
}

TEST_CASE( "Copying a directory refuses an existing destination unless overwriting", "[file_management]" )
{
    platformInitRunListener::PlatformInit();
    const TemporaryDirectory temporary( "divide-file-copy" );
    const ResourcePath& directory = temporary._path;

    const ResourcePath source = directory / "source";
    const ResourcePath target = directory / "target";
    REQUIRE( createDirectory( source / "nested" ) == FileError::NONE );
    WriteText( source / "nested", "a.txt", "one" );

    REQUIRE( copyDirectory( source, target, true, false ) == FileError::NONE );
    string copied;
    REQUIRE( readFile( target / "nested", "a.txt", FileType::TEXT, copied ) == FileError::NONE );
    CHECK( copied == "one" );

    WriteText( source / "nested", "a.txt", "two" );
    CHECK( copyDirectory( source, target, true, false ) == FileError::FILE_OVERWRITE_ERROR );
    string kept;
    REQUIRE( readFile( target / "nested", "a.txt", FileType::TEXT, kept ) == FileError::NONE );
    CHECK( kept == "one" );

    REQUIRE( copyDirectory( source, target, true, true ) == FileError::NONE );
    string replaced;
    REQUIRE( readFile( target / "nested", "a.txt", FileType::TEXT, replaced ) == FileError::NONE );
    CHECK( replaced == "two" );

    CHECK( copyDirectory( directory / "missing", directory / "other", true, false ) == FileError::FILE_NOT_FOUND );
    CHECK_FALSE( entryExists( directory / "other" ) );
}

TEST_CASE( "Engine and test code reach the file system only through FileManagement", "[file_management]" )
{
    // Tests run from the repository root
    const ResourcePath sourceRoot = getWorkingDirectory() / "Source";
    REQUIRE( pathExists( sourceRoot ) );

    vector<DirectoryEntry> topLevel;
    REQUIRE( listDirectory( sourceRoot, false, topLevel ) == FileError::NONE );

    vector<DirectoryEntry> sources;
    for ( const DirectoryEntry& entry : topLevel )
    {
        if ( entry._type == FileSystemEntryType::FILE )
        {
            sources.push_back( entry );
        }
        else if ( entry._type == FileSystemEntryType::DIRECTORY && entry._path != "ThirdParty" )
        {
            vector<DirectoryEntry> nested;
            REQUIRE( listDirectory( sourceRoot / entry._path, true, nested ) == FileError::NONE );
            for ( const DirectoryEntry& child : nested )
            {
                sources.push_back( DirectoryEntry{ entry._path / child._path, child._type } );
            }
        }
    }

    size_t scannedFiles = 0u;
    for ( const DirectoryEntry& entry : sources )
    {
        const std::string relativePath = entry._path.fileSystemPath().generic_string();
        if ( entry._type != FileSystemEntryType::FILE ||
             relativePath.starts_with( "Platform/File/" ) ||
             !( hasExtension( entry._path, "h" ) || hasExtension( entry._path, "hpp" ) || hasExtension( entry._path, "inl" ) || hasExtension( entry._path, "cpp" ) ) )
        {
            continue;
        }

        std::string contents;
        const FileError readError = readFile( sourceRoot, relativePath, FileType::TEXT, contents );
        REQUIRE( ( readError == FileError::NONE || readError == FileError::FILE_EMPTY ) );
        ++scannedFiles;

        if ( UsesFileSystemDirectly( contents, relativePath == "EngineIncludes_pch.h" ) )
        {
            FAIL_CHECK( "Source/" << relativePath << " calls the standard file system library directly; go through Platform/File/Headers/FileManagement.h" );
        }
    }

    CHECK( scannedFiles > 100u );
}

TEST_CASE( "The file system coverage guard tells path values from operations", "[file_management]" )
{
    CHECK_FALSE( UsesFileSystemDirectly( "const std::" "filesystem::path p{ name };", false ) );
    CHECK_FALSE( UsesFileSystemDirectly( "std::" "filesystem::path::preferred_separator", false ) );
    CHECK( UsesFileSystemDirectly( "std::" "filesystem::exists( p )", false ) );
    CHECK( UsesFileSystemDirectly( "std::" "filesystem::pathological()", false ) );
    CHECK( UsesFileSystemDirectly( "std::" "filesystem::file_time_type t;", false ) );
    CHECK( UsesFileSystemDirectly( "namespace fs = std::" "filesystem;", false ) );
    CHECK( UsesFileSystemDirectly( "#include <" "filesystem>", false ) );
    CHECK( UsesFileSystemDirectly( "# include<" "filesystem>", false ) );
    CHECK_FALSE( UsesFileSystemDirectly( "#include <" "filesystem>", true ) );
    CHECK( UsesFileSystemDirectly( "using namespace std::" "filesystem ;", false ) );
    CHECK_FALSE( UsesFileSystemDirectly( "// std::" "filesystem operations belong in FileManagement", false ) );
    CHECK_FALSE( UsesFileSystemDirectly( "std::" "filesystems_are_fun", false ) );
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

TEST_CASE( "Extension Check", "[file_management]" )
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

TEST_CASE( "Plain relative paths stay below their folder", "[file_management]" )
{
    using namespace std::string_view_literals;
    for ( const std::string_view path : { "a.ogg"sv, "rain/a.ogg"sv, "rain\\b/a.ogg"sv, "..a.ogg"sv } )
    {
        INFO( path );
        CHECK( isPlainRelativePath( path ) );
    }
    for ( const std::string_view path : { ""sv, "."sv, ".."sv, "../a.ogg"sv, "rain/../../a.ogg"sv, "rain\\..\\a.ogg"sv, "/a.ogg"sv, "\\\\host\\a.ogg"sv,
                                          "C:/a.ogg"sv, "C:a.ogg"sv, "rain//a.ogg"sv, "rain/"sv, "a.ogg\0/../b.ogg"sv, "a.ogg\0"sv } )
    {
        INFO( path );
        CHECK_FALSE( isPlainRelativePath( path ) );
    }
}

TEST_CASE( "File path keys treat letter case like the file system", "[file_management]" )
{
    platformInitRunListener::PlatformInit();
    const TemporaryDirectory temporary( "divide-file-path-key" );
    REQUIRE( createFile( temporary._path / "Group_Child.xml", false ) );

    CHECK( filePathKey( "Group_Child.xml" ) == filePathKey( "Group_Child.xml" ) );
    CHECK( filePathKey( "Group_Child.xml" ) != filePathKey( "Group_Child2.xml" ) );
    CHECK( ( filePathKey( "Group_Child.xml" ) == filePathKey( "group_child.XML" ) ) == fileExists( temporary._path / "group_child.XML" ) );
}

TEST_CASE( "File names that differ only in letter case count as equal", "[file_management]" )
{
    const auto isSame = []( const char* lhs, const char* rhs )
    {
        constexpr FileNameLess less{};
        return !less( lhs, rhs ) && !less( rhs, lhs );
    };

    CHECK( isSame( "Group_Child", "group_CHILD" ) );
    CHECK( isSame( "\xC3\x89tage", "\xC3\xA9tage" ) ); // E with an acute accent
    CHECK_FALSE( isSame( "Group_Child", "Group_Child2" ) );
    CHECK_FALSE( isSame( "\xC3\x89tage", "Etage" ) );
}

TEST_CASE( "Lexically Normal Path Compare", "[file_management]" )
{
    const ResourcePath path1_in{"foo/./bar/.."};
    const ResourcePath path2_in{"foo/.///bar/../"};

    const ResourcePath path_out{"foo/"};

    CHECK_EQUAL(path1_in, path_out);
    CHECK_EQUAL(path2_in, path_out);
}

} //namespace Divide
