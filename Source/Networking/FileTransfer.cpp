// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/FileTransfer.h"

#include "Platform/File/Headers/FileManagement.h"

namespace Divide::Networking
{
    namespace
    {
        [[nodiscard]] constexpr bool IsSlash( const char c ) noexcept
        {
            return c == '/' || c == '\\';
        }

        [[nodiscard]] constexpr char ToLower( const char c ) noexcept
        {
            return c >= 'A' && c <= 'Z' ? static_cast<char>( c - 'A' + 'a' ) : c;
        }

        [[nodiscard]] constexpr bool EqualsIgnoreCase( const std::string_view lhs, const std::string_view rhs ) noexcept
        {
            return std::ranges::equal( lhs, rhs, {}, ToLower, ToLower );
        }

        [[nodiscard]] constexpr bool IsAllowedCharacter( const char c ) noexcept
        {
            // '~' appears in the short names Windows gives to long ones, which would hide the real extension
            constexpr std::string_view FORBIDDEN = "/\\:*?\"<>|~";

            return c >= ' ' && c <= '~' && FORBIDDEN.find( c ) == std::string_view::npos;
        }

        /// Windows opens a device for these names, whatever extension follows
        [[nodiscard]] constexpr bool IsReservedDeviceName( const std::string_view component ) noexcept
        {
            constexpr std::string_view DEVICES[] = { "con", "prn", "aux", "nul", "conin$", "conout$", "clock$" };

            std::string_view stem = component.substr( 0u, component.find( '.' ) );
            while ( stem.ends_with( ' ' ) )
            {
                stem.remove_suffix( 1u );
            }

            if ( stem.size() == 4u && stem.back() >= '0' && stem.back() <= '9' )
            {
                const std::string_view port = stem.substr( 0u, 3u );
                return EqualsIgnoreCase( port, "com" ) || EqualsIgnoreCase( port, "lpt" );
            }

            return std::ranges::any_of( DEVICES, [stem]( const std::string_view device ) { return EqualsIgnoreCase( stem, device ); } );
        }

        [[nodiscard]] constexpr bool IsSafeComponent( const std::string_view component ) noexcept
        {
            // Refusing a trailing dot also refuses "." and ".."
            return !component.empty() &&
                   component.size() <= Config::Networking::MAX_FILE_NAME_LENGTH &&
                   !component.ends_with( '.' ) &&
                   !component.ends_with( ' ' ) &&
                   std::ranges::all_of( component, IsAllowedCharacter ) &&
                   !IsReservedDeviceName( component );
        }

        [[nodiscard]] constexpr bool HasAllowedExtension( const std::string_view fileName ) noexcept
        {
            const size_t dot = fileName.rfind( '.' );
            if ( dot == std::string_view::npos || dot == 0u )
            {
                return false;
            }

            const std::string_view extension = fileName.substr( dot + 1u );
            return std::ranges::any_of( Config::Networking::FILE_EXTENSIONS, [extension]( const std::string_view allowed )
            {
                return EqualsIgnoreCase( extension, allowed );
            } );
        }

        /// Both paths must already be canonical
        [[nodiscard]] bool IsInside( const ResourcePath& canonicalFolder, const ResourcePath& canonicalPath )
        {
            const std::filesystem::path& folder = canonicalFolder.fileSystemPath();
            const std::filesystem::path& path   = canonicalPath.fileSystemPath();
            const auto [folderEnd, pathEnd]     = std::mismatch( folder.begin(), folder.end(), path.begin(), path.end() );
            return folderEnd == folder.end() && pathEnd != path.end();
        }

        /// Both paths must already be canonical and the file inside the scene folder
        [[nodiscard]] bool IsPrivate( const ResourcePath& canonicalSceneFolder, const ResourcePath& canonicalFile )
        {
            const std::filesystem::path relativePath = canonicalFile.fileSystemPath().lexically_relative( canonicalSceneFolder.fileSystemPath() );
            const std::u8string nameBytes            = relativePath.begin()->u8string();
            const std::string_view name{ reinterpret_cast<const char*>( nameBytes.data() ), nameBytes.size() };
            return std::ranges::any_of( Config::Networking::PRIVATE_FOLDERS, [name]( const std::string_view folder ) { return EqualsIgnoreCase( name, folder ); } );
        }

