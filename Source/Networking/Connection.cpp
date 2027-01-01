#include "Headers/Connection.h"

#include "Utility/Headers/Localization.h"

#include <boost/asio/connect.hpp>
#include <boost/asio/write.hpp>
#include <boost/asio/read.hpp>

namespace Divide::Networking
{
    Connection::Connection(Owner parent, boost::asio::io_context& asioContext, boost::asio::ip::tcp::socket socket, OwnedPacketQueue& qIn)
        : _socket(MOV(socket))
        , _asioContext(asioContext)
        , _closeTimer(asioContext)
        , _messagesIn(qIn)
        , _msgTemporaryIn(OPCodes::MSG_NOP)
        , _ownerType( parent )
        , _isSocketOpen(_socket.is_open())
    {
    }

    Connection::~Connection()
    {
    }

    void Connection::connectToClient(const U32 uid)
    {
        if (_ownerType == Owner::SERVER && _socket.is_open() )
        {
            _id = uid;
            readHeader();
        }
    }

    void Connection::connectToServer(const boost::asio::ip::tcp::resolver::results_type& endpoints)
    {
        // Only clients can connect to servers
        if (_ownerType == Owner::CLIENT)
        {
            _isSocketOpen = true;
            boost::asio::async_connect
            (
                _socket,
                endpoints,
                [this, lifetime = weak_from_this().lock()](std::error_code ec,
                                                           [[maybe_unused]] boost::asio::ip::tcp::endpoint endpoint)
                {
                    if (!ec)
                    {
                        readHeader();
                    }
                    else
                    {
                        Console::errorfn(LOCALE_STR("NETWORK_ERROR_CODE_ERROR"), ec.message());
                        closeSocket();
                    }
                });
        }
    }

    void Connection::disconnect()
    {
        // The second post lets sends already queued by the caller's handler run first.
        boost::asio::post(_asioContext, [this, lifetime = weak_from_this().lock()]()
        {
            boost::asio::post(_asioContext, [this, lifetime]() { beginDisconnect(); });
        });
    }

    bool Connection::waitUntilClosed(const std::chrono::milliseconds timeout)
    {
        return waitUntilClosed(std::chrono::steady_clock::now() + timeout);
    }

    bool Connection::waitUntilClosed(const std::chrono::steady_clock::time_point deadline)
    {
        UniqueLock<Mutex> lock(_closeMutex);
        return _closeCv.wait_until(lock, deadline, [this]() { return !_isSocketOpen; });
    }

    void Connection::closeNow()
    {
        closeSocket();
    }

    void Connection::closeSocket()
    {
        boost::system::error_code ignored;
        _socket.close(ignored);
        _closeTimer.cancel();
        {
            LockGuard<Mutex> lock(_closeMutex);
            _isSocketOpen = false;
        }
        _closeCv.notify_all();
    }

    void Connection::beginDisconnect()
    {
        if (_closeRequested.exchange(true))
        {
            return;
        }

        if (!_socket.is_open())
        {
            closeSocket();
            return;
        }

        _closeTimer.expires_after(closeTimeout());
        _closeTimer.async_wait([this, lifetime = weak_from_this().lock()](const boost::system::error_code ec)
        {
            if (!ec && _socket.is_open())
            {
                Console::errorfn(LOCALE_STR("NETWORK_ERROR_CODE_ERROR"), "Timed out waiting for peer to close connection");
                closeSocket();
            }
        });

        // Keep reading so unread peer data is drained and we observe the peer's FIN.
        // Closing a socket with unread data makes the OS send RST (WSAECONNRESET on the peer).
        if (!_reading)
        {
            readHeader();
        }

        if (_messagesOut.empty())
        {
            shutdownSend();
        }
    }

    void Connection::onWriteQueueDrained()
    {
        if (_closeRequested)
        {
            shutdownSend();
        }
    }

