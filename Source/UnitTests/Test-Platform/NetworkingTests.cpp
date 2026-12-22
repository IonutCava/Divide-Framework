// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"

#include "Networking/Headers/Client.h"
#include "Networking/Headers/Connection.h"
#include "Networking/Headers/Server.h"
#include <boost/asio/ip/tcp.hpp>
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
}
