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
#ifndef DVD_NETWORKING_CONNECTION_H_
#define DVD_NETWORKING_CONNECTION_H_	

#include "Common.h"
#include <boost/asio/steady_timer.hpp>

namespace Divide
{
namespace Networking
{
    class Connection : public std::enable_shared_from_this<Connection>
    {
        public:
            // A connection is "owned" by either a server or a client, and its
            // behaviour is slightly different bewteen the two.
            enum class Owner : U8
            {
                SERVER,
                CLIENT
            };

        public:
            // Constructor: Specify Owner, connect to context, transfer the socket. Provide reference to incoming message queue
            Connection(Owner parent, boost::asio::io_context& asioContext, boost::asio::ip::tcp::socket socket, OwnedPacketQueue& qIn);

            virtual ~Connection();

            // This ID is used system wide - its how clients will understand other clients exist across the whole system.

            PROPERTY_R(U32, id, 0u);

            /// Where the client connected from. Set by the server before the connection starts
            PROPERTY_RW(boost::asio::ip::address, remoteAddress);
            /// Set after the first refused file request, so a peer cannot fill the log with them
            PROPERTY_RW(bool, isFileRefusalLogged, false);
            /// Set it before disconnect()
            PROPERTY_RW(std::chrono::milliseconds, closeTimeout, std::chrono::milliseconds{ Config::Networking::GRACEFUL_CLOSE_TIMEOUT_MS });

            void connectToClient(U32 uid = 0u);

            void connectToServer(const boost::asio::ip::tcp::resolver::results_type& endpoints);


            // ASYNC - Gracefully disconnect: flush queued writes, send FIN, keep draining
            // incoming data until the peer closes or closeTimeout() passes, then close the socket.
            // Requires a running context thread. Use waitUntilClosed() to observe completion.
            void disconnect();

            // Blocks until the socket has been closed or the timeout expires. True if closed.
            bool waitUntilClosed(std::chrono::milliseconds timeout);
            bool waitUntilClosed(std::chrono::steady_clock::time_point deadline);

            // Immediately close the socket on the context thread or after it has stopped.
            void closeNow();

            /// False once disconnect() takes effect. Packets may still arrive until the socket closes
            bool isConnected() const;
            [[nodiscard]] bool isSocketOpen() const noexcept;

            // ASYNC - Send a message, connections are one-to-one so no need to specifiy the target, for a client, the target is the server and vice versa
            void send(NetworkPacket p);

            /// Client side: lets one more SMSG_SEND_FILE packet carry a whole file. Call it before sending the request
            void expectFile();

            /// Call it after taking one of this connection's packets out of the incoming queue
            void onPacketTaken();
            [[nodiscard]] bool hasWaitingPackets() const;

            /// Call it after handling a packet. Logs only this connection's first malformed one, so a peer cannot fill the log with them
            void onPacketHandled(const NetworkPacket& packet);

            /// True from sending a SMSG_SEND_FILE packet until its last byte is on its way or the connection fails
            [[nodiscard]] bool hasUnsentFile() const noexcept;

        private:
            // ASYNC - Prime context to write a message header
            void writeHeader();

            // ASYNC - Prime context to write a message body
            void writeBody();

            // ASYNC - Prime context ready to read a message header
            void readHeader();

            /// Context thread: checks a received header before its length reserves any memory
            [[nodiscard]] bool acceptsHeader(const NetworkPacket::Header& header);

            // ASYNC - Prime context ready to read a message body
            void readBody();

            // Once a full message is received, add it to the incoming queue
            void addToIncomingMessageQueue();

            // Context thread: start a graceful shutdown
            void beginDisconnect();
            void onWriteQueueDrained();
            /// Removes the packet that was just sent and starts on the next one
            void onPacketSent();
            /// Closes the socket and drops everything still queued
            void onWriteFailed(const std::error_code& ec);
            void shutdownSend();
            void handleReadError(const boost::system::error_code& ec, bool atPacketBoundary);
            void closeSocket();

    protected:
        // Each connection has a unique socket to a remote 
        boost::asio::ip::tcp::socket _socket;

        // This context is shared with the whole asio instance
        boost::asio::io_context& _asioContext;

        boost::asio::steady_timer _closeTimer;

        // This queue holds all messages to be sent to the remote side of this connection
        PacketQueue _messagesOut;

        // SMSG_SEND_FILE packets on their way through the queue above
        std::atomic<U32> _unsentFiles{ 0u };

        // This references the incoming queue of the parent object
        OwnedPacketQueue& _messagesIn;

        // Incoming messages are constructed asynchronously, so we will
        // store the part assembled message here, until it is ready
        NetworkPacket _msgTemporaryIn;

        // Replies to file requests that are still to come
        std::atomic<U32> _expectedFiles{ 0u };

        // Packets in the incoming queue that came from this connection
        std::atomic<U32> _waitingPackets{ 0u };

        // Only for the thread that handles the packets
        bool _isMalformedPacketLogged{ false };

        // The "owner" decides how some of the connection behaves
        Owner _ownerType{ Owner::SERVER };

        // Context thread only
        bool _reading{ false };
        std::atomic_bool _closeRequested{ false };
        bool _peerEof{ false };

        std::mutex _closeMutex;
        std::condition_variable _closeCv;
        std::atomic_bool _isSocketOpen{ false }; ///< Only the context thread may ask the socket itself
    };

    FWD_DECLARE_MANAGED_CLASS(Connection);
} //namespace Networking
} //namespace Divide

#endif //DVD_NETWORKING_CONNECTION_H_