    void Connection::onPacketSent()
    {
        if (_messagesOut.front().header()._opCode == OPCodes::SMSG_SEND_FILE)
        {
            _unsentFiles.fetch_sub(1u, std::memory_order_relaxed);
        }
        _messagesOut.pop_front();

        if (!_messagesOut.empty())
        {
            writeHeader();
        }
        else
        {
            onWriteQueueDrained();
        }
    }

    void Connection::onWriteFailed(const std::error_code& ec)
    {
        Console::errorfn(LOCALE_STR("NETWORK_ERROR_CODE_ERROR"), ec.message());
        closeSocket();

        // The owner may keep a dead connection for a while, so its files must not stay in memory with it.
        // Closing the socket from elsewhere ends the pending write here too.
        while (!_messagesOut.empty())
        {
            if (_messagesOut.pop_front().header()._opCode == OPCodes::SMSG_SEND_FILE)
            {
                _unsentFiles.fetch_sub(1u, std::memory_order_relaxed);
            }
        }
    }

    void Connection::shutdownSend()
    {
        boost::system::error_code ec;
        _socket.shutdown(boost::asio::ip::tcp::socket::shutdown_send, ec);
        if (ec)
        {
            Console::errorfn(LOCALE_STR("NETWORK_ERROR_CODE_ERROR"), ec.message());
            closeSocket();
        }
        else if (_peerEof)
        {
            closeSocket();
        }
    }

    void Connection::handleReadError(const boost::system::error_code& ec, const bool atPacketBoundary)
    {
        _reading = false;

        const bool closing = _closeRequested;
        const bool eof = ec == boost::asio::error::eof;
        if (eof && !atPacketBoundary)
        {
            Console::errorfn(LOCALE_STR("NETWORK_ERROR_CODE_ERROR"), ec.message());
        }
        if (closing && (eof || ec == boost::asio::error::operation_aborted))
        {
            if (eof)
            {
                _peerEof = true;
                if (_messagesOut.empty())
                {
                    closeSocket();
                    return;
                }

                // Keep the send side alive until queued writes drain.
                return;
            }
        }
        else if (eof)
        {
            if (atPacketBoundary && _ownerType == Owner::SERVER)
            {
                Console::printfn(LOCALE_STR("SERVER_CLIENT_DISCONNECTED"), _id);
            }
        }
        else
        {
            Console::errorfn(LOCALE_STR("NETWORK_ERROR_CODE_ERROR"), ec.message());
        }

        closeSocket();
    }

    bool Connection::isConnected() const
    {
        return _isSocketOpen && !_closeRequested;
    }

    bool Connection::isSocketOpen() const noexcept
    {
        return _isSocketOpen;
    }

    bool Connection::hasUnsentFile() const noexcept
    {
        return _unsentFiles.load(std::memory_order_relaxed) > 0u;
    }

    void Connection::send(NetworkPacket p)
    {
        const std::optional<size_t> maxBodyBytes = MaxPacketBodyBytes( p.header()._opCode, _ownerType == Owner::SERVER ? PacketSender::SERVER : PacketSender::CLIENT );
        if ( !maxBodyBytes.has_value() || p.header()._byteLength > *maxBodyBytes )
        {
            // The peer would close the connection
            Console::errorfn( LOCALE_STR( "NETWORK_INVALID_PACKET_SEND" ), to_base( p.header()._opCode ), p.header()._byteLength );
            return;
        }

        if (p.header()._opCode == OPCodes::SMSG_SEND_FILE)
        {
            _unsentFiles.fetch_add(1u, std::memory_order_relaxed);
        }

        boost::asio::post
        (
            _asioContext,
            [this, lifetime = weak_from_this().lock(), p = MOV(p)]() mutable
            {
                if (_closeRequested || !_socket.is_open())
                {
                    if (p.header()._opCode == OPCodes::SMSG_SEND_FILE)
                    {
                        _unsentFiles.fetch_sub(1u, std::memory_order_relaxed);
                    }
                    return;
                }

                // If the queue has a message in it, then we must 
                // assume that it is in the process of asynchronously being written.
                // Either way add the message to the queue to be output. If no messages
                // were available to be written, then start the process of writing the
                // message at the front of the queue.
                const bool writingMessage = !_messagesOut.empty();
                _messagesOut.push_back(MOV(p));

                if (!writingMessage)
                {
                    writeHeader();
                }
            }
        );
    }

