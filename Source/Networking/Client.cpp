#include "Headers/Client.h"
#include "Headers/Connection.h"

#include "Utility/Headers/Localization.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "ECS/Components/Headers/NetworkingComponent.h"

#include "Core/Time/Headers/ApplicationTimer.h"

#include <boost/asio/post.hpp>
#include <chrono>

namespace Divide::Networking
{
    Client::Client()
        : _heartbeatTimer(_context)
    {
    }

    Client::~Client()
    {
        // If the client is destroyed, always try and disconnect from server
        disconnect();
    }

    bool Client::connect(const std::string_view host, const U16 port)
    {
        try
        {
            // Resolve hostname/ip-address into tangible physical address
            boost::asio::ip::tcp::resolver resolver(_context);
            boost::asio::ip::tcp::resolver::results_type endpoints = resolver.resolve(host, std::to_string(port));

            _connection = std::make_unique<Connection>(Connection::Owner::CLIENT, _context, boost::asio::ip::tcp::socket(_context), _messagesIn);

            _connection->connectToServer(endpoints);

            _contextThread = std::thread
            (
                [&]()
                {
                    SetThreadName("ASIO_CLIENT_THREAD");
                    _context.run();
                }
            );
        }
        catch (std::exception& e)
        {
            Console::errorfn(LOCALE_STR("CLIENT_EXCEPTION"), e.what());
            _connection.reset();
            return false;
        }

        return true;
    }

    void Client::disconnect()
    {
        _stopping = true;
        _disconnectTimedOut = false;

        if (isConnected())
        {
            if (_contextThread.joinable())
            {
                // Graceful close on the context thread: flush writes, FIN, drain until the peer
                // closes. Stopping the context before this completes would leave the socket to be
                // destroyed with unread data, which the OS reports to the peer as a reset.
                _connection->disconnect();
                if (!_connection->waitUntilClosed(_disconnectTimeout))
                {
                    _disconnectTimedOut = true;
                    Console::errorfn(LOCALE_STR("NETWORK_ERROR_CODE_ERROR"), "Timed out waiting for peer to close connection");
                }
            }
        }

        // Either way, we're also done with the asio context...
        _context.stop();

        // ...and its thread
        if (_contextThread.joinable())
        {
            _contextThread.join();
        }

        // The context thread has stopped, so cancellation cannot race a timer reset.
        _heartbeatTimer.cancel();

        // Forced close for a timed out or never-started graceful shutdown
        if (_connection != nullptr)
        {
            _connection->closeNow();
        }

        _connection.reset();
        _fileReceiver.reset();
        _isUnrequestedFileLogged = false;
        _isReceiveLimitLogged = false;
    }


    bool Client::isConnected() const
    {
        if (_connection != nullptr)
        {
            return _connection->isConnected();
        }

        return false;
    }

    
    void Client::send(const NetworkPacket& p)
    {
        if (!_stopping && isConnected())
        {
            boost::asio::post(_context, [this, p]()
            {
                if (isConnected())
                {
                    sendMessage(p);
                    heartbeatWait();
                }
            });
        }
    }

    void Client::update()
    {
        if ( !isConnected() )
        {
            return;
        }

        // Packets that arrive from now on wait for the next update, so a server that keeps sending cannot hold this one up
        const size_t messageCount = _messagesIn.count();
        for (size_t i = 0u; i < messageCount; ++i)
        {
            NetworkPacket msg = _messagesIn.pop_front()._msg;
            _connection->onPacketTaken();
            receiveMessage(msg);
            _connection->onPacketHandled(msg);
        }

        if (!_heartbeatStarted)
        {
            _heartbeatStarted = true;
            boost::asio::post(_context, [this]()
            {
                if (!_stopping && isConnected())
                {
                    heartbeatSend();
                }
            });
        }
    }

    void Client::heartbeatWait()
    {
        if (_stopping || !isConnected())
        {
            return;
        }
        _heartbeatTimer.expires_after(std::chrono::seconds(2));
        const U64 generation = ++_heartbeatGeneration;
        _heartbeatTimer.async_wait
        (
            [this, generation](const boost::system::error_code ec)
            {
                if (ec == boost::asio::error::operation_aborted || _stopping || generation != _heartbeatGeneration)
                {
                    return;
                }
                if (ec)
                {
                    Console::errorfn(LOCALE_STR("NETWORK_ERROR_CODE_ERROR"), ec.message());
                    return;
                }
                heartbeatSend();
            }
        );
    }

    void Client::heartbeatSend()
    {
        if (_stopping || !isConnected())
        {
            return;
        }
        if ( ++_heartbeatCounter == HeartbeastPerPingRequest)
        {
            NetworkPacket msg{ OPCodes::CMSG_PING };
            msg << Time::App::ElapsedMilliseconds();
            _heartbeatCounter = 0u;
            sendMessage(msg);
        }
        else
        {
            NetworkPacket msg{ OPCodes::CMSG_HEARTBEAT };
            msg << U8_ZERO;
            sendMessage(msg);
        }
        heartbeatWait();
    }

