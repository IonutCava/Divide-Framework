// Copyright (c) 2026 DIVIDE-Studio
#include "TemporaryDirectory.h"

#include "Core/Headers/Configuration.h"
#include "Networking/Headers/Client.h"
#include "Networking/Headers/Connection.h"
#include "Networking/Headers/Server.h"
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ip/udp.hpp>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/write.hpp>
#include <array>
#include <atomic>
#include <thread>

namespace Divide::Networking
{
    namespace
    {
        class LoopbackServer final : public Server
        {
        public:
            LoopbackServer()
                : Server(0u)
            {
            }

            boost::asio::ip::tcp::endpoint endpoint() const
            {
                const U16 port = _asioAcceptor.local_endpoint().port();
                return boost::asio::ip::tcp::endpoint(
                    boost::asio::ip::address_v4::loopback(),
                    port
                );
            }

            void setShutdownTimeout(const std::chrono::milliseconds timeout)
            {
                _disconnectTimeout = timeout;
            }

            bool shutdownTimedOut() const
            {
                return _shutdownTimedOut.load(std::memory_order_acquire);
            }

            bool waitForConnections(const U32 count, const std::chrono::milliseconds timeout)
            {
                const auto deadline = std::chrono::steady_clock::now() + timeout;
                while (std::chrono::steady_clock::now() < deadline)
                {
                    if (_connectionCount.load(std::memory_order_acquire) >= count)
                    {
                        return true;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds{ 1 });
                }
                return false;
            }

            [[nodiscard]] const std::deque<Connection_ptr>& connections() const
            {
                return _deqConnections;
            }

            [[nodiscard]] U32 acceptedCount() const
            {
                return _connectionCount.load(std::memory_order_acquire);
            }

            /// Updates the server until its list holds this many connections
            [[nodiscard]] bool updateUntilConnections(const size_t count)
            {
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{ 5 };
                update();
                while (_deqConnections.size() != count && std::chrono::steady_clock::now() < deadline)
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds{ 1 });
                    update();
                }
                return _deqConnections.size() == count;
            }

            vector<Connection_ptr> _disconnected;

        protected:
            bool onClientConnect(Connection_ptr client) override
            {
                _connectionCount.fetch_add(1u, std::memory_order_release);
                client->send(NetworkPacket{ OPCodes::SMSG_ACCEPT });
                return true;
            }

            void onClientDisconnect(Connection_ptr client) override
            {
                // The list must already be safe to use here
                messageAllClients(NetworkPacket{ OPCodes::MSG_NOP });
                _disconnected.push_back(MOV(client));
            }

            void receiveMessage(Connection_ptr, NetworkPacket&) override
            {
            }