    void Connection::writeHeader()
    {

        // If this function is called, we know the outgoing message queue must have 
        // at least one message to send. So allocate a transmission buffer to hold
        // the message, and issue the work - asio, send these bytes
        boost::asio::async_write
        (
            _socket,
            boost::asio::buffer(&_messagesOut.front().header(), NetworkPacket::HEADER_SIZE),
            [this, lifetime = weak_from_this().lock()](std::error_code ec, [[maybe_unused]] std::size_t length)
            {
                // asio has now sent the bytes - if there was a problem an error would be available...
                if (!ec)
                {
                    // ... no error, so check if the message header just sent also has a message body...
                    if (_messagesOut.front().header()._byteLength > 0u)
                    {
                        // ...it does, so issue the task to write the body bytes
                        writeBody();
                    }
                    else
                    {
                        // ...it didn't, so we are done with this message
                        onPacketSent();
                    }
                }
                else
                {
                    // ...asio failed to write the message, we could analyse why but 
                    // for now simply assume the connection has died by closing the
                    // socket. When a future attempt to write to this client fails due
                    // to the closed socket, it will be tidied up.
                    onWriteFailed(ec);
                }
            }
        );
    }

    // ASYNC - Prime context to write a message body
    void Connection::writeBody()
    {
        // If this function is called, a header has just been sent, and that header
        // indicated a body existed for this message. Fill a transmission buffer
        // with the body data, and send it!
        boost::asio::async_write
        (
            _socket,
            boost::asio::buffer(_messagesOut.front().body().contents(), _messagesOut.front().body().bufferSize()),
            [this, lifetime = weak_from_this().lock()](std::error_code ec, [[maybe_unused]] std::size_t length)
            {
                if (!ec)
                {
                    // Sending was successful, so we are done with the message
                    onPacketSent();
                }
                else
                {
                    // Sending failed, see WriteHeader() equivalent for description
                    onWriteFailed(ec);
                }
            }
        );
    }

    void Connection::expectFile()
    {
        _expectedFiles.fetch_add( 1u );
    }

    void Connection::onPacketTaken()
    {
        _waitingPackets.fetch_sub( 1u );
    }

    bool Connection::hasWaitingPackets() const
    {
        return _waitingPackets.load() > 0u;
    }

    void Connection::onPacketHandled( const NetworkPacket& packet )
    {
        if ( packet.isMalformed() && !_isMalformedPacketLogged )
        {
            _isMalformedPacketLogged = true;
            Console::errorfn( LOCALE_STR( "NETWORK_MALFORMED_PACKET" ), to_base( packet.header()._opCode ), id() );
        }
    }

    bool Connection::acceptsHeader( const NetworkPacket::Header& header )
    {
        const std::optional<size_t> maxBodyBytes = MaxPacketBodyBytes( header._opCode, _ownerType == Owner::SERVER ? PacketSender::CLIENT : PacketSender::SERVER );
        if ( !maxBodyBytes.has_value() )
        {
            return false;
        }

        if ( header._opCode == OPCodes::SMSG_SEND_FILE )
        {
            // Every reply uses up a request, refusals too. Nothing else lowers the count, so it cannot drop below zero here
            if ( _expectedFiles.load() == 0u )
            {
                return header._byteLength <= Config::Networking::MAX_PACKET_BODY_BYTES;
            }
            _expectedFiles.fetch_sub( 1u );
        }

        return header._byteLength <= *maxBodyBytes;
    }