        /// The folder is taken as it is written, so replacing it with a link counts as leaving it
        [[nodiscard]] bool RealPathIsInside( const ResourcePath& canonicalFolder, const ResourcePath& path )
        {
            ResourcePath canonicalPath;
            return getCanonicalPath( path, canonicalPath ) == FileError::NONE && IsInside( canonicalFolder, canonicalPath );
        }

        /// One machine can pick any address below its IPv6 prefix, so those count as one client
        [[nodiscard]] boost::asio::ip::address ClientNetwork( const boost::asio::ip::address& client )
        {
            if ( !client.is_v6() )
            {
                return client;
            }

            const boost::asio::ip::address_v6 address = client.to_v6();
            if ( address.is_v4_mapped() )
            {
                return boost::asio::ip::make_address_v4( boost::asio::ip::v4_mapped, address );
            }

            constexpr size_t PREFIX_BYTES = 8u;
            boost::asio::ip::address_v6::bytes_type bytes = address.to_bytes();
            std::fill( bytes.begin() + PREFIX_BYTES, bytes.end(), to_U8( 0u ) );
            return boost::asio::ip::address_v6{ bytes };
        }

        /// Zero for a folder that does not exist. Nothing if part of it cannot be read
        [[nodiscard]] std::optional<U64> FolderSizeBytes( const ResourcePath& folder )
        {
            if ( !entryExists( folder ) )
            {
                return 0u;
            }

            vector<DirectoryEntry> entries;
            if ( listDirectory( folder, true, entries ) != FileError::NONE )
            {
                return std::nullopt;
            }

            U64 totalBytes = 0u;
            for ( const DirectoryEntry& entry : entries )
            {
                if ( entry._type != FileSystemEntryType::FILE )
                {
                    continue;
                }

                U64 sizeBytes = 0u;
                if ( fileSize( folder / entry._path, sizeBytes ) != FileError::NONE )
                {
                    return std::nullopt;
                }
                totalBytes += sizeBytes;
            }
            return totalBytes;
        }
    }

    bool StartsWithStrings( const std::span<const Byte> data, const size_t count )
    {
        auto unread = data.begin();
        for ( size_t i = 0u; i < count; ++i )
        {
            const auto terminator = std::find( unread, data.end(), Byte{ 0u } );
            if ( terminator == data.end() )
            {
                return false;
            }
            unread = std::next( terminator );
        }
        return true;
    }

    FileTransferError ResolveTransferPath( const ResourcePath& root,
                                           const std::string_view folder,
                                           const std::string_view fileName,
                                           TransferPath& pathOut )
    {
        if ( root.empty() )
        {
            return FileTransferError::NO_SCENE_FOLDER;
        }

        const size_t separatorLength = folder.empty() ? 0u : 1u;
        if ( folder.size() + separatorLength + fileName.size() > Config::Networking::MAX_FILE_PATH_LENGTH || !IsSafeComponent( fileName ) )
        {
            return FileTransferError::INVALID_PATH;
        }

        TransferPath path{ ._filePath = root, ._folder = {}, ._fileName = string{ fileName } };

        // A leading, doubled or trailing slash leaves an empty component, which refuses absolute and UNC paths.
        // Drive letters and alternate streams fail on the ':'.
        for ( size_t start = 0u; !folder.empty() && start <= folder.size(); )
        {
            const size_t end = to_size( std::distance( folder.begin(), std::find_if( folder.begin() + start, folder.end(), IsSlash ) ) );

            const std::string_view component = folder.substr( start, end - start );
            if ( !IsSafeComponent( component ) )
            {
                return FileTransferError::INVALID_PATH;
            }

            if ( !path._folder.empty() )
            {
                path._folder += '/';
            }
            path._folder += component;
            path._filePath /= component;
            start = end + 1u;
        }

        if ( !HasAllowedExtension( fileName ) )
        {
            return FileTransferError::FILE_TYPE_NOT_ALLOWED;
        }

        path._filePath /= fileName;
        pathOut = MOV( path );
        return FileTransferError::NONE;
    }

