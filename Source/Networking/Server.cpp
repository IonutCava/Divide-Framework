#include "Headers/Server.h"
#include "Headers/FileTransfer.h"

#include "Utility/Headers/Localization.h"
#include "Core/Time/Headers/ApplicationTimer.h"

namespace Divide::Networking
{
    namespace
    {
        /// Fails if another program already listens on the port
        [[nodiscard]] boost::system::error_code Listen(boost::asio::ip::tcp::acceptor& acceptor, const boost::asio::ip::tcp::endpoint& endpoint)
        {
            boost::system::error_code error;
            if (acceptor.open(endpoint.protocol(), error))
            {
                return error;
            }

#if defined(IS_WINDOWS_BUILD)
            // Address reuse on Windows would let two programs listen on the same port, each getting some of the clients
            const BOOL exclusive = TRUE;
            if (::setsockopt(acceptor.native_handle(), SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof(exclusive)) != 0)
            {
                return { ::WSAGetLastError(), boost::system::system_category() };
            }
#else //IS_WINDOWS_BUILD
            // Elsewhere it only skips the wait for closed connections, so a server can restart at once
            // Known limit of macOS: it also lets a loopback server and an all-interfaces server of two programs share a port.
            // Clients on the same machine then reach the loopback one.
            if (acceptor.set_option(boost::asio::ip::tcp::acceptor::reuse_address(true), error))
            {
                return error;
            }
#endif //IS_WINDOWS_BUILD

            if (!acceptor.bind(endpoint, error))
            {
                acceptor.listen(boost::asio::socket_base::max_listen_connections, error);
            }
            return error;
        }
    }

    Server::Server(const U16 port, const ListenScope scope)
        : _asioAcceptor(_asioContext)
    {
        const boost::asio::ip::address_v4 address = scope == ListenScope::ALL_INTERFACES ? boost::asio::ip::address_v4::any()
                                                                                         : boost::asio::ip::address_v4::loopback();
        if (const boost::system::error_code error = Listen(_asioAcceptor, { address, port }))
        {
            _startError = error.message();
        }
    }

    Server::~Server()
    {
        // May as well try and tidy up
        stop();
    }

    bool Server::start()
    {
        if (!_startError.empty())
        {
            return false;
        }

        try
        {
            // Issue a task to the asio context - This is important
            // as it will prime the context with "work", and stop it
            // from exiting immediately. Since this is a server, we 
            // want it primed ready to handle clients trying to
            // connect.
            waitForClientConnection();

            // Launch the asio context in its own thread
            _threadContext = std::thread
            (
                [this]()
                {
                    SetThreadName("ASIO_SERVER_THREAD");
                    _asioContext.run();
                }
            );
        }
        catch (std::exception& e)
        {
            // Something prohibited the server from listening
            _startError = e.what();
            return false;
        }

        Console::printfn(LOCALE_STR("SERVER_STARTED"));
        return true;
    }

    void Server::stop()
    {
        _shutdownTimedOut.store(false, std::memory_order_release);

        const bool wasRunning = _threadContext.joinable();
        if (wasRunning)
        {
            const auto deadline = std::chrono::steady_clock::now() + _disconnectTimeout;
            boost::asio::post(_asioContext, [this]()
            {
                boost::system::error_code ignored;
                _asioAcceptor.close(ignored);
                for (const std::weak_ptr<Connection>& entry : _openConnections)
                {
                    if (const Connection_ptr connection = entry.lock())
                    {
                        connection->disconnect();
                    }
                }

                {
                    LockGuard<Mutex> lock(_shutdownMutex);
                    _shutdownStarted = true;
                }
                _shutdownCv.notify_one();
            });

            bool completed = false;
            {
                UniqueLock<Mutex> lock(_shutdownMutex);
                completed = _shutdownCv.wait_until(lock, deadline, [this]() { return _shutdownStarted; });
            }
            if (completed)
            {
                // The acceptor is closed, so the context thread no longer changes the list
                for (const std::weak_ptr<Connection>& entry : _openConnections)
                {
                    const Connection_ptr connection = entry.lock();
                    if (connection && !connection->waitUntilClosed(deadline))
                    {
                        completed = false;
                        break;
                    }
                }
            }
            if (!completed)
            {
                _shutdownTimedOut.store(true, std::memory_order_release);
                Console::errorfn(LOCALE_STR("NETWORK_ERROR_CODE_ERROR"), "Timed out shutting down server connections");
            }
        }

        _asioContext.stop();

        if (_threadContext.joinable())
        {
            _threadContext.join();
        }

        boost::system::error_code ignored;
        _asioAcceptor.close(ignored);

        for (const std::weak_ptr<Connection>& entry : _openConnections)
        {
            if (const Connection_ptr connection = entry.lock())
            {
                connection->closeNow();
            }
        }

        _messagesIn.clear();
        _acceptedConnections.clear();
        _fileRequests.clear();
        _openConnections.clear();
        _deqConnections.clear();

        if (wasRunning)
        {
            Console::printfn(LOCALE_STR("SERVER_STOPPED"));
        }
    }

