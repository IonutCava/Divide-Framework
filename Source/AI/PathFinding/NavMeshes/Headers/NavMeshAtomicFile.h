/*
   Copyright (c) 2026 DIVIDE-Studio
*/

#pragma once
#ifndef DVD_NAV_MESH_ATOMIC_FILE_H_
#define DVD_NAV_MESH_ATOMIC_FILE_H_

#include "Platform/File/Headers/FileManagement.h"

namespace Divide::AI::Navigation
{
    struct FileCloser
    {
        void operator()( FILE* file ) const noexcept
        {
            if ( file != nullptr )
            {
                std::fclose( file );
            }
        }
    };
    using FilePtr = std::unique_ptr<FILE, FileCloser>;

    /// Returns a sibling of `finalPath` that is unique to this process and call.
    [[nodiscard]] ResourcePath MakeTemporaryFilePath( const ResourcePath& finalPath );

    /// Writes `finalPath` through a temporary sibling file. The final file is only replaced after
    /// `writeFn(FILE*)` returned true and the temporary file was flushed and closed successfully.
    /// On any failure the temporary file is removed and a previously existing final file is preserved.
    template<typename WriteFn>
    [[nodiscard]] bool WriteFileAtomically( const ResourcePath& finalPath, WriteFn&& writeFn )
    {
        const ResourcePath tempPath = MakeTemporaryFilePath( finalPath );

        const auto removeTemp = [&tempPath]()
        {
            const FileError cleanupError = deleteFile( tempPath );
            DIVIDE_UNUSED( cleanupError );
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

        if ( movePath( tempPath, finalPath ) != FileError::NONE )
        {
            removeTemp();
            return false;
        }

        return true;
    }
}  // namespace Divide::AI::Navigation

#endif  // DVD_NAV_MESH_ATOMIC_FILE_H_