    // ASYNC - Prime context ready to read a message header
    void Connection::readHeader()
    {
        // If this function is called, we are expecting asio to wait until it receives
        // enough bytes to form a header of a message. We know the headers are a fixed
        // size, so allocate a transmission buffer large enough to store it. In fact, 
        // we will construct the message in a "temporary" message object as it's 
        // convenient to work with.
        _reading = true;
        boost::asio::async_read
        (
            _socket,
            boost::asio::buffer(&_msgTemporaryIn._header, NetworkPacket::HEADER_SIZE),
            [this, lifetime = weak_from_this().lock()](const boost::system::error_code ec, std::size_t length)
            {
                if (!ec)
                {
                    // Checked before the header's length sizes anything
                    if ( !acceptsHeader( _msgTemporaryIn._header ) )
                    {
                        Console::errorfn( LOCALE_STR( "NETWORK_INVALID_PACKET_RECEIVE" ),
                                          to_base( _msgTemporaryIn._header._opCode ),
                                          _msgTemporaryIn._header._byteLength );
                        // The stream has no marker to continue from after a header that cannot be trusted
                        _reading = false;
                        closeSocket();
                        return;
                    }

                    // A complete message header has been read, check if this message has a body to follow...
                    if (_msgTemporaryIn._header._byteLength > 0u)
                    {
                        // ...it does, so allocate enough space in the messages' body
                        // vector, and issue asio with the task to read the body.
                        _msgTemporaryIn._body.resize(_msgTemporaryIn._header._byteLength);
                        readBody();
                    }
                    else
                    {
                        // it doesn't, so add this bodyless message to the connections incoming message queue.
                        // The previous message's body must not stand in for the missing one
                        _msgTemporaryIn._body.clear();
                        addToIncomingMessageQueue();
                    }
                }
                else
                {
                    // Reading from the client went wrong, most likely a disconnect
                    // has occurred. Close the socket and let the system tidy it up later.
                    handleReadError(ec, length == 0u);
                }
            }
        );
    }

    // ASYNC - Prime context ready to read a message body
    void Connection::readBody()
    {
        // If this function is called, a header has already been read, and that header
        // request we read a body, The space for that body has already been allocated
        // in the temporary message object, so just wait for the bytes to arrive...

        vector<Byte>& storage = Attorney::ByteBufferStorageAccessor::bufferStorage(_msgTemporaryIn._body);

        boost::asio::async_read
        (
            _socket,
            boost::asio::buffer(storage.data(), storage.size()),
            [this, lifetime = weak_from_this().lock()](const boost::system::error_code ec, [[maybe_unused]] std::size_t length)
            {
                if (!ec)
                {
                    // ...and they have! The message is now complete, so add the whole message to incoming queue
                    addToIncomingMessageQueue();
                }
                else
                {
                    // As above!
                    handleReadError(ec, false);
                }
            }
        );
    }

    // Once a full message is received, add it to the incoming queue
    void Connection::addToIncomingMessageQueue()
    {
        if ( !_isSocketOpen )
        {
            // A failed write closed the socket while this packet was on its way here. The owner may have dropped the connection since
            _reading = false;
            return;
        }

        // Counted before the packet is visible to the thread that takes it
        if ( _waitingPackets.fetch_add( 1u ) >= Config::Networking::MAX_WAITING_PACKETS )
        {
            // This one never enters the queue, so nothing takes it out again
            _waitingPackets.fetch_sub( 1u );
            Console::errorfn( LOCALE_STR( "NETWORK_TOO_MANY_PACKETS" ), Config::Networking::MAX_WAITING_PACKETS );
            _reading = false;
            closeSocket();
            return;
        }

        // Shove it in queue, converting it to an "owned message", by initialising
        // with a shared pointer from this connection object
        if (_ownerType == Owner::SERVER)
        {
            _messagesIn.push_back({ shared_from_this(), MOV(_msgTemporaryIn) });
        }
        else
        {
            _messagesIn.push_back({ nullptr, MOV(_msgTemporaryIn) });
        }

        // We must now prime the asio context to receive the next message. It 
        // will just sit and wait for bytes to arrive, and the message construction
        // process repeats itself. Clever huh?
       readHeader();
    }
} //namespace Divide::Networking
