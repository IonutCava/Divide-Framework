// Copyright (c) 2026 DIVIDE-Studio
#include "TemporaryDirectory.h"

#include "Networking/Headers/Client.h"
#include "Networking/Headers/Connection.h"
#include "Networking/Headers/Server.h"
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/write.hpp>
#include <array>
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

            struct ConnectionCounts
            {
                size_t _connected = 0u;
                size_t _dropped = 0u;
            };

            [[nodiscard]] std::optional<ConnectionCounts> connectionCounts(const std::chrono::milliseconds timeout)
            {
                return onContextThread<ConnectionCounts>(timeout, [this]()
                {
                    ConnectionCounts counts;
                    for (const Connection_ptr& connection : _deqConnections)
                    {
                        if (connection && connection->isConnected())
                        {
                            ++counts._connected;
                        }
                        else
                        {
                            ++counts._dropped;
                        }
                    }
                    return counts;
                });
            }

            // Returns how many dropped clients were messaged
            [[nodiscard]] std::optional<size_t> messageDroppedClients(const NetworkPacket& packet, const std::chrono::milliseconds timeout)
            {
                return onContextThread<size_t>(timeout, [this, packet]()
                {
                    vector<Connection_ptr> dropped;
                    for (const Connection_ptr& connection : _deqConnections)
                    {
                        if (connection && !connection->isConnected())
                        {
                            dropped.push_back(connection);
                        }
                    }
                    for (const Connection_ptr& connection : dropped)
                    {
                        messageClient(connection, packet);
                    }
                    return dropped.size();
                });
            }

        protected:
            // The context thread owns the connection list, so it is read and changed only there
            template<typename Result, typename Fn>
            [[nodiscard]] std::optional<Result> onContextThread(const std::chrono::milliseconds timeout, Fn fn)
            {
                auto promise = std::make_shared<std::promise<Result>>();
                std::future<Result> result = promise->get_future();
                boost::asio::post(_asioContext, [promise, fn = MOV(fn)]() mutable { promise->set_value(fn()); });
                if (result.wait_for(timeout) != std::future_status::ready)
                {
                    return std::nullopt;
                }
                return result.get();
            }

            bool onClientConnect(Connection_ptr client) override
            {
                _connectionCount.fetch_add(1u, std::memory_order_release);
                client->send(NetworkPacket{ OPCodes::SMSG_ACCEPT });
                return true;
            }

            void onClientDisconnect(Connection_ptr) override
            {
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

        /// Answers file requests like the engine's server. Answers any other packet with the packets of `_injected`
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

            vector<NetworkPacket> _injected;

        protected:
            void receiveMessage( Connection_ptr client, NetworkPacket& msg ) override
            {
                if ( msg.header()._opCode == OPCodes::CMSG_REQUEST_FILE )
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

        [[nodiscard]] NetworkPacket MakeFilePacket( const std::string_view folder, const std::string_view fileName, const std::string_view contents )
        {
            vector<Byte> data( contents.size() );
            std::memcpy( data.data(), contents.data(), contents.size() );

            NetworkPacket packet{ OPCodes::SMSG_SEND_FILE };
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

#if defined(IS_WINDOWS_BUILD)
        constexpr std::string_view nullDevice = "NUL";
#else
        constexpr std::string_view nullDevice = "/dev/null";
#endif
        auto* out = std::cout.rdbuf();
        auto* err = std::cerr.rdbuf();
        Console::Start(ResourcePath{}, nullDevice, nullDevice, false);
        std::cout.rdbuf(out);
        std::cerr.rdbuf(err);
        SCOPE_EXIT { Console::Stop(); };
        const Console::ScopedFlags flags{0u, to_U32(to_base(Console::Flags::PRINT_TO_STD_CONSOLE))};
        size_t errors = 0u;
        size_t callback = Console::BindConsoleOutput([&errors](const Console::OutputEntry& entry)
        {
            if (entry._type == Console::EntryType::ERR)
            {
                ++errors;
            }
        });
        SCOPE_EXIT { (void)Console::UnbindConsoleOutput(callback); };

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
        Console::Flush();
        CHECK(errors == (sendPartialHeader ? 1u : 0u));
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

    TEST_CASE("Messaging a dropped client removes only that client from the server", "[networking_tests]")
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
        leavingPeer.connect(endpoint, error);
        REQUIRE_FALSE(error);
        REQUIRE(server.waitForConnections(2u, std::chrono::seconds{ 2 }));

        // A FIN with the receive side left open: closing a socket that still holds the unread accept packet would send a reset
        leavingPeer.shutdown(tcp::socket::shutdown_send, error);
        REQUIRE_FALSE(error);

        constexpr std::chrono::milliseconds timeout = std::chrono::seconds{ 2 };
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        std::optional<LoopbackServer::ConnectionCounts> counts = server.connectionCounts(timeout);
        while (counts.has_value() && counts->_dropped == 0u && std::chrono::steady_clock::now() < deadline)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds{ 1 });
            counts = server.connectionCounts(timeout);
        }
        REQUIRE(counts.has_value());
        REQUIRE(counts->_connected == 1u);
        REQUIRE(counts->_dropped == 1u);

        const std::optional<size_t> messaged = server.messageDroppedClients(NetworkPacket{ OPCodes::MSG_NOP }, timeout);
        REQUIRE(messaged.has_value());
        CHECK(*messaged == 1u);

        counts = server.connectionCounts(timeout);
        REQUIRE(counts.has_value());
        CHECK(counts->_connected == 1u);
        CHECK(counts->_dropped == 0u);

        stayingPeer.shutdown(tcp::socket::shutdown_send, error);
        server.stop();
        CHECK_FALSE(server.shutdownTimedOut());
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
        WriteBinary( serverScene / "nodes", "tree.dds", contents );
        WriteBinary( serverScene, "last.txt", "last" );
        WriteBinary( serverScene, "script.luau", "script" );
        WriteBinary( clientScene, "own.xml", "own" );

        FileServer server;
        server.sceneFolder( serverScene );
        server._injected.push_back( MakeFilePacket( "", "own.xml", "attack" ) );
        server._injected.push_back( MakeFilePacket( "..", "escaped.xml", "attack" ) );
        server._injected.push_back( MakeFilePacket( directory._path.string(), "escaped.xml", "attack" ) );
        server._injected.push_back( MakeFilePacket( "", "program.exe", "attack" ) );
        REQUIRE( server.start() );

        FileClient client;
        client.sceneFolder( clientScene );
        CHECK_FALSE( client.requestFile( ResourcePath{ "nodes" }, "tree.dds" ) );
        REQUIRE( client.connect( LocalHostAddress, server.port() ) );
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{ 5 };
        while ( client.pendingPackets() == 0u && std::chrono::steady_clock::now() < deadline )
        {
            std::this_thread::sleep_for( std::chrono::milliseconds{ 1 } );
        }
        REQUIRE( client.pendingPackets() == 1u );

        // The first heartbeat makes the server send its unrequested files
        REQUIRE( UpdateUntil( server, client, [&]() { return server._injected.empty(); } ) );

        CHECK_FALSE( client.requestFile( ResourcePath{ ".." }, "server.xml" ) );
        CHECK_FALSE( client.requestFile( ResourcePath{}, "script.luau" ) );
        REQUIRE( client.requestFile( ResourcePath{ "nodes" }, "tree.dds" ) );
        CHECK_FALSE( client.requestFile( ResourcePath{ "nodes" }, "tree.dds" ) );
        REQUIRE( UpdateUntil( server, client, [&]() { return fileExists( received / "nodes", "tree.dds" ); } ) );
        CHECK( ReadBinary( received / "nodes", "tree.dds" ) == contents );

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

    TEST_CASE( "The server refuses paths outside its scene folder over the network", "[networking_tests][file_transfer]" )
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;

        const TemporaryDirectory directory( "divide-transfer-refusal" );
        WriteBinary( directory._path / "scene", "scene.xml", "scene" );
        WriteBinary( directory._path, "secret.xml", "secret" );

        FileServer server;
        server.sceneFolder( directory._path / "scene" );
        REQUIRE( server.start() );

        using boost::asio::ip::tcp;
        boost::asio::io_context context;
        tcp::socket peer( context );
        peer.connect( tcp::endpoint( boost::asio::ip::address_v4::loopback(), server.port() ) );

        const auto exchange = [&]( const std::string_view folder, const std::string_view fileName )
        {
            NetworkPacket request{ OPCodes::CMSG_REQUEST_FILE };
            request << string{ folder };
            request << string{ fileName };
            const NetworkPacket::Header requestHeader = request.header();
            boost::asio::write( peer, boost::asio::buffer( &requestHeader, sizeof( requestHeader ) ) );
            boost::asio::write( peer, boost::asio::buffer( request.body().contents(), request.body().bufferSize() ) );

            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{ 5 };
            while ( std::chrono::steady_clock::now() < deadline )
            {
                server.update();
                if ( peer.available() < sizeof( NetworkPacket::Header ) )
                {
                    std::this_thread::sleep_for( std::chrono::milliseconds{ 1 } );
                    continue;
                }
                NetworkPacket::Header header;
                boost::asio::read( peer, boost::asio::buffer( &header, sizeof( header ) ) );
                std::string body( header._byteLength, '\0' );
                boost::asio::read( peer, boost::asio::buffer( body ) );
                if ( header._opCode == OPCodes::SMSG_SEND_FILE )
                {
                    return body;
                }
            }
            return std::string{};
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

        boost::system::error_code ignored;
        peer.shutdown( tcp::socket::shutdown_send, ignored );
        server.stop();
    }
}