    FileTransferError SentFileBytes::check( const boost::asio::ip::address& client, const U64 bytes ) const
    {
        const auto network = _perNetwork.find( ClientNetwork( client ) );
        if ( _total + bytes > Config::Networking::MAX_SERVER_FILE_BYTES ||
             ( network == _perNetwork.end() && _perNetwork.size() >= Config::Networking::MAX_FILE_CLIENT_NETWORKS ) )
        {
            return FileTransferError::SERVER_LIMIT_REACHED;
        }

        const U64 sentBytes = network == _perNetwork.end() ? 0u : network->second;
        return sentBytes + bytes > Config::Networking::MAX_SESSION_FILE_BYTES ? FileTransferError::SESSION_LIMIT_REACHED : FileTransferError::NONE;
    }

    void SentFileBytes::add( const boost::asio::ip::address& client, const U64 bytes )
    {
        _perNetwork[ClientNetwork( client )] += bytes;
        _total += bytes;
    }

    FileTransferError ReadTransferFile( const ResourcePath& sceneFolder,
                                        const std::string_view folder,
                                        const std::string_view fileName,
                                        const boost::asio::ip::address& client,
                                        SentFileBytes& sentInOut,
                                        vector<Byte>& dataOut )
    {
        TransferPath path;
        const FileTransferError pathError = ResolveTransferPath( sceneFolder, folder, fileName, path );
        if ( pathError != FileTransferError::NONE )
        {
            return pathError;
        }

        ResourcePath canonicalFolder;
        ResourcePath canonicalFile;
        if ( getCanonicalPath( sceneFolder, canonicalFolder ) != FileError::NONE ||
             getCanonicalPath( path._filePath, canonicalFile ) != FileError::NONE )
        {
            return FileTransferError::FILE_UNAVAILABLE;
        }

        if ( !IsInside( canonicalFolder, canonicalFile ) )
        {
            return FileTransferError::OUTSIDE_SCENE_FOLDER;
        }

        if ( IsPrivate( canonicalFolder, canonicalFile ) )
        {
            return FileTransferError::PRIVATE_FOLDER;
        }

        // A link may give a script or a program a harmless name
        const std::u8string realNameBytes = canonicalFile.fileSystemPath().filename().u8string();
        const std::string_view realName{ reinterpret_cast<const char*>( realNameBytes.data() ), realNameBytes.size() };
        if ( !IsSafeComponent( realName ) || !HasAllowedExtension( realName ) )
        {
            return FileTransferError::FILE_TYPE_NOT_ALLOWED;
        }

        U64 sizeBytes = 0u;
        if ( fileSize( canonicalFile, sizeBytes ) != FileError::NONE || sizeBytes == 0u )
        {
            return FileTransferError::FILE_UNAVAILABLE;
        }

        if ( sizeBytes > Config::Networking::MAX_FILE_BYTES )
        {
            return FileTransferError::FILE_TOO_LARGE;
        }

        const FileTransferError limitError = sentInOut.check( client, sizeBytes );
        if ( limitError != FileTransferError::NONE )
        {
            return limitError;
        }

        vector<Byte> data( to_size( sizeBytes ) );
        size_t readBytes = data.size();
        const ResourcePath canonicalParent{ canonicalFile.fileSystemPath().parent_path() };
        if ( readFile( canonicalParent, realName, FileType::BINARY, data.data(), readBytes ) != FileError::NONE )
        {
            return FileTransferError::FILE_UNAVAILABLE;
        }
        data.resize( readBytes );

        sentInOut.add( client, readBytes );
        dataOut = MOV( data );
        return FileTransferError::NONE;
    }

    void FileReceiver::sceneFolder( const ResourcePath& folder )
    {
        if ( _sceneFolder != folder )
        {
            _sceneFolder = folder;
            _requests.clear();
            _folderBytes.reset();
        }
    }

    FileTransferError FileReceiver::request( const std::string_view folder, const std::string_view fileName, FileRequest& requestOut )
    {
        TransferPath path;
        const FileTransferError pathError = ResolveTransferPath( _sceneFolder, folder, fileName, path );
        if ( pathError != FileTransferError::NONE )
        {
            return pathError;
        }

        if ( _requests.size() >= Config::Networking::MAX_OPEN_FILE_REQUESTS )
        {
            return FileTransferError::TOO_MANY_REQUESTS;
        }

        if ( std::ranges::any_of( _requests, [&path]( const FileRequest& request ) { return request._path == path; } ) )
        {
            return FileTransferError::ALREADY_REQUESTED;
        }

        requestOut = { ._path = MOV( path ), ._id = ++_lastRequestID };
        _requests.push_back( requestOut );
        return FileTransferError::NONE;
    }

