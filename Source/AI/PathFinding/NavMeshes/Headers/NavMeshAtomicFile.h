/*
   Copyright (c) 2026 DIVIDE-Studio
*/

#pragma once
#ifndef DVD_NAV_MESH_ATOMIC_FILE_H_
#define DVD_NAV_MESH_ATOMIC_FILE_H_

#include <cstdio>
#include <filesystem>
#include <atomic>
#include <cstdint>
#include <string>
#include <system_error>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

namespace Divide::AI::Navigation
{
    inline std::filesystem::path MakeTemporaryFilePath( const std::filesystem::path& finalPath )
    {
        static std::atomic_uint64_t sequence = 0u;
#if defined(_WIN32)
        const std::uint64_t processId = static_cast<std::uint64_t>( _getpid() );
#else
        const std::uint64_t processId = static_cast<std::uint64_t>( getpid() );
#endif
        const std::uint64_t writeId = sequence.fetch_add( 1u, std::memory_order_relaxed );

        std::filesystem::path tempPath = finalPath;
        tempPath += ".tmp." + std::to_string( processId ) + "." + std::to_string( writeId );
        return tempPath;
    }

    /// Writes `finalPath` through a temporary sibling file. The final file is only replaced after
    /// `writeFn(FILE*)` returned true and the temporary file was flushed and closed successfully.
    /// On any failure the temporary file is removed and a previously existing final file is preserved.
    template<typename WriteFn>
    [[nodiscard]] bool WriteFileAtomically( const std::filesystem::path& finalPath, WriteFn&& writeFn )
    {
        const std::filesystem::path tempPath = MakeTemporaryFilePath( finalPath );

        const auto removeTemp = [&tempPath]()
        {
            std::error_code cleanupError;
            std::filesystem::remove( tempPath, cleanupError );
        };

        FILE* file = std::fopen( tempPath.string().c_str(), "wb" );
        if ( file == nullptr )
        {
            return false;
        }

        bool success = writeFn( file ) && std::fflush( file ) == 0 && !std::ferror( file );
        if ( std::fclose( file ) != 0 )
        {
            success = false;
        }

        if ( !success )
        {
            removeTemp();
            return false;
        }

        std::error_code renameError;
        std::filesystem::rename( tempPath, finalPath, renameError );
        if ( renameError )
        {
            removeTemp();
            return false;
        }

        return true;
    }
}  // namespace Divide::AI::Navigation

#endif  // DVD_NAV_MESH_ATOMIC_FILE_H_