        private:
            std::atomic<U32> _connectionCount{ 0u };
        };

        class HeartbeatClient final : public Client
        {
        public:
            HeartbeatClient()
                : _peer(_context)
            {
                using boost::asio::ip::tcp;
                tcp::acceptor acceptor(_context, tcp::endpoint(boost::asio::ip::address_v4::loopback(), 0));
                tcp::socket socket(_context);
                socket.connect(acceptor.local_endpoint());
                acceptor.accept(_peer);
                _connection = std::make_unique<Connection>(Connection::Owner::CLIENT, _context, std::move(socket), _messagesIn);
            }

            ~HeartbeatClient() { disconnect(); }

            void resetHeartbeat()
            {
                boost::asio::post(_context, [this]() { heartbeatWait(); });
            }

            void sendHeartbeat()
            {
                boost::asio::post(_context, [this]() { heartbeatSend(); });
            }

            void runFor(const std::chrono::milliseconds duration)
            {
                _context.restart();
                _context.run_for(duration);
            }

            U8 heartbeatCount() const { return _heartbeatCounter; }
            U64 generation() const { return _heartbeatGeneration; }

            vector<OPCodes> receivedOpcodes(const size_t packetCount)
            {
                vector<OPCodes> codes;
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
                while (codes.size() < packetCount)
                {
                    NetworkPacket::Header header;
                    readPeer(boost::asio::buffer(&header, sizeof(header)), deadline);
                    vector<Byte> body(header._byteLength);
                    readPeer(boost::asio::buffer(body.data(), body.size()), deadline);
                    codes.push_back(header._opCode);
                }
                return codes;
            }

            void start()
            {
                _work.emplace(_context.get_executor());
                _context.restart();
                _contextThread = std::thread([this]() { _context.run(); });
            }

            void setDisconnectTimeout(const std::chrono::milliseconds timeout) { _disconnectTimeout = timeout; }
            bool disconnectTimedOut() const { return _disconnectTimedOut; }

            void peerSend(const NetworkPacket& packet)
            {
                const NetworkPacket::Header header = packet.header();
                boost::asio::write(_peer, boost::asio::buffer(&header, sizeof(header)));
            }

            // Reads (non-blocking, bounded by a deadline) until the connection fails or is closed.
            boost::system::error_code peerReadUntilClosed(size_t& bytesRead)
            {
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
                boost::system::error_code error;
                _peer.non_blocking(true, error);
                std::array<char, 256> buffer;
                while (std::chrono::steady_clock::now() < deadline)
                {
                    const size_t count = _peer.read_some(boost::asio::buffer(buffer), error);
                    bytesRead += count;
                    if (error == boost::asio::error::would_block || error == boost::asio::error::try_again)
                    {
                        std::this_thread::yield();
                        continue;
                    }
                    if (error)
                    {
                        return error;
                    }
                }
                error = boost::asio::error::timed_out;
                return error;
            }

            void closePeer()
            {
                boost::system::error_code ignored;
                _peer.close(ignored);
            }

        private:
            void readPeer(const boost::asio::mutable_buffer buffer, const std::chrono::steady_clock::time_point deadline)
            {
                bool completed = false;
                boost::system::error_code error;
                boost::asio::async_read(_peer, buffer, [&](const boost::system::error_code ec, const size_t)
                {
                    error = ec;
                    completed = true;
                });
                _context.restart();
                while (!completed && _context.run_one_until(deadline) != 0u)
                {
                }
                const bool timedOut = !completed;
                if (timedOut)
                {
                    _peer.cancel();
                    _context.restart();
                    while (!completed)
                    {
                        _context.run_one();
                    }
                }
                REQUIRE_FALSE(timedOut);
                REQUIRE_FALSE(error);
            }

            boost::asio::ip::tcp::socket _peer;
            std::optional<boost::asio::executor_work_guard<boost::asio::io_context::executor_type>> _work;
        };

        /// The scene that both sides of a test run
        constexpr U64 SCENE_ID = 0x8877665544332211u;

        /// Answers packets like the engine's server, except while `_injected` holds packets: then it sends those instead, once
        class FileServer final : public Server
        {
        public:
            FileServer()
                : Server( 0u )
            {
            }

            [[nodiscard]] U16 port() const
            {
                return _asioAcceptor.local_endpoint().port();
            }

            /// Counts the packets received so far and not processed yet
            [[nodiscard]] size_t pendingPackets()
            {
                return _messagesIn.count();
            }

            vector<NetworkPacket> _injected;
            /// Whoever sent the last processed packet
            Connection_ptr _lastClient;

        protected:
            void receiveMessage( Connection_ptr client, NetworkPacket& msg ) override
            {
                _lastClient = client;
                if ( _injected.empty() )
                {
                    Server::receiveMessage( client, msg );
                    return;
                }
                for ( const NetworkPacket& packet : _injected )
                {
                    client->send( packet );
                }
                _injected.clear();
            }
        };

        class FileClient final : public Client
        {
        public:
            /// Counts the packets received so far, processed or not
            [[nodiscard]] size_t pendingPackets()
            {
                return _messagesIn.count();
            }
        };

        /// Updates both sides on this thread, like the engine does, until the condition holds
        template<typename Condition>
        [[nodiscard]] bool UpdateUntil( Server& server, Client& client, Condition&& condition )
        {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{ 5 };
            while ( !condition() )
            {
                if ( std::chrono::steady_clock::now() > deadline )
                {
                    return false;
                }
                server.update();
                client.update();
                std::this_thread::sleep_for( std::chrono::milliseconds{ 1 } );
            }
            return true;
        }

        /// Talks to a server without the engine's client, so that a test controls every byte
        class RawPeer
        {
        public:
            struct Reply
            {
                OPCodes _opCode = OPCodes::COUNT;
                std::string _body;
            };

            /// Sent with every request, and the server repeats it in front of each reply
            static constexpr U32 REQUEST_ID = 0x44332211u;

            explicit RawPeer( const U16 port )
                : _socket( _context )
            {
                _socket.connect( { boost::asio::ip::address_v4::loopback(), port } );
            }

            ~RawPeer()
            {
                boost::system::error_code ignored;
                _socket.shutdown( boost::asio::ip::tcp::socket::shutdown_send, ignored );
            }

            void send( const NetworkPacket& packet )
            {
                const NetworkPacket::Header header = packet.header();
                boost::asio::write( _socket, boost::asio::buffer( &header, sizeof( header ) ) );
                boost::asio::write( _socket, boost::asio::buffer( packet.body().contents(), packet.body().bufferSize() ) );
            }

            void requestFile( const std::string_view folder, const std::string_view fileName )
            {
                NetworkPacket request{ OPCodes::CMSG_REQUEST_FILE };
                request << REQUEST_ID;
                request << SCENE_ID;
                request << string{ folder };
                request << string{ fileName };
                send( request );
            }

            /// Updates the server until a whole packet is here. COUNT if none arrives in time
            [[nodiscard]] Reply receive( Server& server )
            {
                Reply reply;
                NetworkPacket::Header header;
                if ( waitFor( server, sizeof( header ) ) )
                {
                    boost::asio::read( _socket, boost::asio::buffer( &header, sizeof( header ) ) );
                    reply._opCode = header._opCode;
                    reply._body.resize( header._byteLength );
                    boost::asio::read( _socket, boost::asio::buffer( reply._body ) );
                }
                return reply;
            }

            /// The next file reply without its request number, skipping everything before it. Empty if the number is wrong
            [[nodiscard]] std::string receiveFile( Server& server )
            {
                Reply reply = receive( server );
                while ( reply._opCode != OPCodes::SMSG_SEND_FILE && reply._opCode != OPCodes::COUNT )
                {
                    reply = receive( server );
                }
                U32 requestID = 0u;
                if ( reply._body.size() < sizeof( requestID ) )
                {
                    return {};
                }
                std::memcpy( &requestID, reply._body.data(), sizeof( requestID ) );
                return requestID == REQUEST_ID ? reply._body.substr( sizeof( requestID ) ) : std::string{};
            }

            /// True if the server closes the connection in time
            [[nodiscard]] bool isClosedByServer()
            {
                boost::system::error_code error;
                _socket.non_blocking( true, error );
                std::array<char, 256> buffer;
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{ 5 };
                while ( std::chrono::steady_clock::now() < deadline )
                {
                    const size_t count = _socket.read_some( boost::asio::buffer( buffer ), error );
                    DIVIDE_UNUSED( count );
                    if ( error && error != boost::asio::error::would_block && error != boost::asio::error::try_again )
                    {
                        return true;
                    }
                    std::this_thread::sleep_for( std::chrono::milliseconds{ 1 } );
                }
                return false;
            }

        private:
            [[nodiscard]] bool waitFor( Server& server, const size_t bytes )
            {
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{ 5 };
                while ( _socket.available() < bytes )
                {
                    if ( std::chrono::steady_clock::now() > deadline )
                    {
                        return false;
                    }
                    server.update();
                    std::this_thread::sleep_for( std::chrono::milliseconds{ 1 } );
                }
                return true;
            }

            boost::asio::io_context _context;
            boost::asio::ip::tcp::socket _socket;
        };

        /// One end is a connection under test, the other a plain socket. Runs on the calling thread only
        struct ConnectionPair
        {
            explicit ConnectionPair( const Connection::Owner owner )
                : _peer( _context )
            {
                using boost::asio::ip::tcp;
                tcp::acceptor acceptor( _context, tcp::endpoint( boost::asio::ip::address_v4::loopback(), 0 ) );
                const tcp::endpoint endpoint = acceptor.local_endpoint();
                tcp::socket socket( _context );
                if ( owner == Connection::Owner::SERVER )
                {
                    _peer.connect( endpoint );
                    acceptor.accept( socket );
                    _connection = std::make_shared<Connection>( owner, _context, MOV( socket ), _incoming );
                    _connection->connectToClient();
                }
                else
                {
                    _connection = std::make_shared<Connection>( owner, _context, MOV( socket ), _incoming );
                    _connection->connectToServer( tcp::resolver( _context ).resolve( endpoint.address().to_string(), std::to_string( endpoint.port() ) ) );
                    acceptor.accept( _peer );
                }
            }

            ~ConnectionPair()
            {
                _connection->closeNow();
            }

            /// Sends a header and a body from the peer, then runs until the connection has a packet or closes
            void receive( const OPCodes opCode, const size_t announcedBytes, const std::string_view body )
            {
                const NetworkPacket::Header header{ ._byteLength = announcedBytes, ._opCode = opCode };
                boost::asio::write( _peer, boost::asio::buffer( &header, sizeof( header ) ) );
                boost::asio::async_write( _peer, boost::asio::buffer( body.data(), body.size() ), []( const boost::system::error_code, const size_t ) {} );

                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{ 5 };
                while ( _incoming.empty() && !isClosed() && _context.run_one_until( deadline ) != 0u )
                {
                }
            }

            [[nodiscard]] bool isClosed() const
            {
                return _connection->waitUntilClosed( std::chrono::milliseconds{ 0 } );
            }

            boost::asio::io_context _context;
            boost::asio::ip::tcp::socket _peer;
            OwnedPacketQueue _incoming;
            std::shared_ptr<Connection> _connection;
        };

        /// The address other machines would use for this one, if it has a network
        [[nodiscard]] std::optional<boost::asio::ip::address> NetworkAddress()
        {
            // Connecting a datagram socket only picks an interface. Nothing is sent to this address, which is reserved for documentation
            boost::asio::io_context context;
            boost::asio::ip::udp::socket socket( context );
            boost::system::error_code error;
            socket.open( boost::asio::ip::udp::v4(), error );
            if ( !error )
            {
                socket.connect( { boost::asio::ip::make_address( "192.0.2.1" ), 9u }, error );
            }
            const boost::asio::ip::udp::endpoint endpoint = error ? boost::asio::ip::udp::endpoint{} : socket.local_endpoint( error );
            if ( error || endpoint.address().is_unspecified() || endpoint.address().is_loopback() )
            {
                return std::nullopt;
            }
            return endpoint.address();
        }

        [[nodiscard]] bool CanConnect( const boost::asio::ip::address& address, const U16 port )
        {
            boost::asio::io_context context;
            boost::asio::ip::tcp::socket socket( context );
            bool isConnected = false;
            socket.async_connect( { address, port }, [&isConnected]( const boost::system::error_code error ) { isConnected = !error; } );
            context.run_for( std::chrono::seconds{ 5 } );
            return isConnected;
        }

        /// Waits until packets have reached the server, without processing them
        [[nodiscard]] bool WaitForPackets( FileServer& server, const size_t count )
        {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{ 5 };
            while ( server.pendingPackets() < count && std::chrono::steady_clock::now() < deadline )
            {
                std::this_thread::sleep_for( std::chrono::milliseconds{ 1 } );
            }
            return server.pendingPackets() == count;
        }

        /// Runs the console, which tests otherwise leave stopped, and counts the error lines that reach it
        class ErrorLineCounter
        {
        public:
            ErrorLineCounter()
            {
#if defined(IS_WINDOWS_BUILD)
                constexpr std::string_view nullDevice = "NUL";
#else
                constexpr std::string_view nullDevice = "/dev/null";
#endif
                std::streambuf* const out = std::cout.rdbuf();
                std::streambuf* const err = std::cerr.rdbuf();
                Console::Start( ResourcePath{}, nullDevice, nullDevice, false );
                std::cout.rdbuf( out );
                std::cerr.rdbuf( err );
                Console::ToggleFlag( Console::Flags::PRINT_TO_STD_CONSOLE, false );
                _callback = Console::BindConsoleOutput( [this]( const Console::OutputEntry& entry )
                {
                    if ( entry._type == Console::EntryType::ERR )
                    {
                        _lines.fetch_add( 1u );
                    }
                } );
            }

            ~ErrorLineCounter()
            {
                const bool unbound = Console::UnbindConsoleOutput( _callback );
                DIVIDE_UNUSED( unbound );
                // Puts the default flags back too
                Console::Stop();
            }

            ErrorLineCounter( const ErrorLineCounter& ) = delete;
            ErrorLineCounter& operator=( const ErrorLineCounter& ) = delete;

            [[nodiscard]] U32 count() const
            {
                Console::Flush();
                return _lines.load();
            }

        private:
            size_t _callback = SIZE_MAX;
            std::atomic<U32> _lines{ 0u };
        };

        [[nodiscard]] bool WaitUntilDisconnecting( const Connection& connection )
        {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{ 5 };
            while ( connection.isConnected() && std::chrono::steady_clock::now() < deadline )
            {
                std::this_thread::sleep_for( std::chrono::milliseconds{ 1 } );
            }
            return !connection.isConnected();
        }

        /// The number of a client's first request
        constexpr U32 FIRST_REQUEST_ID = 1u;

        [[nodiscard]] NetworkPacket MakeFilePacket( const std::string_view folder, const std::string_view fileName, const std::string_view contents )
        {
            vector<Byte> data( contents.size() );
            std::memcpy( data.data(), contents.data(), contents.size() );

            NetworkPacket packet{ OPCodes::SMSG_SEND_FILE };
            packet << FIRST_REQUEST_ID;
            packet << true;
            packet << string{ folder };
            packet << string{ fileName };
            packet << data;
            return packet;
        }
    }

    TEST_CASE("Heartbeat reset cancels the previous wait", "[networking_tests]")
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;
        HeartbeatClient client;
        client.resetHeartbeat();
        client.runFor(std::chrono::milliseconds(20));
        client.resetHeartbeat();
        client.runFor(std::chrono::milliseconds(20));
        CHECK(client.generation() == 2u);
        CHECK(client.heartbeatCount() == 0u);
        client.runFor(std::chrono::milliseconds(2100));
        CHECK(client.heartbeatCount() == 1u);
    }

    TEST_CASE("Disconnect does not rearm a cancelled heartbeat", "[networking_tests]")
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;
        HeartbeatClient client;
        client.setDisconnectTimeout(std::chrono::milliseconds(50));
        client.resetHeartbeat();
        client.runFor(std::chrono::milliseconds(20));
        client.start();
        client.disconnect();
        CHECK(client.heartbeatCount() == 0u);
        CHECK(client.generation() == 1u);
    }

    TEST_CASE("Disconnect closes gracefully without resetting the peer", "[networking_tests]")
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;
        HeartbeatClient client;
        client.start();

        // Leave unread data in the client's receive buffer: closing the socket in that state
        // makes the OS reset the connection instead of sending a clean FIN.
        client.peerSend(NetworkPacket{ OPCodes::SMSG_ACCEPT });
        client.send(NetworkPacket{ OPCodes::CMSG_HEARTBEAT });

        std::thread disconnecting([&client]() { client.disconnect(); });

        size_t bytesRead = 0u;
        const boost::system::error_code result = client.peerReadUntilClosed(bytesRead);
        client.closePeer();
        disconnecting.join();

        CHECK(result == boost::asio::error::eof);
        CHECK(bytesRead >= NetworkPacket::HEADER_SIZE);
        CHECK_FALSE(client.isConnected());
    }

    TEST_CASE("Connections distinguish clean EOF from a truncated packet", "[networking_tests]")
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;
        using boost::asio::ip::tcp;

        const ErrorLineCounter errors;

        boost::asio::io_context context;
        tcp::acceptor acceptor(context, tcp::endpoint(boost::asio::ip::address_v4::loopback(), 0));
        tcp::socket peer(context);
        OwnedPacketQueue incoming;
        const auto endpoint = acceptor.local_endpoint();
        bool sentFin = false;
        bool sendPartialHeader = false;
        bool localShutdown = false;
        Connection::Owner owner = Connection::Owner::CLIENT;
        SECTION("EOF between packets")
        {
            sendPartialHeader = false;
        }
        SECTION("EOF during a packet header")
        {
            sendPartialHeader = true;
        }
        SECTION("EOF during a packet header while the client drains")
        {
            sendPartialHeader = true;
            localShutdown = true;
        }
        SECTION("EOF during a packet header on the server")
        {
            sendPartialHeader = true;
            owner = Connection::Owner::SERVER;
        }
        const auto finishPeer = [&]()
        {
            if (sendPartialHeader)
            {
                const char partialHeader = 0;
                boost::asio::write(peer, boost::asio::buffer(&partialHeader, sizeof(partialHeader)));
            }
            boost::system::error_code shutdownError;
            peer.shutdown(tcp::socket::shutdown_send, shutdownError);
            sentFin = !shutdownError;
        };
        char unexpectedData = 0;
        tcp::socket socket(context);
        if (owner == Connection::Owner::SERVER)
        {
            peer.connect(endpoint);
            acceptor.accept(socket);
        }
        const auto connection = std::make_shared<Connection>(owner, context, MOV(socket), incoming);
        if (owner == Connection::Owner::SERVER)
        {
            connection->connectToClient();
            finishPeer();
        }
        else
        {
            acceptor.async_accept(peer, [&](const boost::system::error_code acceptError)
            {
                if (!acceptError)
                {
                    if (localShutdown)
                    {
                        const NetworkPacket packet{ OPCodes::MSG_NOP };
                        const NetworkPacket::Header header = packet.header();
                        boost::asio::write(peer, boost::asio::buffer(&header, sizeof(header)));
                    }
                    else
                    {
                        finishPeer();
                    }
                }
            });
            connection->connectToServer(tcp::resolver(context).resolve(endpoint.address().to_string(), std::to_string(endpoint.port())));
        }
        if (localShutdown)
        {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{ 2 };
            while (incoming.empty() && context.run_one_until(deadline) != 0u)
            {
            }
            REQUIRE_FALSE(incoming.empty());
            connection->disconnect();
            peer.async_read_some(boost::asio::buffer(&unexpectedData, sizeof(unexpectedData)),
                                 [&](const boost::system::error_code ec, const size_t)
            {
                if (ec == boost::asio::error::eof)
                {
                    finishPeer();
                }
            });
        }
        context.run_for(std::chrono::seconds{ 2 });

        REQUIRE(sentFin);
        CHECK(connection->waitUntilClosed(std::chrono::milliseconds{ 0 }));
        CHECK(errors.count() == (sendPartialHeader ? 1u : 0u));
    }

    TEST_CASE("Disconnect from a stalled peer completes after a bounded wait", "[networking_tests]")
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;
        HeartbeatClient client;
        client.setDisconnectTimeout(std::chrono::milliseconds(50));
        client.start();
        client.disconnect();
        CHECK_FALSE(client.isConnected());
        CHECK(client.disconnectTimedOut());
    }

    TEST_CASE("A refused connection does not count as connected", "[networking_tests]")
    {
        struct RefusedClient final : Client
        {
            [[nodiscard]] bool disconnectTimedOut() const
            {
                return _disconnectTimedOut;
            }
        };

        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        U16 closedPort = 0u;
        {
            using boost::asio::ip::tcp;
            boost::asio::io_context context;
            const tcp::acceptor acceptor(context, tcp::endpoint(boost::asio::ip::address_v4::loopback(), 0));
            closedPort = acceptor.local_endpoint().port();
        }

        RefusedClient client;
        REQUIRE(client.connect(LocalHostAddress, closedPort));

        // Windows retries a refused loopback connection for about two seconds
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{ 30 };
        while (client.isConnected() && std::chrono::steady_clock::now() < deadline)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds{ 1 });
        }
        CHECK_FALSE(client.isConnected());

        client.disconnect();
        CHECK_FALSE(client.disconnectTimedOut());
    }

    TEST_CASE("Server shutdown closes accepted connections gracefully", "[networking_tests]")
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        LoopbackServer server;
        server.setShutdownTimeout(std::chrono::milliseconds{ 500 });
        const auto endpoint = server.endpoint();
        REQUIRE(server.start());

        boost::asio::io_context peerContext;
        using boost::asio::ip::tcp;
        tcp::socket peer(peerContext);
        boost::system::error_code connectError;
        peer.connect(endpoint, connectError);
        REQUIRE_FALSE(connectError);
        REQUIRE(server.waitForConnections(1u, std::chrono::milliseconds{ 500 }));

        std::thread stopping([&server]() { server.stop(); });

        peer.non_blocking(true);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{ 5 };
        std::array<char, 256> buffer{};
        size_t bytesRead = 0u;
        boost::system::error_code readError;
        while (std::chrono::steady_clock::now() < deadline)
        {
            const size_t count = peer.read_some(boost::asio::buffer(buffer), readError);
            bytesRead += count;
            if (readError == boost::asio::error::eof)
            {
                break;
            }
            if (readError == boost::asio::error::would_block ||
                readError == boost::asio::error::try_again)
            {
                readError.clear();
                std::this_thread::yield();
                continue;
            }
            if (readError)
            {
                break;
            }
        }

        boost::system::error_code closeError;
        peer.shutdown(tcp::socket::shutdown_both, closeError);
        peer.close(closeError);
        stopping.join();

        CHECK(readError == boost::asio::error::eof);
        CHECK(bytesRead >= NetworkPacket::HEADER_SIZE);
        CHECK_FALSE(server.shutdownTimedOut());
    }

    TEST_CASE("Unresponsive peers share one server shutdown deadline", "[networking_tests]")
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        LoopbackServer server;
        server.setShutdownTimeout(std::chrono::milliseconds{ 250 });
        const auto endpoint = server.endpoint();
        REQUIRE(server.start());

        boost::asio::io_context peerContext;
        constexpr U32 peerCount = 6u;
        std::vector<boost::asio::ip::tcp::socket> peers;
        peers.reserve(peerCount);
        for (U32 i = 0u; i < peerCount; ++i)
        {
            peers.emplace_back(peerContext);
            boost::system::error_code ec;
            peers.back().connect(endpoint, ec);
            REQUIRE_FALSE(ec);
        }
        REQUIRE(server.waitForConnections(peerCount, std::chrono::seconds{ 2 }));

        const auto start = std::chrono::steady_clock::now();
        server.stop();

        CHECK(server.shutdownTimedOut());
        CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds{ 1 });
    }

    TEST_CASE("A server removes a client that left at its next update", "[networking_tests]")
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        LoopbackServer server;
        server.setShutdownTimeout(std::chrono::milliseconds{ 500 });
        const auto endpoint = server.endpoint();
        REQUIRE(server.start());

        using boost::asio::ip::tcp;
        boost::asio::io_context peerContext;
        tcp::socket stayingPeer(peerContext);
        tcp::socket leavingPeer(peerContext);
        boost::system::error_code error;
        stayingPeer.connect(endpoint, error);
        REQUIRE_FALSE(error);
        REQUIRE(server.updateUntilConnections(1u));
        const Connection_ptr staying = server.connections().front();
        leavingPeer.connect(endpoint, error);
        REQUIRE_FALSE(error);
        REQUIRE(server.updateUntilConnections(2u));
        const Connection_ptr leaving = server.connections().back();

        const NetworkPacket::Header lastPacket{ ._byteLength = 0u, ._opCode = OPCodes::MSG_NOP };
        boost::asio::write(leavingPeer, boost::asio::buffer(&lastPacket, sizeof(lastPacket)), error);
        REQUIRE_FALSE(error);
        // A FIN with the receive side left open: closing a socket that still holds the unread accept packet would send a reset
        leavingPeer.shutdown(tcp::socket::shutdown_send, error);
        REQUIRE_FALSE(error);
        REQUIRE(leaving->waitUntilClosed(std::chrono::seconds{ 2 }));

        // Messages skip it, and only the update that handles its last packet removes it
        server.messageClient(leaving, NetworkPacket{ OPCodes::MSG_NOP });
        server.messageAllClients(NetworkPacket{ OPCodes::MSG_NOP });
        server.update(0u);
        CHECK(server.connections().size() == 2u);
        CHECK(server._disconnected.empty());

        server.update();
        server.update();
        REQUIRE(server.connections().size() == 1u);
        CHECK(server.connections().front() == staying);
        CHECK(staying->isConnected());
        CHECK(server._disconnected == vector<Connection_ptr>{ leaving });

        stayingPeer.shutdown(tcp::socket::shutdown_send, error);
        server.stop();
        CHECK_FALSE(server.shutdownTimedOut());
    }

    TEST_CASE("Clients can join and leave while the server broadcasts", "[networking_tests]")
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        LoopbackServer server;
        const auto endpoint = server.endpoint();
        REQUIRE(server.start());
        RawPeer staying(endpoint.port());
        REQUIRE(server.updateUntilConnections(1u));

        constexpr U32 visitorThreads = 4u;
        constexpr U32 visitsPerThread = 100u;
        std::atomic<U32> threadsLeft{ visitorThreads };
        vector<std::thread> visitors;
        for (U32 i = 0u; i < visitorThreads; ++i)
        {
            visitors.emplace_back([&threadsLeft, endpoint]()
            {
                for (U32 visit = 0u; visit < visitsPerThread; ++visit)
                {
                    boost::asio::io_context context;
                    boost::asio::ip::tcp::socket visitor(context);
                    boost::system::error_code ignored;
                    visitor.connect(endpoint, ignored);
                }
                threadsLeft.fetch_sub(1u);
            });
        }

        // Limited, because the staying client reads all of them below
        constexpr U32 maxBroadcasts = 5000u;
        U32 broadcasts = 0u;
        while (threadsLeft.load() > 0u)
        {
            if (broadcasts < maxBroadcasts)
            {
                server.messageAllClients(NetworkPacket{ OPCodes::MSG_NOP });
                ++broadcasts;
            }
            server.update();
        }
        for (std::thread& visitor : visitors)
        {
            visitor.join();
        }

        // Every accepted visitor leaves the list once, and only the visitors do
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{ 5 };
        U32 quietUpdates = 0u;
        while (quietUpdates < 50u && std::chrono::steady_clock::now() < deadline)
        {
            // The operating system may still hand over a visitor that connected last
            server.update();
            quietUpdates = server._disconnected.size() + 1u == server.acceptedCount() ? quietUpdates + 1u : 0u;
            std::this_thread::sleep_for(std::chrono::milliseconds{ 1 });
        }
        CHECK(server.acceptedCount() > visitorThreads);
        CHECK(server._disconnected.size() + 1u == server.acceptedCount());
        CHECK(server.connections().size() == 1u);

        // The accept packet, then every broadcast
        CHECK(staying.receive(server)._opCode == OPCodes::SMSG_ACCEPT);
        U32 received = 0u;
        while (received < broadcasts && staying.receive(server)._opCode == OPCodes::MSG_NOP)
        {
            ++received;
        }
        CHECK(received == broadcasts);
    }

    TEST_CASE("Clients that come and go do not pile up while nothing updates the server", "[networking_tests]")
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        LoopbackServer server;
        const U16 port = server.endpoint().port();
        REQUIRE(server.start());

        constexpr U32 limit = to_U32(Config::Networking::MAX_SERVER_CONNECTIONS);
        for (U32 i = 0u; i < limit; ++i)
        {
            const RawPeer visitor(port);
            REQUIRE(server.waitForConnections(i + 1u, std::chrono::seconds{ 5 }));
        }
        CHECK(RawPeer(port).isClosedByServer());
        CHECK(server.acceptedCount() == limit);

        REQUIRE(server.updateUntilConnections(0u));
        CHECK(server._disconnected.size() == limit);
        const RawPeer visitor(port);
        CHECK(server.waitForConnections(limit + 1u, std::chrono::seconds{ 5 }));
    }

    TEST_CASE("A client closed for sending too many packets leaves the server's list", "[networking_tests]")
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        LoopbackServer server;
        REQUIRE(server.start());
        RawPeer peer(server.endpoint().port());
        REQUIRE(server.updateUntilConnections(1u));
        const Connection_ptr connection = server.connections().front();

        for (U32 i = 0u; i <= Config::Networking::MAX_WAITING_PACKETS; ++i)
        {
            peer.send(NetworkPacket{ OPCodes::MSG_NOP });
        }
        REQUIRE(connection->waitUntilClosed(std::chrono::seconds{ 5 }));

        server.update();
        server.update();
        CHECK(server.connections().empty());
        CHECK(server._disconnected == vector<Connection_ptr>{ connection });
    }

    TEST_CASE("Shutdown closes a connection that no update has seen", "[networking_tests]")
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        LoopbackServer server;
        server.setShutdownTimeout(std::chrono::milliseconds{ 250 });
        REQUIRE(server.start());
        RawPeer peer(server.endpoint().port());
        REQUIRE(server.waitForConnections(1u, std::chrono::seconds{ 5 }));
        REQUIRE(server.connections().empty());
        server.stop();
        CHECK(server.connections().empty());
        CHECK(peer.isClosedByServer());
    }

    TEST_CASE("Shutdown also closes a connection that was already closing", "[networking_tests]")
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        LoopbackServer server;
        server.setShutdownTimeout(std::chrono::milliseconds{ 250 });
        const U16 port = server.endpoint().port();
        REQUIRE(server.start());
        const RawPeer stalled(port);
        REQUIRE(server.updateUntilConnections(1u));
        const Connection_ptr closing = server.connections().front();
        closing->disconnect();
        REQUIRE(WaitUntilDisconnecting(*closing));

        // Accepting another client tidies up the server's connections
        const RawPeer other(port);
        REQUIRE(server.waitForConnections(2u, std::chrono::seconds{ 5 }));
        REQUIRE(server.updateUntilConnections(2u));
        server.stop();
        CHECK(closing->waitUntilClosed(std::chrono::milliseconds{ 0 }));
    }

    TEST_CASE("A client that the server disconnects stays until its last packet", "[networking_tests]")
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        LoopbackServer server;
        REQUIRE(server.start());
        using boost::asio::ip::tcp;
        boost::asio::io_context peerContext;
        tcp::socket peer(peerContext);
        boost::system::error_code error;
        peer.connect(server.endpoint(), error);
        REQUIRE_FALSE(error);
        REQUIRE(server.updateUntilConnections(1u));
        const Connection_ptr connection = server.connections().front();
        connection->disconnect();
        REQUIRE(WaitUntilDisconnecting(*connection));

        server.update();
        CHECK(server.connections().size() == 1u);
        CHECK(server._disconnected.empty());

        const NetworkPacket::Header lastPacket{ ._byteLength = 0u, ._opCode = OPCodes::MSG_NOP };
        boost::asio::write(peer, boost::asio::buffer(&lastPacket, sizeof(lastPacket)), error);
        REQUIRE_FALSE(error);
        peer.shutdown(tcp::socket::shutdown_send, error);
        REQUIRE_FALSE(error);
        REQUIRE(connection->waitUntilClosed(std::chrono::seconds{ 5 }));
        server.update(0u);
        CHECK(server._disconnected.empty());
        server.update();
        CHECK(server.connections().empty());
        CHECK(server._disconnected == vector<Connection_ptr>{ connection });
    }

    TEST_CASE("A peer that never finishes a disconnect loses its place", "[networking_tests]")
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        LoopbackServer server;
        REQUIRE(server.start());
        const RawPeer stalled(server.endpoint().port());
        REQUIRE(server.updateUntilConnections(1u));
        const Connection_ptr connection = server.connections().front();
        connection->closeTimeout(std::chrono::milliseconds{ 50 });
        connection->disconnect();
        REQUIRE(connection->waitUntilClosed(std::chrono::seconds{ 5 }));
        server.update();
        CHECK(server.connections().empty());
        CHECK(server._disconnected == vector<Connection_ptr>{ connection });
    }

    TEST_CASE("Heartbeat startup belongs to each client", "[networking_tests]")
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;
        HeartbeatClient first;
        HeartbeatClient second;
        first.update();
        second.update();
        first.runFor(std::chrono::milliseconds(20));
        second.runFor(std::chrono::milliseconds(20));
        CHECK(first.heartbeatCount() == 1u);
        CHECK(second.heartbeatCount() == 1u);
    }

    TEST_CASE("Periodic ping resets the heartbeat counter", "[networking_tests]")
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;
        HeartbeatClient client;
        for (int heartbeat = 0; heartbeat < 4; ++heartbeat)
        {
            client.sendHeartbeat();
        }
        SECTION("Receive after advancing the context")
        {
            client.runFor(std::chrono::milliseconds(20));
        }
        SECTION("Receive while sends are still queued")
        {
        }
        const auto codes = client.receivedOpcodes(4u);
        CHECK(client.heartbeatCount() == 0u);
        CHECK(client.generation() == 4u);
        REQUIRE(codes.size() == 4u);
        CHECK(codes[0] == OPCodes::CMSG_HEARTBEAT);
        CHECK(codes[1] == OPCodes::CMSG_HEARTBEAT);
        CHECK(codes[2] == OPCodes::CMSG_HEARTBEAT);
        CHECK(codes.back() == OPCodes::CMSG_PING);
    }

    TEST_CASE( "Waiting on a queue never misses an item that arrives meanwhile", "[networking_tests]" )
    {
        constexpr I32 ROUNDS = 20'000;
        constexpr I32 MAX_DELAY = 256;
        constexpr I32 STOP = -1;
        constexpr std::chrono::seconds TIMEOUT{ 10 };

        tsqueue<I32> queue;
        std::atomic_int waits = 0;
        std::thread receiver( [&queue, &waits]()
        {
            do
            {
                waits.fetch_add( 1, std::memory_order_release );
                queue.wait();
            }
            while ( queue.pop_front() != STOP );
        } );

        I32 round = 0;
        for ( ; round < ROUNDS; ++round )
        {
            // The receiver only announces its next wait after it handled the last item
            const auto deadline = std::chrono::steady_clock::now() + TIMEOUT;
            while ( waits.load( std::memory_order_acquire ) == round && std::chrono::steady_clock::now() < deadline )
            {
                std::this_thread::yield();
            }
            if ( waits.load( std::memory_order_acquire ) == round )
            {
                break;
            }

            // Different delays place the item before, during and after the moment the receiver falls asleep
            for ( I32 delay = round % MAX_DELAY; delay > 0; --delay )
            {
                // The atomic read keeps the compiler from removing the loop
                const I32 unused = waits.load( std::memory_order_relaxed );
                DIVIDE_UNUSED( unused );
            }
            queue.push_back( round );
        }

        // Also wakes a receiver that missed its item, so a failure does not hang the join
        queue.push_back( STOP );
        receiver.join();
        CHECK( round == ROUNDS );
    }

    TEST_CASE( "A client receives the files it asks for and nothing else", "[networking_tests][file_transfer]" )
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        const TemporaryDirectory directory( "divide-transfer-loopback" );
        const ResourcePath serverScene = directory._path / "server";
        const ResourcePath clientScene = directory._path / "client";
        const ResourcePath received    = clientScene / Config::Networking::RECEIVED_FOLDER_NAME;

        // Every byte value, so that text conversion or a terminator would show
        std::string contents( 100'000u, '\0' );
        for ( size_t i = 0u; i < contents.size(); ++i )
        {
            contents[i] = static_cast<char>( i % 256u );
        }
        WriteBinary( serverScene / "props", "tree.dds", contents );
        WriteBinary( serverScene, "last.txt", "last" );
        WriteBinary( serverScene, "script.luau", "script" );
        WriteBinary( clientScene, "own.xml", "own" );

        FileServer server;
        server.sceneFolder( serverScene, SCENE_ID );
        server._injected.push_back( MakeFilePacket( "", "own.xml", "attack" ) );
        server._injected.push_back( MakeFilePacket( "..", "escaped.xml", "attack" ) );
        server._injected.push_back( MakeFilePacket( directory._path.string(), "escaped.xml", "attack" ) );
        server._injected.push_back( MakeFilePacket( "", "program.exe", "attack" ) );
        REQUIRE( server.start() );

        FileClient client;
        client.sceneFolder( clientScene, SCENE_ID );
        CHECK_FALSE( client.requestFile( ResourcePath{ "props" }, "tree.dds" ) );
        REQUIRE( client.connect( LocalHostAddress, server.port() ) );
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{ 5 };
        while ( client.pendingPackets() == 0u && std::chrono::steady_clock::now() < deadline )
        {
            std::this_thread::sleep_for( std::chrono::milliseconds{ 1 } );
        }
        REQUIRE( client.pendingPackets() == 1u );

        // The first heartbeat makes the server send its unrequested files. They must arrive before the first request, because the client
        // counts any file packet as the answer to one
        const size_t unrequested = server._injected.size();
        client.update();
        while ( client.pendingPackets() < unrequested && std::chrono::steady_clock::now() < deadline )
        {
            server.update();
            std::this_thread::sleep_for( std::chrono::milliseconds{ 1 } );
        }
        REQUIRE( client.pendingPackets() == unrequested );
        client.update();

        CHECK_FALSE( client.requestFile( ResourcePath{ ".." }, "server.xml" ) );
        CHECK_FALSE( client.requestFile( ResourcePath{}, "script.luau" ) );
        REQUIRE( client.requestFile( ResourcePath{ "props" }, "tree.dds" ) );
        CHECK_FALSE( client.requestFile( ResourcePath{ "props" }, "tree.dds" ) );
        REQUIRE( UpdateUntil( server, client, [&]() { return fileExists( received / "props", "tree.dds" ); } ) );
        CHECK( ReadBinary( received / "props", "tree.dds" ) == contents );

        // The server refuses a missing file, which ends that request. Packets arrive in order, so by the time the
        // last file is here, everything before it was processed
        REQUIRE( client.requestFile( ResourcePath{}, "missing.xml" ) );
        REQUIRE( client.requestFile( ResourcePath{}, "last.txt" ) );
        REQUIRE( UpdateUntil( server, client, [&]() { return fileExists( received, "last.txt" ); } ) );
        CHECK( ReadBinary( received, "last.txt" ) == "last" );
        CHECK( client.requestFile( ResourcePath{}, "missing.xml" ) );

        vector<DirectoryEntry> entries;
        REQUIRE( listDirectory( received, true, entries ) == FileError::NONE );
        CHECK( entries.size() == 3u );
        CHECK( ReadBinary( clientScene, "own.xml" ) == "own" );
        CHECK_FALSE( entryExists( directory._path / "escaped.xml" ) );
        CHECK_FALSE( entryExists( clientScene / "escaped.xml" ) );

        client.disconnect();
        server.stop();
    }

    TEST_CASE( "A client refuses a file reply that lies about its size", "[networking_tests][file_transfer]" )
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        const TemporaryDirectory directory( "divide-transfer-size" );
        const ResourcePath received = directory._path / "client" / Config::Networking::RECEIVED_FOLDER_NAME;
        WriteBinary( directory._path / "server", "file.txt", "file" );

        // Reserving what the largest size asks for would take 4 GB
        const U32 claimedBytes = GENERATE( 0u, 3u, 5u, std::numeric_limits<U32>::max() );
        CAPTURE( claimedBytes );
        NetworkPacket forged{ OPCodes::SMSG_SEND_FILE };
        forged << FIRST_REQUEST_ID;
        forged << true;
        forged << string{};
        forged << string{ "file.txt" };
        forged << claimedBytes;
        forged << U32{ 0x64636261u };

        FileServer server;
        server.sceneFolder( directory._path / "server", SCENE_ID );
        server._injected.push_back( forged );
        REQUIRE( server.start() );

        FileClient client;
        client.sceneFolder( directory._path / "client", SCENE_ID );
        REQUIRE( client.connect( LocalHostAddress, server.port() ) );
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{ 5 };
        while ( client.pendingPackets() == 0u && std::chrono::steady_clock::now() < deadline )
        {
            std::this_thread::sleep_for( std::chrono::milliseconds{ 1 } );
        }
        REQUIRE( client.requestFile( ResourcePath{}, "file.txt" ) );
        // The forged reply ends the request, which allows the next one
        REQUIRE( UpdateUntil( server, client, [&]() { return client.requestFile( ResourcePath{}, "file.txt" ); } ) );
        CHECK_FALSE( entryExists( received ) );
        REQUIRE( UpdateUntil( server, client, [&]() { return fileExists( received, "file.txt" ); } ) );
        CHECK( ReadBinary( received, "file.txt" ) == "file" );

        client.disconnect();
        server.stop();
    }

    TEST_CASE( "A waiting file request never gets the same name from the next scene", "[networking_tests][file_transfer]" )
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        const TemporaryDirectory directory( "divide-transfer-scenes" );
        WriteBinary( directory._path / "old", "file.txt", "old" );
        WriteBinary( directory._path / "new", "file.txt", "new" );
        FileServer server;
        server.sceneFolder( directory._path / "old", SCENE_ID );
        REQUIRE( server.start() );

        RawPeer peer( server.port() );
        peer.requestFile( "", "file.txt" );
        peer.requestFile( "", "file.txt" );
        REQUIRE( WaitForPackets( server, 2u ) );
        server.update();
        server.sceneFolder( directory._path / "new", SCENE_ID );

        CHECK( peer.receiveFile( server ).ends_with( "old" ) );
        const std::string refused = peer.receiveFile( server );
        CHECK( refused == std::string_view{ "\0\0file.txt\0", 11u } );
        peer.requestFile( "", "file.txt" );
        CHECK( peer.receiveFile( server ).ends_with( "new" ) );
    }

    TEST_CASE( "A server without a scene shares nothing, not even for requests that already wait", "[networking_tests][file_transfer]" )
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        const TemporaryDirectory directory( "divide-transfer-no-scene" );
        WriteBinary( directory._path, "file.txt", "file" );
        FileServer server;
        server.sceneFolder( directory._path, SCENE_ID );
        REQUIRE( server.start() );

        RawPeer peer( server.port() );
        peer.requestFile( "", "file.txt" );
        peer.requestFile( "", "file.txt" );
        REQUIRE( WaitForPackets( server, 2u ) );
        server.update();
        // What a project change does until its first scene is active
        server.sceneFolder( {}, 0u );

        constexpr std::string_view REFUSED{ "\0\0file.txt\0", 11u };
        CHECK( peer.receiveFile( server ).ends_with( "file" ) );
        CHECK( peer.receiveFile( server ) == REFUSED );
        peer.requestFile( "", "file.txt" );
        CHECK( peer.receiveFile( server ) == REFUSED );
    }

    TEST_CASE( "A client in another scene gets no files", "[networking_tests][file_transfer]" )
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        const TemporaryDirectory directory( "divide-transfer-other-scene" );
        const ResourcePath received = directory._path / "client" / Config::Networking::RECEIVED_FOLDER_NAME;
        WriteBinary( directory._path / "server", "file.txt", "file" );
        FileServer server;
        server.sceneFolder( directory._path / "server", SCENE_ID );
        REQUIRE( server.start() );

        FileClient client;
        client.sceneFolder( directory._path / "client", SCENE_ID + 1u );
        REQUIRE( client.connect( LocalHostAddress, server.port() ) );
        REQUIRE( UpdateUntil( server, client, [&]() { return client.requestFile( ResourcePath{}, "file.txt" ); } ) );
        // The refusal ends the request, which allows the next one
        REQUIRE( UpdateUntil( server, client, [&]() { return client.requestFile( ResourcePath{}, "file.txt" ); } ) );
        CHECK_FALSE( entryExists( received ) );

        client.sceneFolder( directory._path / "client", SCENE_ID );
        REQUIRE( UpdateUntil( server, client, [&]() { return client.requestFile( ResourcePath{}, "file.txt" ); } ) );
        REQUIRE( UpdateUntil( server, client, [&]() { return fileExists( received, "file.txt" ); } ) );

        client.disconnect();
        server.stop();
    }

    TEST_CASE( "The server drops a file request that is too short", "[networking_tests][file_transfer]" )
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        const TemporaryDirectory directory( "divide-transfer-short-request" );
        WriteBinary( directory._path, "file.txt", "file" );
        FileServer server;
        server.sceneFolder( directory._path, SCENE_ID );
        REQUIRE( server.start() );

        RawPeer peer( server.port() );
        for ( const size_t bytes : { 1u, 2u, 4u, 11u } )
        {
            NetworkPacket request{ OPCodes::CMSG_REQUEST_FILE };
            for ( size_t i = 0u; i < bytes; ++i )
            {
                request << U8_ZERO;
            }
            peer.send( request );
        }
        // Both numbers are whole, but the file name lacks its terminator
        NetworkPacket cutOff{ OPCodes::CMSG_REQUEST_FILE };
        cutOff << RawPeer::REQUEST_ID;
        cutOff << SCENE_ID;
        cutOff << string{};
        for ( const char c : std::string_view{ "file.txt" } )
        {
            cutOff << c;
        }
        peer.send( cutOff );
        peer.requestFile( "", "file.txt" );
        peer.requestFile( "", "missing.txt" );
        // Replies arrive in order, and only the whole requests get one
        CHECK( peer.receiveFile( server ).ends_with( "file" ) );
        CHECK( peer.receiveFile( server ) == std::string_view{ "\0\0missing.txt\0", 14u } );
    }

    TEST_CASE( "A client drops a file reply that is too short", "[networking_tests][file_transfer]" )
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        const TemporaryDirectory directory( "divide-transfer-short-reply" );
        const ResourcePath received = directory._path / "client" / Config::Networking::RECEIVED_FOLDER_NAME;
        WriteBinary( directory._path / "server", "file.txt", "file" );
        FileServer server;
        server.sceneFolder( directory._path / "server", SCENE_ID );
        for ( const size_t bytes : { 1u, 3u, 4u } )
        {
            NetworkPacket& reply = server._injected.emplace_back( OPCodes::SMSG_SEND_FILE );
            for ( size_t i = 0u; i < bytes; ++i )
            {
                reply << U8_ZERO;
            }
        }
        REQUIRE( server.start() );

        FileClient client;
        client.sceneFolder( directory._path / "client", SCENE_ID );
        REQUIRE( client.connect( LocalHostAddress, server.port() ) );
        REQUIRE( UpdateUntil( server, client, [&]() { return server._injected.empty(); } ) );
        // Packets arrive in order, so the short ones were processed before this file is here
        REQUIRE( client.requestFile( ResourcePath{}, "file.txt" ) );
        REQUIRE( UpdateUntil( server, client, [&]() { return fileExists( received, "file.txt" ); } ) );

        client.disconnect();
        server.stop();
    }

    TEST_CASE( "A file reply with a cut-off name leaves the request open", "[networking_tests][file_transfer]" )
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        const TemporaryDirectory directory( "divide-transfer-cut-off-reply" );
        const ResourcePath received = directory._path / "client" / Config::Networking::RECEIVED_FOLDER_NAME;
        NetworkPacket cutOff{ OPCodes::SMSG_SEND_FILE };
        cutOff << FIRST_REQUEST_ID;
        cutOff << false;
        cutOff << string{};
        for ( const char c : std::string_view{ "file.txt" } )
        {
            cutOff << c;
        }
        FileServer server;
        server._injected.push_back( cutOff );
        server._injected.push_back( MakeFilePacket( "", "file.txt", "whole" ) );
        REQUIRE( createDirectory( directory._path / "client" ) == FileError::NONE );
        REQUIRE( server.start() );

        FileClient client;
        client.sceneFolder( directory._path / "client", SCENE_ID );
        REQUIRE( client.connect( LocalHostAddress, server.port() ) );
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{ 5 };
        while ( client.pendingPackets() == 0u && std::chrono::steady_clock::now() < deadline )
        {
            std::this_thread::sleep_for( std::chrono::milliseconds{ 1 } );
        }
        REQUIRE( client.requestFile( ResourcePath{}, "file.txt" ) );
        REQUIRE( UpdateUntil( server, client, [&]() { return fileExists( received, "file.txt" ); } ) );
        CHECK( ReadBinary( received, "file.txt" ) == "whole" );

        client.disconnect();
        server.stop();
    }

    TEST_CASE( "A dead connection keeps no unsent files", "[networking_tests][file_transfer]" )
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        const TemporaryDirectory directory( "divide-transfer-dead" );
        WriteBinary( directory._path, "large.txt", std::string( Config::Networking::MAX_FILE_BYTES, 'x' ) );
        FileServer server;
        server.sceneFolder( directory._path, SCENE_ID );
        REQUIRE( server.start() );

        const auto dropsFiles = []( const Connection& connection )
        {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{ 5 };
            while ( connection.hasUnsentFile() && std::chrono::steady_clock::now() < deadline )
            {
                std::this_thread::sleep_for( std::chrono::milliseconds{ 1 } );
            }
            return !connection.hasUnsentFile();
        };

        {
            // Far more than the sockets buffer, so the write is still pending when this peer leaves
            RawPeer peer( server.port() );
            peer.requestFile( "", "large.txt" );
            REQUIRE( WaitForPackets( server, 1u ) );
            server.update();
            REQUIRE( server._lastClient->hasUnsentFile() );
        }
        CHECK( dropsFiles( *server._lastClient ) );
        CHECK_FALSE( server._lastClient->isConnected() );

        server._lastClient->send( MakeFilePacket( "", "late.txt", "late" ) );
        CHECK( dropsFiles( *server._lastClient ) );
    }

    TEST_CASE( "A slow client keeps one file in the server's memory and holds up nobody else", "[networking_tests][file_transfer]" )
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        const TemporaryDirectory directory( "divide-transfer-slow" );
        WriteBinary( directory._path, "large.txt", std::string( Config::Networking::MAX_FILE_BYTES, 'x' ) );
        WriteBinary( directory._path, "second.txt", "second" );
        WriteBinary( directory._path, "other.txt", "other" );
        FileServer server;
        server.sceneFolder( directory._path, SCENE_ID );
        REQUIRE( server.start() );

        // Far more than the sockets buffer, so it stays unsent until this peer reads
        RawPeer slow( server.port() );
        slow.requestFile( "", "large.txt" );
        slow.requestFile( "", "second.txt" );
        REQUIRE( WaitForPackets( server, 2u ) );
        server.update();
        server.update();

        RawPeer other( server.port() );
        other.requestFile( "", "other.txt" );
        CHECK( other.receiveFile( server ).ends_with( "other" ) );

        // The server had many updates by now. Had it read the second file already, removing it would change nothing
        REQUIRE( deleteFile( directory._path, "second.txt" ) == FileError::NONE );
        CHECK( slow.receiveFile( server ).size() > Config::Networking::MAX_FILE_BYTES );
        const std::string refused = slow.receiveFile( server );
        REQUIRE_FALSE( refused.empty() );
        CHECK( refused.front() == '\0' );
    }

    TEST_CASE( "The server refuses paths outside its scene folder over the network", "[networking_tests][file_transfer]" )
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        const TemporaryDirectory directory( "divide-transfer-refusal" );
        WriteBinary( directory._path / "scene", "scene.xml", "scene" );
        WriteBinary( directory._path, "secret.xml", "secret" );

        FileServer server;
        server.sceneFolder( directory._path / "scene", SCENE_ID );
        REQUIRE( server.start() );

        RawPeer peer( server.port() );
        const auto exchange = [&]( const std::string_view folder, const std::string_view fileName )
        {
            peer.requestFile( folder, fileName );
            return peer.receiveFile( server );
        };

        const std::string refused = exchange( "..", "secret.xml" );
        REQUIRE_FALSE( refused.empty() );
        CHECK( refused.front() == '\0' );
        // The refusal flag and the two names, and no file data
        CHECK( refused == std::string_view{ "\0..\0secret.xml\0", 15u } );

        const std::string absolute = exchange( directory._path.string(), "secret.xml" );
        REQUIRE_FALSE( absolute.empty() );
        CHECK( absolute.front() == '\0' );

        const std::string served = exchange( "", "scene.xml" );
        REQUIRE_FALSE( served.empty() );
        CHECK( served.front() == '\1' );
        CHECK( served.ends_with( "scene" ) );
    }

    TEST_CASE( "The server answers one file request per update and takes clients in turns", "[networking_tests][file_transfer]" )
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        const TemporaryDirectory directory( "divide-transfer-turns" );
        for ( const std::string_view fileName : { "1.txt", "2.txt", "3.txt" } )
        {
            WriteBinary( directory._path, fileName, fileName );
        }
        FileServer server;
        server.sceneFolder( directory._path, SCENE_ID );
        REQUIRE( server.start() );

        RawPeer first( server.port() );
        for ( const std::string_view fileName : { "1.txt", "2.txt", "3.txt" } )
        {
            first.requestFile( "", fileName );
        }
        REQUIRE( WaitForPackets( server, 3u ) );
        server.update();

        // The reply to this ping would come after all three files if one update had sent them all
        NetworkPacket ping{ OPCodes::CMSG_PING };
        ping << D64{ 1. };
        first.send( ping );
        RawPeer second( server.port() );
        second.requestFile( "", "1.txt" );
        REQUIRE( WaitForPackets( server, 2u ) );
        server.update();
        server.update();

        // Two of the three updates served the first client, although it asked for everything before the second one connected
        CHECK( second.receiveFile( server ).ends_with( "1.txt" ) );

        vector<OPCodes> replies;
        for ( U32 i = 0u; i < 5u; ++i )
        {
            replies.push_back( first.receive( server )._opCode );
        }
        CHECK( replies == vector<OPCodes>{ OPCodes::SMSG_ACCEPT, OPCodes::SMSG_SEND_FILE, OPCodes::SMSG_PONG, OPCodes::SMSG_SEND_FILE, OPCodes::SMSG_SEND_FILE } );
    }

    TEST_CASE( "The server keeps a limited number of file requests per client", "[networking_tests][file_transfer]" )
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        const TemporaryDirectory directory( "divide-transfer-queue" );
        WriteBinary( directory._path, "queued.txt", "queued" );
        WriteBinary( directory._path, "refused.txt", "refused" );
        FileServer server;
        server.sceneFolder( directory._path, SCENE_ID );
        REQUIRE( server.start() );

        constexpr size_t queued = Config::Networking::MAX_OPEN_FILE_REQUESTS;
        RawPeer peer( server.port() );
        for ( size_t i = 0u; i < queued; ++i )
        {
            peer.requestFile( "", "queued.txt" );
        }
        peer.requestFile( "", "refused.txt" );
        REQUIRE( WaitForPackets( server, queued + 1u ) );

        const std::string refused = peer.receiveFile( server );
        CHECK( refused == std::string_view{ "\0\0refused.txt\0", 14u } );
        for ( size_t i = 0u; i < queued; ++i )
        {
            REQUIRE( peer.receiveFile( server ).ends_with( "queued" ) );
        }
    }

    TEST_CASE( "Reconnecting does not reset how much a server sends to an address", "[networking_tests][file_transfer]" )
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        const TemporaryDirectory directory( "divide-transfer-reconnect" );
        WriteBinary( directory._path, "large.txt", std::string( Config::Networking::MAX_FILE_BYTES, 'x' ) );
        WriteBinary( directory._path, "small.txt", "x" );
        FileServer server;
        server.sceneFolder( directory._path, SCENE_ID );
        REQUIRE( server.start() );

        constexpr size_t fileCount = to_size( Config::Networking::MAX_SESSION_FILE_BYTES / Config::Networking::MAX_FILE_BYTES );
        for ( size_t i = 0u; i < fileCount; ++i )
        {
            RawPeer peer( server.port() );
            peer.requestFile( "", "large.txt" );
            REQUIRE( peer.receiveFile( server ).size() > Config::Networking::MAX_FILE_BYTES );
        }

        RawPeer peer( server.port() );
        peer.requestFile( "", "small.txt" );
        const std::string refused = peer.receiveFile( server );
        REQUIRE_FALSE( refused.empty() );
        CHECK( refused.front() == '\0' );
    }

    TEST_CASE( "A full server refuses connections until one closes", "[networking_tests]" )
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        LoopbackServer server;
        const U16 port = server.endpoint().port();
        REQUIRE( server.start() );

        constexpr U32 limit = to_U32( Config::Networking::MAX_SERVER_CONNECTIONS );
        vector<std::unique_ptr<RawPeer>> peers;
        for ( U32 i = 0u; i < limit; ++i )
        {
            peers.push_back( std::make_unique<RawPeer>( port ) );
        }
        REQUIRE( server.waitForConnections( limit, std::chrono::seconds{ 5 } ) );
        CHECK( RawPeer( port ).isClosedByServer() );
        CHECK_FALSE( server.waitForConnections( limit + 1u, std::chrono::milliseconds{ 20 } ) );

        REQUIRE( server.updateUntilConnections( limit ) );
        peers.pop_back();
        REQUIRE( server.updateUntilConnections( limit - 1u ) );
        const RawPeer replacement( port );
        CHECK( server.waitForConnections( limit + 1u, std::chrono::seconds{ 5 } ) );
    }

    TEST_CASE( "A connection closes on a packet header it cannot trust", "[networking_tests][packet_limits]" )
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        // The rest of the game range stays unregistered
        constexpr U16 gamePacket = Config::Networking::FIRST_GAME_OPCODE + 1u;
        REQUIRE( RegisterGamePacket( gamePacket, PacketSender::CLIENT, 8u ) );

        struct Case
        {
            Connection::Owner _receiver;
            U16 _opCode;
            size_t _bodyBytes;
            U32 _expectedFiles;
            bool _isAccepted;
        };

        constexpr size_t maxBody = Config::Networking::MAX_PACKET_BODY_BYTES;
        constexpr size_t maxFile = Config::Networking::MAX_FILE_PACKET_BODY_BYTES;
        constexpr auto server    = Connection::Owner::SERVER;
        constexpr auto client    = Connection::Owner::CLIENT;
        const auto [receiver, opCode, bodyBytes, expectedFiles, isAccepted] = GENERATE_COPY( values<Case>( {
            { server, to_base( OPCodes::MSG_NOP ), maxBody, 0u, true },
            { client, to_base( OPCodes::MSG_NOP ), maxBody, 0u, true },
            { client, to_base( OPCodes::SMSG_SEND_FILE ), maxFile, 1u, true },
            { client, to_base( OPCodes::SMSG_SEND_FILE ), maxBody, 0u, true },
            { server, gamePacket, 8u, 0u, true },
            { server, to_base( OPCodes::MSG_NOP ), maxBody + 1u, 0u, false },
            { client, to_base( OPCodes::MSG_NOP ), maxBody + 1u, 1u, false },
            { client, to_base( OPCodes::MSG_NOP ), SIZE_MAX, 0u, false },
            { client, to_base( OPCodes::SMSG_SEND_FILE ), maxFile + 1u, 1u, false },
            { client, to_base( OPCodes::SMSG_SEND_FILE ), maxBody + 1u, 0u, false },
            { server, to_base( OPCodes::SMSG_SEND_FILE ), 0u, 0u, false },
            { server, to_base( OPCodes::SMSG_ACCEPT ), 0u, 0u, false },
            { client, to_base( OPCodes::CMSG_PING ), 8u, 0u, false },
            { server, gamePacket, 9u, 0u, false },
            { client, gamePacket, 8u, 0u, false },
            { server, U16{ gamePacket + 1u }, 0u, 0u, false },
            { server, to_base( OPCodes::COUNT ), 0u, 0u, false },
            { client, to_base( OPCodes::COUNT ), 0u, 0u, false },
            { client, U16_MAX, 0u, 0u, false } } ) );
        CAPTURE( to_base( receiver ), opCode, bodyBytes, expectedFiles );

        ConnectionPair pair( receiver );
        for ( U32 i = 0u; i < expectedFiles; ++i )
        {
            pair._connection->expectFile();
        }
        const std::string body( isAccepted ? bodyBytes : 0u, 'x' );
        pair.receive( static_cast<OPCodes>( opCode ), bodyBytes, body );

        CHECK( pair._incoming.empty() != isAccepted );
        CHECK( pair.isClosed() != isAccepted );
        CHECK( pair._connection->isConnected() == isAccepted );
        if ( isAccepted && !pair._incoming.empty() )
        {
            CHECK( pair._incoming.pop_front()._msg.body().bufferSize() == bodyBytes );
        }
    }

    TEST_CASE( "Each file request lets one large packet in", "[networking_tests][packet_limits]" )
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        constexpr size_t largeBody = Config::Networking::MAX_PACKET_BODY_BYTES + 1u;
        const std::string body( largeBody, 'x' );
        ConnectionPair pair( Connection::Owner::CLIENT );
        pair._connection->expectFile();
        pair._connection->expectFile();

        // A refusal answers a request too
        pair.receive( OPCodes::SMSG_SEND_FILE, 1u, "x" );
        REQUIRE_FALSE( pair._incoming.empty() );
        CHECK( pair._incoming.pop_front()._msg.body().bufferSize() == 1u );
        pair.receive( OPCodes::SMSG_SEND_FILE, largeBody, body );
        REQUIRE_FALSE( pair._incoming.empty() );
        CHECK( pair._incoming.pop_front()._msg.body().bufferSize() == largeBody );
        CHECK_FALSE( pair.isClosed() );

        pair.receive( OPCodes::SMSG_SEND_FILE, largeBody, {} );
        CHECK( pair._incoming.empty() );
        CHECK( pair.isClosed() );
    }

    TEST_CASE( "A connection closes when too many of its packets wait", "[networking_tests][packet_limits]" )
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        constexpr U32 limit = Config::Networking::MAX_WAITING_PACKETS;
        for ( const Connection::Owner owner : { Connection::Owner::SERVER, Connection::Owner::CLIENT } )
        {
            CAPTURE( to_base( owner ) );
            ConnectionPair pair( owner );
            const NetworkPacket::Header header{ ._byteLength = 0u, ._opCode = OPCodes::MSG_NOP };
            const vector<NetworkPacket::Header> headers( limit, header );
            const auto runUntil = [&pair]( const auto& condition )
            {
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{ 5 };
                while ( !condition() && pair._context.run_one_until( deadline ) != 0u )
                {
                }
            };
            boost::asio::async_write( pair._peer, boost::asio::buffer( headers.data(), headers.size() * sizeof( header ) ), []( const boost::system::error_code, const size_t ) {} );
            runUntil( [&pair]() { return pair._incoming.count() == limit || pair.isClosed(); } );
            CHECK( pair._incoming.count() == limit );
            CHECK_FALSE( pair.isClosed() );

            // Taking one packet makes room for one
            pair._incoming.pop_front();
            pair._connection->onPacketTaken();
            boost::asio::write( pair._peer, boost::asio::buffer( headers.data(), 2u * sizeof( header ) ) );
            runUntil( [&pair]() { return pair.isClosed(); } );
            CHECK( pair.isClosed() );
            CHECK( pair._incoming.count() == limit );
        }
    }

    TEST_CASE( "Handled packets no longer count as waiting", "[networking_tests][packet_limits]" )
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        const TemporaryDirectory directory( "divide-waiting-packets" );
        FileServer server;
        REQUIRE( server.start() );
        const NetworkPacket packet{ OPCodes::MSG_NOP };
        constexpr size_t perRound = Config::Networking::MAX_WAITING_PACKETS / 2u;

        // More than the limit in total, but never at once
        RawPeer peer( server.port() );
        for ( U32 round = 0u; round < 3u; ++round )
        {
            for ( size_t i = 0u; i < perRound; ++i )
            {
                peer.send( packet );
            }
            REQUIRE( WaitForPackets( server, perRound ) );
            server.update();
        }
        NetworkPacket ping{ OPCodes::CMSG_PING };
        ping << D64{ 1. };
        peer.send( ping );
        CHECK( peer.receive( server )._opCode == OPCodes::SMSG_ACCEPT );
        CHECK( peer.receive( server )._opCode == OPCodes::SMSG_PONG );

        FileClient client;
        client.sceneFolder( directory._path, SCENE_ID );
        REQUIRE( client.connect( LocalHostAddress, server.port() ) );
        REQUIRE( UpdateUntil( server, client, [&]() { return client.isConnected(); } ) );
        for ( U32 round = 0u; round < 3u; ++round )
        {
            server._injected.assign( perRound, packet );
            REQUIRE( client.requestFile( ResourcePath{}, Util::StringFormat( "{}.txt", round ) ) );
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{ 5 };
            while ( client.pendingPackets() < perRound && std::chrono::steady_clock::now() < deadline )
            {
                server.update();
                std::this_thread::sleep_for( std::chrono::milliseconds{ 1 } );
            }
            REQUIRE( client.pendingPackets() >= perRound );
            client.update();
        }
        CHECK( client.isConnected() );
        client.disconnect();
        server.stop();
    }

    TEST_CASE( "Games register their packets once and only in their own range", "[networking_tests][packet_limits]" )
    {
        constexpr U16 first      = Config::Networking::FIRST_GAME_OPCODE;
        constexpr U16 last       = to_U16( first + Config::Networking::MAX_GAME_OPCODES - 1u );
        constexpr size_t maxBody = Config::Networking::MAX_PACKET_BODY_BYTES;

        CHECK_FALSE( RegisterGamePacket( to_base( OPCodes::SMSG_SEND_FILE ), PacketSender::ANY ) );
        CHECK_FALSE( RegisterGamePacket( first - 1u, PacketSender::ANY ) );
        CHECK_FALSE( RegisterGamePacket( last + 1u, PacketSender::ANY ) );
        CHECK_FALSE( RegisterGamePacket( last, PacketSender::ANY, maxBody + 1u ) );
        CHECK_FALSE( MaxPacketBodyBytes( static_cast<OPCodes>( last ), PacketSender::SERVER ).has_value() );

        REQUIRE( RegisterGamePacket( last, PacketSender::SERVER ) );
        CHECK( MaxPacketBodyBytes( static_cast<OPCodes>( last ), PacketSender::SERVER ) == std::optional<size_t>{ maxBody } );
        CHECK_FALSE( MaxPacketBodyBytes( static_cast<OPCodes>( last ), PacketSender::CLIENT ).has_value() );

        // A scene that loads again registers again
        CHECK( RegisterGamePacket( last, PacketSender::SERVER ) );
        CHECK_FALSE( RegisterGamePacket( last, PacketSender::ANY ) );
        CHECK_FALSE( RegisterGamePacket( last, PacketSender::SERVER, 1u ) );
        CHECK( MaxPacketBodyBytes( static_cast<OPCodes>( last ), PacketSender::SERVER ) == std::optional<size_t>{ maxBody } );
    }

    TEST_CASE( "Truncated packets are dropped and later ones still work", "[networking_tests][packet_limits]" )
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        const TemporaryDirectory directory( "divide-truncated-packets" );
        WriteBinary( directory._path, "scene.xml", "scene" );
        FileServer server;
        server.sceneFolder( directory._path, SCENE_ID );
        REQUIRE( server.start() );

        RawPeer peer( server.port() );
        const auto sendRaw = [&peer]( const OPCodes opCode, const std::string_view body )
        {
            NetworkPacket packet{ opCode };
            for ( const char c : body )
            {
                packet << c;
            }
            peer.send( packet );
        };

        // None of these may be answered. The full ping before the empty one checks that a body is not used twice
        sendRaw( OPCodes::CMSG_PING, "1234567" );
        sendRaw( OPCodes::CMSG_REQUEST_FILE, "" );
        sendRaw( OPCodes::CMSG_REQUEST_FILE, "nodes" );
        sendRaw( OPCodes::CMSG_REQUEST_FILE, std::string_view{ "123412345678\0scene.xml", 22u } );
        sendRaw( OPCodes::CMSG_ENTITY_UPDATE, "12345678901" );
        sendRaw( OPCodes::CMSG_HEARTBEAT, "" );
        sendRaw( OPCodes::CMSG_PING, "12345678" );
        sendRaw( OPCodes::CMSG_PING, "" );
        peer.requestFile( "", "scene.xml" );

        vector<OPCodes> replies;
        while ( replies.empty() || ( replies.back() != OPCodes::SMSG_SEND_FILE && replies.back() != OPCodes::COUNT ) )
        {
            replies.push_back( peer.receive( server )._opCode );
        }
        CHECK( replies == vector<OPCodes>{ OPCodes::SMSG_ACCEPT, OPCodes::SMSG_PONG, OPCodes::SMSG_SEND_FILE } );
    }

    TEST_CASE( "A connection logs only its first malformed packet", "[networking_tests][packet_limits]" )
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        const TemporaryDirectory directory( "divide-malformed-packet-log" );
        const ResourcePath received = directory._path / "client" / Config::Networking::RECEIVED_FOLDER_NAME;
        WriteBinary( directory._path / "server", "file.txt", "file" );
        FileServer server;
        server.sceneFolder( directory._path / "server", SCENE_ID );
        REQUIRE( server.start() );
        constexpr U32 rounds = 3u;

        SECTION( "Server" )
        {
            // The folder lacks its terminator, so it takes in the whole file name and leaves none
            NetworkPacket cutOffFolder{ OPCodes::CMSG_REQUEST_FILE };
            cutOffFolder << RawPeer::REQUEST_ID;
            cutOffFolder << SCENE_ID;
            for ( const char c : std::string_view{ "props" } )
            {
                cutOffFolder << c;
            }
            cutOffFolder << string{ "file.txt" };

            const ErrorLineCounter errors;
            for ( U32 connection = 1u; connection <= 2u; ++connection )
            {
                RawPeer peer( server.port() );
                for ( U32 round = 0u; round < rounds; ++round )
                {
                    peer.send( cutOffFolder );
                    for ( const OPCodes opCode : { OPCodes::CMSG_HEARTBEAT, OPCodes::CMSG_PING, OPCodes::CMSG_ENTITY_UPDATE, OPCodes::CMSG_REQUEST_FILE } )
                    {
                        peer.send( NetworkPacket{ opCode } );
                    }
                }
                NetworkPacket ping{ OPCodes::CMSG_PING };
                ping << D64{ 1. };
                peer.send( ping );
                peer.requestFile( "", "file.txt" );

                CHECK( peer.receive( server )._opCode == OPCodes::SMSG_ACCEPT );
                CHECK( peer.receive( server )._opCode == OPCodes::SMSG_PONG );
                CHECK( peer.receiveFile( server ).ends_with( "file" ) );
                CHECK( errors.count() == connection );
            }
        }

        SECTION( "Client" )
        {
            for ( U32 round = 0u; round < rounds; ++round )
            {
                for ( const OPCodes opCode : { OPCodes::SMSG_PONG, OPCodes::SMSG_MSG, OPCodes::SMSG_ENTITY_UPDATE, OPCodes::SMSG_SEND_FILE } )
                {
                    server._injected.emplace_back( opCode );
                }
            }

            const ErrorLineCounter errors;
            FileClient client;
            client.sceneFolder( directory._path / "client", SCENE_ID );
            REQUIRE( client.connect( LocalHostAddress, server.port() ) );
            REQUIRE( UpdateUntil( server, client, [&]() { return server._injected.empty(); } ) );
            // Packets arrive in order, so the malformed ones were processed before this file is here
            REQUIRE( client.requestFile( ResourcePath{}, "file.txt" ) );
            REQUIRE( UpdateUntil( server, client, [&]() { return fileExists( received, "file.txt" ); } ) );
            CHECK( errors.count() == 1u );
            client.disconnect();
        }

        SECTION( "Other buffers log their own failed reads" )
        {
            const ErrorLineCounter errors;
            for ( U32 i = 1u; i <= 2u; ++i )
            {
                ByteBuffer buffer;
                U32 value = 0u;
                buffer >> value;
                buffer >> value;
                CHECK( buffer.readFailed() );
                CHECK( errors.count() == i );
            }
        }
        server.stop();
    }

    TEST_CASE( "A server accepts only local connections unless told otherwise", "[networking_tests][packet_limits]" )
    {
        struct ScopedServer final : Server
        {
            using Server::Server;

            [[nodiscard]] boost::asio::ip::tcp::endpoint endpoint() const
            {
                return _asioAcceptor.local_endpoint();
            }
        };

        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;
        const boost::asio::ip::address loopback = boost::asio::ip::address_v4::loopback();
        CHECK_FALSE( Configuration{}.allowRemoteConnections );

        // The operating system completes connections while the acceptor is open, so neither server has to start
        const ScopedServer local( 0u );
        const ScopedServer remote( 0u, ListenScope::ALL_INTERFACES );
        CHECK( local.endpoint().address().is_loopback() );
        CHECK( remote.endpoint().address().is_unspecified() );
        CHECK( CanConnect( loopback, local.endpoint().port() ) );
        CHECK( CanConnect( loopback, remote.endpoint().port() ) );

        const std::optional<boost::asio::ip::address> address = NetworkAddress();
        if ( !address.has_value() )
        {
            SKIP( "This machine has no network address besides loopback" );
        }
        CHECK_FALSE( CanConnect( *address, local.endpoint().port() ) );
        CHECK( CanConnect( *address, remote.endpoint().port() ) );
    }

    namespace
    {
        class PortServer final : public Server
        {
        public:
            using Server::Server;

            [[nodiscard]] U16 port() const
            {
                return _asioAcceptor.local_endpoint().port();
            }

            /// The server accepts on its own thread, so a client can be connected before the server knows it
            [[nodiscard]] bool acceptsFrom( Client& client )
            {
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{ 5 };
                while ( ( !client.isConnected() || !_hasClient.load() ) && std::chrono::steady_clock::now() < deadline )
                {
                    std::this_thread::sleep_for( std::chrono::milliseconds{ 1 } );
                }
                return client.isConnected() && _hasClient.load();
            }

        protected:
            bool onClientConnect( [[maybe_unused]] Connection_ptr client ) override
            {
                _hasClient = true;
                return true;
            }

        private:
            std::atomic_bool _hasClient{ false };
        };

        /// Lets a server serve and stop, then starts another one on its port. Another program can take the freed port first,
        /// so this tries a few ports.
        template<typename ServeAndStop>
        [[nodiscard]] bool RestartsOnItsPort( const ListenScope firstScope, const ListenScope secondScope, ServeAndStop&& serveAndStop )
        {
            for ( U8 i = 0u; i < 3u; ++i )
            {
                PortServer first( 0u, firstScope );
                const U16 port = first.port();
                REQUIRE( first.start() );
                CHECK( first.startError().empty() );
                serveAndStop( first, port );

                Server restarted( port, secondScope );
                if ( restarted.start() )
                {
                    CHECK( restarted.startError().empty() );
                    return true;
                }
                UNSCOPED_INFO( "Port " << port << ": " << restarted.startError().c_str() );
            }
            return false;
        }
    }

    TEST_CASE( "A server does not start on a port that is taken", "[networking_tests][server_port]" )
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        const ListenScope firstScope = GENERATE( ListenScope::LOOPBACK, ListenScope::ALL_INTERFACES );
        const ListenScope secondScope = GENERATE( ListenScope::LOOPBACK, ListenScope::ALL_INTERFACES );
        CAPTURE( firstScope, secondScope );