    // ASYNC - Instruct asio to wait for connection
    void Server::waitForClientConnection()
    {
        // Prime context with an instruction to wait until a socket connects. This
        // is the purpose of an "acceptor" object. It will provide a unique socket
        // for each incoming connection attempt
        _asioAcceptor.async_accept
        (
            [this](std::error_code ec, boost::asio::ip::tcp::socket socket)
            {
                if (!_asioAcceptor.is_open())
                {
                    boost::system::error_code ignored;
                    socket.close(ignored);
                    return;
                }
                // Triggered by incoming connection request
                if (!ec)
                {
                    acceptClient(MOV(socket));
                }
                else
                {
                    // Error has occurred during acceptance
                    Console::errorfn(LOCALE_STR("SERVER_EXCEPTION"), ec.message());
                }

                waitForClientConnection();
            });
    }

    void Server::acceptClient(boost::asio::ip::tcp::socket socket)
    {
        boost::system::error_code error;
        const boost::asio::ip::tcp::endpoint endpoint = socket.remote_endpoint(error);
        if (error)
        {
            // The peer has already left
            Console::errorfn(LOCALE_STR("NETWORK_ERROR_CODE_ERROR"), error.message());
            return;
        }

        std::ostringstream os;
        os << endpoint;
        Console::printfn(LOCALE_STR("SERVER_NEW_INCOMING_CONNECTION"), os.str());
        Connection_ptr newconn = std::make_shared<Connection>(Connection::Owner::SERVER, _asioContext, MOV(socket), _messagesIn);
        newconn->remoteAddress(endpoint.address());

        eastl::erase_if(_openConnections, [](const std::weak_ptr<Connection>& entry)
        {
            const Connection_ptr connection = entry.lock();
            return connection == nullptr || !connection->isConnected();
        });

        // Peers that join and leave while nothing updates the server must not pile up either
        const bool isFull = _openConnections.size() >= Config::Networking::MAX_SERVER_CONNECTIONS ||
                            _acceptedConnections.count() >= Config::Networking::MAX_SERVER_CONNECTIONS;

        // Give the user server a chance to deny connection
        if (!isFull && onClientConnect(newconn))
        {
            _openConnections.push_back(newconn);

            // Very important! Issue a task to the connection's
            // asio context to sit and wait for bytes to arrive!
            newconn->connectToClient(_IDCounter++);
            Console::printfn(LOCALE_STR("SERVER_NEW_CONNECTION_ACCEPTED"), newconn->id());

            // The next update adds it to the container of connections. Its packets are read
            // on this thread, so they reach the message queue after this
            _acceptedConnections.push_back(MOV(newconn));
        }
        else
        {
            Console::printfn(LOCALE_STR("SERVER_NEW_CONNECTION_DENIED"));

            newconn->closeNow();
        }
    }

    void Server::messageClient(Connection_ptr client, const NetworkPacket& msg)
    {
        if (client && client->isConnected())
        {
            client->send(msg);
        }
    }

    void Server::messageAllClients(const NetworkPacket& msg, Connection_ptr ignoreClient)
    {
        for (const Connection_ptr& client : _deqConnections)
        {
            if (client != ignoreClient && client->isConnected())
            {
                client->send(msg);
            }
        }
    }