    FileTransferError FileReceiver::takeRequest( const U32 requestID, const std::string_view folder, const std::string_view fileName, TransferPath& pathOut )
    {
        TransferPath path;
        const FileTransferError pathError = ResolveTransferPath( _sceneFolder, folder, fileName, path );
        if ( pathError != FileTransferError::NONE )
        {
            return pathError;
        }

        const auto request = std::ranges::find_if( _requests, [&path, requestID]( const FileRequest& open ) { return open._id == requestID && open._path == path; } );
        if ( request == _requests.end() )
        {
            return FileTransferError::NOT_REQUESTED;
        }

        _requests.erase( request );
        pathOut = MOV( path );
        return FileTransferError::NONE;
    }

    FileTransferError FileReceiver::store( const TransferPath& path, const std::span<const Byte> data )
    {
        if ( data.empty() )
        {
            return FileTransferError::FILE_UNAVAILABLE;
        }

        if ( data.size() > Config::Networking::MAX_FILE_BYTES )
        {
            return FileTransferError::FILE_TOO_LARGE;
        }

        if ( _sessionBytes + data.size() > Config::Networking::MAX_SESSION_FILE_BYTES )
        {
            return FileTransferError::SESSION_LIMIT_REACHED;
        }

        ResourcePath canonicalFolder;
        if ( getCanonicalPath( _sceneFolder, canonicalFolder ) != FileError::NONE )
        {
            return FileTransferError::WRITE_FAILED;
        }

        canonicalFolder /= Config::Networking::RECEIVED_FOLDER_NAME;
        const ResourcePath targetFolder = path._folder.empty() ? canonicalFolder : canonicalFolder / path._folder;
        const ResourcePath target       = targetFolder / path._fileName;

        // Checked before creating folders, so that a link never makes this create one elsewhere
        if ( !RealPathIsInside( canonicalFolder, target ) )
        {
            return FileTransferError::OUTSIDE_SCENE_FOLDER;
        }

        if ( createDirectory( targetFolder ) != FileError::NONE )
        {
            return FileTransferError::WRITE_FAILED;
        }

        // A link whose target was missing in the first check resolves now
        if ( !RealPathIsInside( canonicalFolder, target ) )
        {
            return FileTransferError::OUTSIDE_SCENE_FOLDER;
        }

        if ( !_folderBytes.has_value() )
        {
            _folderBytes = FolderSizeBytes( canonicalFolder );
            if ( !_folderBytes.has_value() )
            {
                return FileTransferError::WRITE_FAILED;
            }
        }

        // The new file takes the place of one received earlier
        U64 replacedBytes = 0u;
        if ( fileExists( target ) && fileSize( target, replacedBytes ) != FileError::NONE )
        {
            return FileTransferError::WRITE_FAILED;
        }
        const U64 folderBytes = *_folderBytes - std::min( *_folderBytes, replacedBytes ) + data.size();
        if ( folderBytes > Config::Networking::MAX_SESSION_FILE_BYTES )
        {
            return FileTransferError::RECEIVED_FOLDER_FULL;
        }

        const string temporaryName = Util::StringFormat( "{}.{:x}.part", path._fileName, std::chrono::steady_clock::now().time_since_epoch().count() );
        if ( writeNewFile( targetFolder, temporaryName, data ) != FileError::NONE )
        {
            // Part of the file may still be there and take space, so measure the folder again before the next file
            _folderBytes.reset();
            return FileTransferError::WRITE_FAILED;
        }

        // The rename replaces the name itself, so it never writes through a link
        if ( moveFile( targetFolder, temporaryName, targetFolder, path._fileName ) != FileError::NONE )
        {
            if ( deleteFile( targetFolder, temporaryName ) != FileError::NONE )
            {
                // The temporary file stays and takes space too, so measure the folder again before the next file
                _folderBytes.reset();
            }
            return FileTransferError::WRITE_FAILED;
        }

        _folderBytes = folderBytes;
        _sessionBytes += data.size();
        return FileTransferError::NONE;
    }

    void FileReceiver::reset()
    {
        _requests.clear();
        _folderBytes.reset();
        _sessionBytes = 0u;
    }
} // namespace Divide::Networking
