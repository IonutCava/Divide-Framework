// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_TEST_PLATFORM_TEMPORARY_DIRECTORY_H_
#define DVD_TEST_PLATFORM_TEMPORARY_DIRECTORY_H_

#include "UnitTests/unitTestCommon.h"

#include "Platform/File/Headers/FileManagement.h"

namespace Divide
{
    /// A new directory with a unique name, removed with its contents at the end of the test
    struct TemporaryDirectory
    {
        explicit TemporaryDirectory( const std::string_view prefix )
            : _path( getTemporaryDirectory() / Util::StringFormat( "{}-{}", prefix, std::chrono::steady_clock::now().time_since_epoch().count() ) )
        {
            REQUIRE_FALSE( entryExists( _path ) );
            REQUIRE( createDirectory( _path ) == FileError::NONE );
        }

        ~TemporaryDirectory()
        {
            CHECK( removeDirectory( _path ) == FileError::NONE );
        }

        TemporaryDirectory( const TemporaryDirectory& ) = delete;
        TemporaryDirectory& operator=( const TemporaryDirectory& ) = delete;

        ResourcePath _path;
    };

    inline void WriteBinary( const ResourcePath& directory, const std::string_view fileName, const std::string_view text )
    {
        REQUIRE( writeFile( directory, fileName, text.data(), text.size(), FileType::BINARY ) == FileError::NONE );
    }

    /// Empty if the file does not exist
    [[nodiscard]] inline std::string ReadBinary( const ResourcePath& directory, const std::string_view fileName )
    {
        std::string contents;
        const FileError error = readFile( directory, fileName, FileType::BINARY, contents );
        DIVIDE_UNUSED( error );
        return contents;
    }
} // namespace Divide

#endif // DVD_TEST_PLATFORM_TEMPORARY_DIRECTORY_H_