    void Client::receiveMessage(NetworkPacket& msg)
    {
        Console::printfn(LOCALE_STR("CLIENT_MSG_RECEIVE"), to_base(msg.header()._opCode));
        switch (msg.header()._opCode)
        {
            default:
            case OPCodes::MSG_NOP:
            case OPCodes::SMSG_ACCEPT:
            case OPCodes::SMSG_DENY:   break;

            case OPCodes::SMSG_PONG: 
            {
                D64 timeClient = 0., timeServer = 0.;
                msg >> timeClient;
                msg >> timeServer;
                if ( msg.isMalformed() )
                {
                    break;
                }
                Console::printfn(LOCALE_STR("CLIENT_ON_RECEIVE_PONG"), timeClient, timeServer);
            } break;
            case OPCodes::SMSG_MSG:
            {
                U32 srcID{0u};
                msg >> srcID;
                if ( msg.isMalformed() )
                {
                    break;
                }
                Console::printfn(LOCALE_STR("CLIENT_ON_RECEIVE_MSG"), srcID);
            } break;
            case OPCodes::SMSG_ENTITY_UPDATE:
            {
                U32 srcID{ 0u };
                I64 targetGUID{-1};
                U32 frameCount{0u};
                msg >> srcID;
                msg >> targetGUID;
                msg >> frameCount;
                if ( msg.isMalformed() )
                {
                    break;
                }
                Console::printfn(LOCALE_STR("CLIENT_ON_RECEIVE_ENTITY_UPDATE"), targetGUID, srcID, frameCount);
                NetworkingComponent* comp = NetworkingComponent::GetReceiver(targetGUID);
                if ( comp != nullptr )
                {
                    comp->flagDirty(srcID, frameCount);
                }

            } break;
            case OPCodes::SMSG_SEND_FILE:
            {
                receiveFile(msg);
            } break;
        };
    }

    void Client::receiveFile(NetworkPacket& msg)
    {
        U32 requestID{ 0u };
        bool flag{ false };
        string folder;
        string fileName;
        msg >> requestID;
        msg >> flag;
        msg >> folder;
        msg >> fileName;
        if ( msg.isMalformed() )
        {
            return;
        }

        TransferPath path;
        const FileTransferError requestError = _fileReceiver.takeRequest( requestID, folder, fileName, path );

        // Everything in the packet is up to the server, so nothing below logs its text: only names that this client asked for
        if ( requestError != FileTransferError::NONE )
        {
            if ( !_isUnrequestedFileLogged )
            {
                _isUnrequestedFileLogged = true;
                Console::errorfn( LOCALE_STR( "CLIENT_UNREQUESTED_FILE" ), Names::fileTransferError[to_base( requestError )] );
            }
            return;
        }

        if ( !flag )
        {
            Console::printfn( LOCALE_STR( "CLIENT_ON_RECEIVE_FILE_DATA_ERROR" ), path._folder, path._fileName );
            return;
        }

        // The data is stored straight from the packet, so a wrong size from the server never reserves memory or reads past the end
        FileTransferError storeError = FileTransferError::MALFORMED_REPLY;
        U32 fileBytes{ 0u };
        if ( msg.body().bufferSize() >= sizeof( fileBytes ) )
        {
            msg >> fileBytes;
            const ByteBuffer& body = msg.body();
            if ( body.bufferSize() == fileBytes )
            {
                storeError = _fileReceiver.store( path, { body.contents() + body.rpos(), fileBytes } );
            }
        }

        if ( storeError == FileTransferError::SESSION_LIMIT_REACHED || storeError == FileTransferError::RECEIVED_FOLDER_FULL )
        {
            if ( !_isReceiveLimitLogged )
            {
                _isReceiveLimitLogged = true;
                Console::errorfn( LOCALE_STR( "CLIENT_RECEIVE_LIMIT_REACHED" ), Names::fileTransferError[to_base( storeError )] );
            }
            return;
        }

        if ( storeError != FileTransferError::NONE )
        {
            Console::errorfn( LOCALE_STR( "CLIENT_FAIL_SAVE_FILE" ),
                              path._folder,
                              path._fileName,
                              fileBytes,
                              Names::fileTransferError[to_base( storeError )] );
            return;
        }

        Console::printfn( LOCALE_STR( "CLIENT_ON_RECEIVE_FILE_DATA" ), path._folder, path._fileName, fileBytes );
    }

    void Client::sendMessage(const NetworkPacket& msg)
    {
        Console::printfn(LOCALE_STR("CLIENT_MSG_SEND"), to_base(msg.header()._opCode));
        _connection->send(msg);
    }

    bool Client::requestFile(const ResourcePath& path, const string& name)
    {
        if ( !isConnected() )
        {
            return false;
        }

        // Names the narrow encoding cannot represent are refused, not converted
        const std::u8string folder = path.fileSystemPath().generic_u8string();

        FileRequest request;
        const FileTransferError error = _fileReceiver.request( std::string_view{ reinterpret_cast<const char*>( folder.data() ), folder.size() },
                                                               name,
                                                               request );
        if ( error != FileTransferError::NONE )
        {
            Console::errorfn( LOCALE_STR( "CLIENT_FAIL_REQUEST_FILE" ), Names::fileTransferError[to_base( error )] );
            return false;
        }

        NetworkPacket msg{OPCodes::CMSG_REQUEST_FILE};
        msg << request._id;
        msg << _sceneID;
        msg << request._path._folder;
        msg << request._path._fileName;
        _connection->expectFile();
        send(msg);
        return true;
    }

    void Client::sceneFolder( const ResourcePath& folder, const U64 sceneID )
    {
        _sceneID = sceneID;
        _fileReceiver.sceneFolder( folder );
    }
} //namespace Divide::Networking