    void Server::addAcceptedConnections()
    {
        const size_t acceptedCount = _acceptedConnections.count();
        for (size_t i = 0u; i < acceptedCount; ++i)
        {
            _deqConnections.push_back(_acceptedConnections.pop_front());
        }
    }

    void Server::removeClosedConnections()
    {
        for (size_t i = 0u; i < _deqConnections.size();)
        {
            // What a client sent before it left is still handled first
            if (_deqConnections[i]->isConnected() || _deqConnections[i]->hasWaitingPackets())
            {
                ++i;
                continue;
            }

            // Removed first, so that the callback may message the clients that remain
            const Connection_ptr client = MOV(_deqConnections[i]);
            _deqConnections.erase(_deqConnections.begin() + i);
            onClientDisconnect(client);
        }
    }

    // Force server to respond to incoming messages
    void Server::update(const size_t nMaxMessages, const bool bWait)
    {
        if (bWait && _fileRequests.empty())
        {
            _messagesIn.wait();
        }

        // Process as many messages as you can up to the value
        // specified. Later ones wait for the next update, so a client
        // that keeps sending cannot hold this one up
        const size_t messageCount = std::min(nMaxMessages, _messagesIn.count());

        // After counting, so that every client whose message is handled below is in the list
        addAcceptedConnections();

        for (size_t i = 0u; i < messageCount; ++i)
        {
            auto msg = _messagesIn.pop_front();
            msg._remote->onPacketTaken();

            receiveMessage(msg._remote, msg._msg);
        }

        removeClosedConnections();

        answerFileRequest();
    }

    bool Server::onClientConnect(Connection_ptr client)
    {
        NetworkPacket msg{ OPCodes::SMSG_ACCEPT };
        client->send(msg);
        return true;
    }

    void Server::onClientDisconnect(Connection_ptr client)
    {
        Console::printfn(LOCALE_STR("SERVER_CLIENT_DISCONNECTED"), client->id());
    }

    void Server::receiveMessage(Connection_ptr client, NetworkPacket& msg)
    {
        switch (msg.header()._opCode)
        {
            case OPCodes::CMSG_HEARTBEAT:
            {
                U8 codeIn{U8_MAX};
                msg >> codeIn;
                if ( msg.isMalformed() )
                {
                    break;
                }
                Console::printfn(LOCALE_STR("SERVER_ON_RECEIVE_HEARTBEAT"), codeIn, client->id());
            } break;
            case OPCodes::CMSG_PING:
            {
                D64 timeIn = 0.;
                msg >> timeIn;
                if ( msg.isMalformed() )
                {
                    break;
                }
                Console::printfn(LOCALE_STR("SERVER_ON_RECEIVE_PING"), timeIn, client->id());

                NetworkPacket msgOut{ OPCodes::SMSG_PONG };
                msgOut << timeIn;
                msgOut << Time::App::ElapsedMilliseconds();

                client->send(msgOut);
            } break;
            case OPCodes::CMSG_ALL:
            {
                Console::printfn(LOCALE_STR("SERVER_ON_RECEIVE_MSG_ALL"), client->id());
                NetworkPacket msgOut{ OPCodes::SMSG_MSG };
                msgOut << client->id();
                messageAllClients(msgOut, client);
            } break;
            case OPCodes::CMSG_ENTITY_UPDATE:
            {
                I64 guid {-1};
                U32 frameCount{0u};
                msg >> guid;
                msg >> frameCount;
                if ( msg.isMalformed() )
                {
                    break;
                }

                Console::printfn(LOCALE_STR("SERVER_ON_RECEIVE_ENTITY_UPDATE"), client->id(), guid);

                NetworkPacket msgOut{ OPCodes::SMSG_ENTITY_UPDATE };
                msgOut << client->id();
                msgOut << guid;
                msgOut << frameCount;
                messageAllClients(msgOut, client);
            } break;
            case OPCodes::MSG_NOP:
            {
                Console::printfn(LOCALE_STR("SERVER_ON_RECEIVE_NOP"));
            } break;
            case OPCodes::CMSG_REQUEST_FILE:
            {
                queueFileRequest(client, msg);
            } break;
            default: break;
        }
    }

