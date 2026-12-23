// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_NETWORKING_FILE_TRANSFER_H_
#define DVD_NETWORKING_FILE_TRANSFER_H_

#include "EngineConfig.h"

#include "Platform/File/Headers/ResourcePath.h"

#include <boost/asio/ip/address.hpp>

#include <map>

namespace Divide::Networking
{
    enum class FileTransferError : U8
    {
        NONE = 0,
        /// No scene is active, so there is no folder to transfer from or to
        NO_SCENE_FOLDER,
        INVALID_PATH,
        FILE_TYPE_NOT_ALLOWED,
        /// A link or junction leads out of the folder
        OUTSIDE_SCENE_FOLDER,
        /// The file is in one of Config::Networking::PRIVATE_FOLDERS
        PRIVATE_FOLDER,
        NOT_REQUESTED,
        ALREADY_REQUESTED,
        /// The server changed scenes while the request waited, so the same name now means another file
        SCENE_CHANGED,
        /// The client asked from another scene, where the same name means another file
        OTHER_SCENE,
        /// The request ends early, so there is nothing to answer
        MALFORMED_REQUEST,
        /// The reply ends early or does not hold as many bytes as it says
        MALFORMED_REPLY,
        TOO_MANY_REQUESTS,
        FILE_UNAVAILABLE,
        FILE_TOO_LARGE,
        SESSION_LIMIT_REACHED,
        /// The server sent all it may to all clients together, or has no room to count for another client network
        SERVER_LIMIT_REACHED,
        /// The files received for this scene already take all the disk space they may
        RECEIVED_FOLDER_FULL,
        WRITE_FAILED,
        COUNT
    };

    namespace Names
    {
        static constexpr const char* fileTransferError[] = {
            "NONE", "NO_SCENE_FOLDER", "INVALID_PATH", "FILE_TYPE_NOT_ALLOWED", "OUTSIDE_SCENE_FOLDER", "PRIVATE_FOLDER", "NOT_REQUESTED", "ALREADY_REQUESTED", "SCENE_CHANGED", "OTHER_SCENE", "MALFORMED_REQUEST", "MALFORMED_REPLY", "TOO_MANY_REQUESTS", "FILE_UNAVAILABLE", "FILE_TOO_LARGE", "SESSION_LIMIT_REACHED", "SERVER_LIMIT_REACHED", "RECEIVED_FOLDER_FULL", "WRITE_FAILED", "UNKNOWN"
        };
    }

    static_assert( std::size( Names::fileTransferError ) == to_base( FileTransferError::COUNT ) + 1u, "File transfer error name array out of sync!" );

    /// A folder and file name that passed ResolveTransferPath
    struct TransferPath
    {
        /// Below the root
        ResourcePath _filePath;
        /// Relative to the root, without the file name. Always uses '/', empty for the root itself
        string _folder;
        string _fileName;

        [[nodiscard]] bool operator==( const TransferPath& other ) const = default;
    };

    struct FileRequest
    {
        TransferPath _path;
        /// Chosen by the client and repeated in the reply. A client never uses a number twice, so a late reply cannot pass for the
        /// answer to a newer request for the same name
        U32 _id = 0u;
    };

    /// True if the data starts with that many whole strings. Reading one from a packet also ends at the end of the packet, which would
    /// pass a name that was cut off as a whole one
    [[nodiscard]] bool StartsWithStrings( std::span<const Byte> data, size_t count );

    /// Checks an untrusted folder and file name and joins them below the root. Never reads the disk and gives the same answer on
    /// every platform. A folder may use either slash; a file name may use neither. Only plain ASCII names pass, because how other
    /// bytes map to a file name depends on the platform and its locale.
    [[nodiscard]] FileTransferError ResolveTransferPath( const ResourcePath& root,
                                                         std::string_view folder,
                                                         std::string_view fileName,
                                                         TransferPath& pathOut );

    /// Server side: counts the file bytes sent, per client network and in total. Lives as long as the server, so reconnecting resets nothing.
    class SentFileBytes
    {
    public:
        /// NONE if this client may receive that many more bytes
        [[nodiscard]] FileTransferError check( const boost::asio::ip::address& client, U64 bytes ) const;
        void add( const boost::asio::ip::address& client, U64 bytes );

    private:
        std::map<boost::asio::ip::address, U64> _perNetwork;
        U64 _total = 0u;
    };

    /// Server side: reads a file a client named, if it lies inside the scene folder and outside its private folders after following
    /// every link. Adds the file's size to `sentInOut`.
    [[nodiscard]] FileTransferError ReadTransferFile( const ResourcePath& sceneFolder,
                                                      std::string_view folder,
                                                      std::string_view fileName,
                                                      const boost::asio::ip::address& client,
                                                      SentFileBytes& sentInOut,
                                                      vector<Byte>& dataOut );

    /// Client side: remembers which files were asked for and stores only those, below RECEIVED_FOLDER_NAME in the scene folder.
    /// Owner thread only.
    class FileReceiver
    {
    public:
        /// Forgets open requests when the folder changes: their files belong to the previous scene
        void sceneFolder( const ResourcePath& folder );

        /// Registers a request. `requestOut` holds the number, folder and name to send to the server
        [[nodiscard]] FileTransferError request( std::string_view folder, std::string_view fileName, FileRequest& requestOut );

        /// Ends the open request with this number for exactly this file. NOT_REQUESTED if there is none, so a server cannot answer twice
        [[nodiscard]] FileTransferError takeRequest( U32 requestID, std::string_view folder, std::string_view fileName, TransferPath& pathOut );

        /// Writes the file for a request that takeRequest returned. Replaces only a file received earlier
        [[nodiscard]] FileTransferError store( const TransferPath& path, std::span<const Byte> data );

        /// Starts a new session with no open requests
        void reset();

    private:
        ResourcePath        _sceneFolder;
        vector<FileRequest> _requests;
        /// What the received files take on disk. Measured before the first file of a session or scene is stored
        std::optional<U64>  _folderBytes;
        U64                 _sessionBytes = 0u;
        /// Survives reset, because a reply from an earlier session may still wait to be processed
        U32                 _lastRequestID = 0u;
    };
} // namespace Divide::Networking

#endif // DVD_NETWORKING_FILE_TRANSFER_H_