#if defined(IS_MACOS_BUILD)
        // With address reuse, macOS lets one program listen on all addresses and another on a single one
        const bool refused = firstScope == secondScope;
#else //IS_MACOS_BUILD
        constexpr bool refused = true;
#endif //IS_MACOS_BUILD

        // The restarted server gets the port back at once, even though a client was connected to it
        CHECK( RestartsOnItsPort( firstScope, secondScope, [&]( PortServer& first, const U16 port )
        {
            if ( refused )
            {
                Server second( port, secondScope );
                CHECK_FALSE( second.start() );
                CHECK_FALSE( second.startError().empty() );
                second.stop();
            }

            // The refused server left the first one alone
            {
                Client client;
                REQUIRE( client.connect( LocalHostAddress, port ) );
                CHECK( first.acceptsFrom( client ) );
            }
            first.stop();
        } ) );
    }

    TEST_CASE( "A server restarts on its port after it closed the connections itself", "[networking_tests][server_port]" )
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        const ListenScope scope = GENERATE( ListenScope::LOOPBACK, ListenScope::ALL_INTERFACES );
        CAPTURE( scope );

        CHECK( RestartsOnItsPort( scope, scope, []( PortServer& server, const U16 port )
        {
            Client client;
            REQUIRE( client.connect( LocalHostAddress, port ) );
            REQUIRE( server.acceptsFrom( client ) );

            // Whoever closes first keeps the connection's port in use for a while. Here that is the server
            server.stop();
        } ) );
    }
}