    void Server::queueFileRequest(const Connection_ptr& client, NetworkPacket& msg)
    {
        U32 requestID{ 0u };
        U64 sceneID{ 0u };
        string folder;
        string fileName;
        msg >> requestID;
        msg >> sceneID;
        msg >> folder;
        msg >> fileName;
        if ( msg.isMalformed() )
        {
            logRefusedFile( client, FileTransferError::MALFORMED_REQUEST );
            return;
        }

        TransferPath path;
        FileTransferError error = ResolveTransferPath( _sceneFolder, folder, fileName, path );
        if ( error == FileTransferError::NONE && sceneID != _sceneID )
        {
            error = FileTransferError::OTHER_SCENE;
        }

        if ( error == FileTransferError::NONE )
        {
            auto queue = std::ranges::find( _fileRequests, client, &FileRequestQueue::_client );
            if ( queue == _fileRequests.end() )
            {
                queue = _fileRequests.insert( queue, FileRequestQueue{ ._client = client, ._requests = {} } );
            }
            if ( queue->_requests.size() < Config::Networking::MAX_OPEN_FILE_REQUESTS )
            {
                queue->_requests.push_back( { ._path = MOV( path ), ._id = requestID } );
                return;
            }
            error = FileTransferError::TOO_MANY_REQUESTS;
        }

        // Refused without touching the disk, so there is no need to wait for a turn
        sendFile( client, requestID, folder, fileName, error, {} );
    }

    void Server::answerFileRequest()
    {
        // Clients that left or still receive a file do not use up the turn
        std::erase_if( _fileRequests, []( const FileRequestQueue& queue ) { return !queue._client->isConnected(); } );
        const auto next = std::ranges::find_if( _fileRequests, []( const FileRequestQueue& queue ) { return !queue._client->hasUnsentFile(); } );
        if ( next == _fileRequests.end() )
        {
            return;
        }

        FileRequestQueue queue = MOV( *next );
        _fileRequests.erase( next );
        const FileRequest request = MOV( queue._requests.front() );
        queue._requests.pop_front();

        TransferPath currentPath;
        vector<Byte> fileData;
        FileTransferError error = ResolveTransferPath( _sceneFolder, request._path._folder, request._path._fileName, currentPath );
        if ( error == FileTransferError::NONE )
        {
            error = currentPath == request._path ? ReadTransferFile( _sceneFolder,
                                                                     request._path._folder,
                                                                     request._path._fileName,
                                                                     queue._client->remoteAddress(),
                                                                     _sentFileBytes,
                                                                     fileData )
                                                 : FileTransferError::SCENE_CHANGED;
        }
        sendFile( queue._client, request._id, request._path._folder, request._path._fileName, error, fileData );

        if ( !queue._requests.empty() )
        {
            _fileRequests.push_back( MOV( queue ) );
        }
    }

    void Server::sendFile( const Connection_ptr& client,
                           const U32 requestID,
                           const string& folder,
                           const string& fileName,
                           const FileTransferError error,
                           const vector<Byte>& fileData )
    {
        const bool flag = error == FileTransferError::NONE;
        if ( error == FileTransferError::SERVER_LIMIT_REACHED )
        {
            if ( !_isServerFileLimitLogged )
            {
                _isServerFileLimitLogged = true;
                Console::errorfn( LOCALE_STR( "SERVER_FILE_LIMIT_REACHED" ) );
            }
        }
        else if ( !flag )
        {
            logRefusedFile( client, error );
        }

        NetworkPacket msgOut{ OPCodes::SMSG_SEND_FILE };
        msgOut << requestID;
        msgOut << flag;
        msgOut << folder;
        msgOut << fileName;
        if ( flag )
        {
            msgOut << fileData;
        }
        client->send( MOV( msgOut ) );
    }

    void Server::logRefusedFile( const Connection_ptr& client, const FileTransferError error )
    {
        if ( !client->isFileRefusalLogged() )
        {
            // The client chose the name, so it stays out of the log
            client->isFileRefusalLogged( true );
            Console::errorfn( LOCALE_STR( "SERVER_REFUSED_FILE" ), client->id(), Names::fileTransferError[to_base( error )] );
        }
    }

    void Server::sceneFolder( const ResourcePath& folder, const U64 sceneID )
    {
        _sceneFolder = folder;
        _sceneID = sceneID;
    }
} //namespace Divide::Networking
