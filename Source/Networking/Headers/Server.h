/*
   Copyright (c) 2018 DIVIDE-Studio
   Copyright (c) 2009 Ionut Cava

   This file is part of DIVIDE Framework.

   Permission is hereby granted, free of charge, to any person obtaining a copy
   of this software
   and associated documentation files (the "Software"), to deal in the Software
   without restriction,
   including without limitation the rights to use, copy, modify, merge, publish,
   distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so,
   subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED,
   INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
   PARTICULAR PURPOSE AND NONINFRINGEMENT.
   IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
   DAMAGES OR OTHER LIABILITY,
   WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
   IN CONNECTION WITH THE SOFTWARE
   OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

 */


#pragma once
#ifndef DVD_NETWORKING_SERVER_H_
#define DVD_NETWORKING_SERVER_H_	

#include "Connection.h"
#include "FileTransfer.h"

namespace Divide
{
namespace Networking
{
    /// Which network interfaces a server accepts connections on
    enum class ListenScope : U8
    {
        /// Programs on this machine only
        LOOPBACK = 0,
        /// Every machine that can reach this one
        ALL_INTERFACES
    };

    class Server
    {
    public:
        /// Takes the port at once. If that fails, start() returns false
        explicit Server(U16 port, ListenScope scope = ListenScope::LOOPBACK);
        virtual ~Server();

        /// On failure startError() has the reason. The caller decides whether to go on without a server, so this logs nothing
        [[nodiscard]] bool start();
        [[nodiscard]] const string& startError() const noexcept { return _startError; }
        void stop();

        /// These two skip clients that left. Call them only from the thread that updates the server
        void messageClient(Connection_ptr client, const NetworkPacket& msg);
        void messageAllClients(const NetworkPacket& msg, Connection_ptr ignoreClient = nullptr);

        // Force server to respond to incoming messages
        void update(size_t nMaxMessages = -1, bool bWait = false);

        /// The active scene's folder, the only place clients may request files from. Every request is refused while it is empty,
        /// and so is one from a client in a scene with another ID; see Scene::GetNetworkID
        void sceneFolder(const ResourcePath& folder, U64 sceneID);

    protected:
        // This server class should override thse functions to implement
        // customised functionality

        // Called when a client connects, you can veto the connection by returning false.
        // Runs on the context thread, before the client joins the list of connections
        virtual bool onClientConnect(Connection_ptr client);

        // Called once by update() for each client that left, after its removal from the list of connections
        virtual void onClientDisconnect(Connection_ptr client);

        // Called when a message arrives
        virtual void receiveMessage(Connection_ptr client, NetworkPacket& msg);


    protected:
        // Thread Safe Queue for incoming message packets
        OwnedPacketQueue _messagesIn;

        // Container of active validated connections. Only the thread that updates the server may use it: update() adds and removes them
        std::deque<Connection_ptr> _deqConnections;

        // Order of declaration is important - it is also the order of initialisation
        boost::asio::io_context _asioContext;
        std::thread _threadContext;
        std::chrono::milliseconds _disconnectTimeout{ 1000 };
        std::atomic_bool _shutdownTimedOut{ false };

        // These things need an asio context
        boost::asio::ip::tcp::acceptor _asioAcceptor; // Handles new incoming connection attempts...

        // Clients will be identified in the "wider system" via an ID
        U32 _IDCounter = 123000;

    private:
        /// Requests of one client, oldest first
        struct FileRequestQueue
        {
            Connection_ptr _client;
            std::deque<FileRequest> _requests;
        };

        void waitForClientConnection();
        void acceptClient(boost::asio::ip::tcp::socket socket);
        void addAcceptedConnections();
        void removeClosedConnections();
        void queueFileRequest(const Connection_ptr& client, NetworkPacket& msg);
        /// Reading a file blocks the caller, so this answers a single request and takes the clients in turns. A client gets its next
        /// file once the last one has left, so a slow connection keeps at most one file in memory
        void answerFileRequest();
        void sendFile(const Connection_ptr& client, U32 requestID, const string& folder, const string& fileName, FileTransferError error, const vector<Byte>& fileData);

        /// Logs only the first refusal of each client
        void logRefusedFile(const Connection_ptr& client, FileTransferError error);

        string _startError;
        ResourcePath _sceneFolder;
        U64 _sceneID{ 0u };
        /// The thread that updates the server owns these two. The byte counts outlive connections, so that reconnecting does not reset them
        std::deque<FileRequestQueue> _fileRequests;
        SentFileBytes _sentFileBytes;
        /// Accepted by the context thread, on their way to _deqConnections
        tsqueue<Connection_ptr> _acceptedConnections;
        /// Context thread only
        vector<std::weak_ptr<Connection>> _openConnections;
        std::mutex _shutdownMutex;
        std::condition_variable _shutdownCv;
        bool _shutdownStarted{ false };
        bool _isServerFileLimitLogged{ false };
    };

} //namespace Networking
} //namespace Divide

#endif //DVD_NETWORKING_SERVER_H_
