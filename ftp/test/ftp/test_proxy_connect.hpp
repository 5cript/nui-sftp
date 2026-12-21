#pragma once

#include <ftp/client/control_connection.hpp>
#include <ftp/client/login.hpp>
#include <ftp/engine/resolver.hpp>
#include <ftp/pool/pool.hpp>
#include <ftp/support/scripted_ftp_server.hpp>
#include <proxy/support/fake_proxy.hpp>

#include <boost/asio/co_spawn.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/address.hpp>
#include <boost/asio/strand.hpp>
#include <boost/asio/thread_pool.hpp>
#include <boost/asio/use_future.hpp>
#include <fmt/format.h>
#include <gtest/gtest.h>

#include <chrono>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace FileTransferProtocol::Test
{
    namespace
    {
        namespace asio = boost::asio;
        using namespace std::chrono_literals;
        using RemoteIo::RemoteErrorKind;
        using ReplyResult = std::expected<Reply, RemoteIo::RemoteError>;

        asio::ip::tcp::endpoint loopback(std::uint16_t port)
        {
            return {asio::ip::address_v4::loopback(), port};
        }

        /** @brief A proxy that forwards each tunnel to the target it was asked for. */
        Proxy::Test::FakeProxyScript forwarding(Proxy::ProxyKind kind)
        {
            return Proxy::Test::FakeProxyScript{.kind = kind, .forwardToRequested = true};
        }
    }

    class ProxyConnectTests : public ::testing::Test
    {
      protected:
        void SetUp() override
        {
            auto started = ScriptedFtpServer::start();
            ASSERT_TRUE(started) << started.error();
            server_ = std::move(started).value();
        }

        void TearDown() override
        {
            for (auto const& connection : connections_)
                connection->close();
            pool_.reset();
            EXPECT_TRUE(server_->waitUntilDisconnected());
            for (auto const& failure : server_->failures())
                ADD_FAILURE() << failure;
        }

        std::shared_ptr<ControlConnection> makeConnection()
        {
            auto connection = ControlConnection::create(
                threads_.get_executor(), ControlConnectionOptions{.connectTimeout = 10s, .commandTimeout = 10s}
            );
            connections_.push_back(connection);
            return connection;
        }

        Proxy::Target server() const
        {
            return Proxy::Target{.host = server_->address(), .port = server_->port()};
        }

        static ProxyPassage passage(Proxy::Test::FakeProxy const& proxy, std::vector<Proxy::Target> targets)
        {
            return ProxyPassage{.route = proxy.route(), .targets = std::move(targets)};
        }

        template <typename FunctionT>
        auto run(std::shared_ptr<ControlConnection> const& connection, FunctionT function)
        {
            auto future = asio::co_spawn(connection->strand(), std::move(function), asio::use_future);
            if (future.wait_for(20s) != std::future_status::ready)
                throw std::runtime_error{"The coroutine did not end"};
            return future.get();
        }

        ReplyResult connectThrough(
            std::shared_ptr<ControlConnection> const& connection,
            std::vector<asio::ip::tcp::endpoint> endpoints,
            ProxyPassage proxy
        )
        {
            return run(
                connection,
                [connection,
                    endpoints = std::move(endpoints),
                    proxy = std::move(proxy)]() -> asio::awaitable<ReplyResult>
                {
                    co_return co_await connection->connect(endpoints, std::nullopt, proxy);
                }
            );
        }

        ReplyResult execute(std::shared_ptr<ControlConnection> const& connection, Command sent)
        {
            return run(
                connection,
                [connection, sent = std::move(sent)]() -> asio::awaitable<ReplyResult>
                {
                    co_return co_await connection->execute(sent);
                }
            );
        }

        ControlState stateOf(std::shared_ptr<ControlConnection> const& connection)
        {
            return run(
                connection,
                [connection]() -> asio::awaitable<ControlState>
                {
                    co_return connection->state();
                }
            );
        }

        /** @brief A pool on the server named "ftp.test", whose lookups the test answers and counts. */
        std::shared_ptr<Pool> makePool(Proxy::ProxyRoute route)
        {
            pool_ = Pool::create(
                asio::make_strand(threads_.get_executor()),
                resolver_,
                PoolOptions{
                    .host = "ftp.test",
                    .port = server_->port(),
                    .proxy = std::move(route),
                    .login = {.credentials = {.user = "user", .password = "password"}},
                    .control = {.connectTimeout = 10s, .commandTimeout = 10s},
                    .transferConnections = 1u,
                }
            );
            return pool_;
        }

        std::expected<LoginResult, RemoteIo::RemoteError> start(std::shared_ptr<Pool> const& pool)
        {
            auto future = asio::co_spawn(pool->strand(), pool->start(), asio::use_future);
            if (future.wait_for(20s) != std::future_status::ready)
                throw std::runtime_error{"The start did not end"};
            return future.get();
        }

        std::vector<std::string> lookedUp()
        {
            std::scoped_lock lock{lookupMutex_};
            return lookedUp_;
        }

        static Script loginThenDisconnect()
        {
            Script script{};
            script.login()
                .featLike(ServerLike::Vsftpd)
                .expect("OPTS", "UTF8 ON")
                .reply("200 Always in UTF8 mode.")
                .expect("TYPE", "I")
                .reply("200 Switching to Binary mode.")
                .expect("PWD")
                .reply("257 \"/home/user\" is the current directory")
                .expectDisconnect();
            return script;
        }

        asio::thread_pool threads_{2};
        std::unique_ptr<ScriptedFtpServer> server_{};
        std::vector<std::shared_ptr<ControlConnection>> connections_{};
        std::mutex lookupMutex_{};
        std::vector<std::string> lookedUp_{};
        std::shared_ptr<Resolver> resolver_ = std::make_shared<Resolver>(
            ResolverOptions{},
            [this](std::string const& host, std::uint16_t port) -> ResolveResult
            {
                std::scoped_lock lock{lookupMutex_};
                lookedUp_.push_back(host);
                if (host == "ftp.test")
                    return Endpoints{{asio::ip::make_address(server_->address()), port}};
                return Endpoints{{asio::ip::make_address(host), port}};
            }
        );
        std::shared_ptr<Pool> pool_{};
    };

    TEST_F(ProxyConnectTests, TheGreetingComesThroughASocks5TunnelInTheWriteOfTheReply)
    {
        server_->addConnection(Script{}.reply("220 Ready").expect("NOOP").reply("200 Fine").expectDisconnect());
        const Proxy::Test::FakeProxy proxy{forwarding(Proxy::ProxyKind::Socks5)};
        const auto connection = makeConnection();

        const auto greeting = connectThrough(connection, {loopback(proxy.port())}, passage(proxy, {server()}));

        ASSERT_TRUE(greeting) << greeting.error().toString();
        EXPECT_EQ(greeting->code, 220);
        const auto noop = execute(connection, Command{.verb = Verb::Noop});
        ASSERT_TRUE(noop) << noop.error().toString();
        EXPECT_EQ(noop->code, 200);
        EXPECT_EQ(connection->remoteEndpoint(), loopback(proxy.port()));
        ASSERT_TRUE(connection->tunnelTarget());
        EXPECT_EQ(connection->tunnelTarget()->host, server_->address());
        EXPECT_EQ(proxy.tunnels(), 1);
        const auto requested = proxy.requestedTargets();
        ASSERT_EQ(requested.size(), 1u);
        EXPECT_EQ(requested.front().port, server_->port());
    }

    TEST_F(ProxyConnectTests, TheGreetingComesThroughAnHttpTunnelAfterASplitReply)
    {
        server_->addConnection(Script{}.reply("220 Ready").expect("NOOP").reply("200 Fine").expectDisconnect());
        auto script = forwarding(Proxy::ProxyKind::HttpConnect);
        script.greetingWithReply = false;
        script.splitReply = true;
        const Proxy::Test::FakeProxy proxy{script};
        const auto connection = makeConnection();

        const auto greeting = connectThrough(connection, {loopback(proxy.port())}, passage(proxy, {server()}));

        ASSERT_TRUE(greeting) << greeting.error().toString();
        EXPECT_EQ(greeting->code, 220);
        const auto noop = execute(connection, Command{.verb = Verb::Noop});
        ASSERT_TRUE(noop) << noop.error().toString();
        EXPECT_EQ(proxy.tunnels(), 1);
    }

    TEST_F(ProxyConnectTests, AnAddressOfTheProxyThatRefusesTheConnectLeavesTheNextOne)
    {
        server_->addConnection(Script{}.reply("220 Ready").expectDisconnect());
        const Proxy::Test::FakeProxy proxy{forwarding(Proxy::ProxyKind::Socks5)};
        const auto connection = makeConnection();

        const auto greeting =
            connectThrough(connection, {loopback(closedPort()), loopback(proxy.port())}, passage(proxy, {server()}));

        ASSERT_TRUE(greeting) << greeting.error().toString();
        EXPECT_EQ(proxy.connections(), 1);
    }

    TEST_F(ProxyConnectTests, AnAnswerOfTheProxyEndsTheAttemptWithoutItsOtherAddresses)
    {
        auto refusingScript = forwarding(Proxy::ProxyKind::Socks5);
        refusingScript.socksRefusal = 2u;
        refusingScript.refusedConnects = 1;
        const Proxy::Test::FakeProxy refusing{refusingScript};
        const Proxy::Test::FakeProxy other{forwarding(Proxy::ProxyKind::Socks5)};
        const auto connection = makeConnection();

        const auto greeting = connectThrough(
            connection, {loopback(refusing.port()), loopback(other.port())}, passage(refusing, {server()})
        );

        ASSERT_FALSE(greeting);
        EXPECT_EQ(greeting.error().kind, RemoteErrorKind::ProxyRefused) << greeting.error().toString();
        EXPECT_NE(greeting.error().message.find(Proxy::describe(refusing.route())), std::string::npos)
            << greeting.error().message;
        EXPECT_EQ(other.connections(), 0);
        EXPECT_EQ(stateOf(connection), ControlState::Dead);
    }

    TEST_F(ProxyConnectTests, NoConnectionToAnyProxyAddressNamesTheProxy)
    {
        const auto port = closedPort();
        const auto connection = makeConnection();
        Proxy::ProxyRoute route{.host = "127.0.0.1", .port = port, .source = "settings"};

        const auto greeting =
            connectThrough(connection, {loopback(port)}, ProxyPassage{.route = route, .targets = {server()}});

        ASSERT_FALSE(greeting);
        EXPECT_EQ(greeting.error().kind, RemoteErrorKind::NoConnection) << greeting.error().toString();
        EXPECT_NE(greeting.error().message.find(Proxy::describe(route)), std::string::npos) << greeting.error().message;
    }

    TEST_F(ProxyConnectTests, ATargetTheProxyCannotReachLeavesTheNextTarget)
    {
        server_->addConnection(Script{}.reply("220 Ready").expectDisconnect());
        auto script = forwarding(Proxy::ProxyKind::Socks5);
        script.socksRefusal = 4u;
        script.refusedConnects = 1;
        const Proxy::Test::FakeProxy proxy{script};
        const auto connection = makeConnection();
        const Proxy::Target unreachable{.host = "192.0.2.1", .port = server_->port()};

        const auto greeting =
            connectThrough(connection, {loopback(proxy.port())}, passage(proxy, {unreachable, server()}));

        ASSERT_TRUE(greeting) << greeting.error().toString();
        ASSERT_TRUE(connection->tunnelTarget());
        EXPECT_EQ(connection->tunnelTarget()->host, server_->address());
        EXPECT_EQ(proxy.connections(), 2);
        const auto requested = proxy.requestedTargets();
        ASSERT_EQ(requested.size(), 2u);
        EXPECT_EQ(requested.front().host, unreachable.host);
    }

    TEST_F(ProxyConnectTests, ARefusalForAnotherReasonTriesNoFurtherTarget)
    {
        auto script = forwarding(Proxy::ProxyKind::Socks5);
        script.socksRefusal = 2u;
        script.refusedConnects = 1;
        const Proxy::Test::FakeProxy proxy{script};
        const auto connection = makeConnection();

        const auto greeting = connectThrough(
            connection,
            {loopback(proxy.port())},
            passage(proxy, {{.host = "192.0.2.1", .port = server_->port()}, server()})
        );

        ASSERT_FALSE(greeting);
        EXPECT_EQ(greeting.error().kind, RemoteErrorKind::ProxyRefused) << greeting.error().toString();
        EXPECT_EQ(proxy.connections(), 1);
    }

    TEST_F(ProxyConnectTests, ARefusedProxyLoginIsAnAuthenticationFailureOfTheProxy)
    {
        for (const auto kind : {Proxy::ProxyKind::Socks5, Proxy::ProxyKind::HttpConnect})
        {
            auto script = forwarding(kind);
            script.login = Proxy::Test::FakeLogin{.user = "proxyuser", .password = "right"};
            const Proxy::Test::FakeProxy proxy{script};
            auto route = proxy.route();
            route.user = "proxyuser";
            route.password = "wrong";
            const auto connection = makeConnection();

            const auto greeting = connectThrough(
                connection, {loopback(proxy.port())}, ProxyPassage{.route = route, .targets = {server()}}
            );

            ASSERT_FALSE(greeting);
            EXPECT_EQ(greeting.error().kind, RemoteErrorKind::ProxyAuthenticationFailed) << greeting.error().toString();
            EXPECT_EQ(greeting.error().message.find("wrong"), std::string::npos) << greeting.error().message;
        }
    }

    TEST_F(ProxyConnectTests, ACloseDuringTheHandshakeCancelsTheConnect)
    {
        auto script = forwarding(Proxy::ProxyKind::Socks5);
        script.stall = true;
        Proxy::Test::FakeProxy proxy{script};
        const auto connection = makeConnection();
        proxy.onStall(
            [connection]()
            {
                connection->close();
            }
        );

        const auto greeting = connectThrough(connection, {loopback(proxy.port())}, passage(proxy, {server()}));

        ASSERT_FALSE(greeting);
        EXPECT_EQ(greeting.error().kind, RemoteErrorKind::Cancelled) << greeting.error().toString();
        EXPECT_EQ(stateOf(connection), ControlState::Closed);
    }

    TEST_F(ProxyConnectTests, TheProxyLooksUpTheServerUnlessToldOtherwise)
    {
        server_->addConnection(loginThenDisconnect());
        auto script = forwarding(Proxy::ProxyKind::Socks5);
        script.names = {{"ftp.test", server_->address()}};
        const Proxy::Test::FakeProxy proxy{script};
        const auto pool = makePool(proxy.route());

        const auto login = start(pool);

        ASSERT_TRUE(login) << login.error().toString();
        EXPECT_EQ(lookedUp(), std::vector<std::string>{"127.0.0.1"});
        const auto requested = proxy.requestedTargets();
        ASSERT_EQ(requested.size(), 1u);
        EXPECT_EQ(requested.front().host, "ftp.test");
        EXPECT_EQ(requested.front().addressType, 3);
    }

    TEST_F(ProxyConnectTests, ALocalLookupHandsTheProxyTheServersAddress)
    {
        server_->addConnection(loginThenDisconnect());
        const Proxy::Test::FakeProxy proxy{forwarding(Proxy::ProxyKind::Socks5)};
        auto route = proxy.route();
        route.remoteNameResolution = false;
        const auto pool = makePool(route);

        const auto login = start(pool);

        ASSERT_TRUE(login) << login.error().toString();
        EXPECT_EQ(lookedUp(), (std::vector<std::string>{"127.0.0.1", "ftp.test"}));
        const auto requested = proxy.requestedTargets();
        ASSERT_EQ(requested.size(), 1u);
        EXPECT_EQ(requested.front().host, server_->address());
        EXPECT_EQ(requested.front().addressType, 1);
    }

    TEST_F(ProxyConnectTests, AServerTheProxyCannotReachIsNoReasonToLookItUpAgain)
    {
        auto script = forwarding(Proxy::ProxyKind::Socks5);
        script.socksRefusal = 4u;
        script.refusedConnects = 10;
        const Proxy::Test::FakeProxy proxy{script};
        const auto pool = makePool(proxy.route());

        const auto login = start(pool);

        ASSERT_FALSE(login);
        EXPECT_EQ(login.error().kind, RemoteErrorKind::ProxyRefused) << login.error().toString();
        EXPECT_EQ(lookedUp().size(), 1u);
        EXPECT_EQ(proxy.connections(), 1);
    }
}

#ifndef _WIN32

namespace FileTransferProtocol::Test
{
    /**
     * @brief Logs in to every selected server through the fake proxy, which forwards to the server as a real proxy
     *        does: plain and with both kinds of TLS, through SOCKS5 and HTTP CONNECT.
     */
    class ProxyLoginConformance : public LoginConformance
    {
      protected:
        std::expected<LoginResult, RemoteIo::RemoteError> loginThrough(
            std::shared_ptr<ControlConnection> const& connection,
            Proxy::Test::FakeProxy const& proxy,
            LoginOptions loginOptions
        )
        {
            const std::vector<boost::asio::ip::tcp::endpoint> endpoints{loopback(proxy.port())};
            ProxyPassage passage{
                .route = proxy.route(), .targets = {Proxy::Target{.host = endpoint_.address, .port = port()}}
            };
            return onStrand(
                connection,
                [connection, endpoints, loginOptions = std::move(loginOptions), passage = std::move(passage)]()
                    -> boost::asio::awaitable<std::expected<LoginResult, RemoteIo::RemoteError>>
                {
                    co_return co_await logIn(connection, endpoints, loginOptions, passage);
                }
            );
        }
    };

    TEST_P(ProxyLoginConformance, LogsInThroughEitherKindOfProxy)
    {
        for (const auto kind : {Proxy::ProxyKind::Socks5, Proxy::ProxyKind::HttpConnect})
        {
            auto script = forwarding(kind);
            // The server of implicit TLS waits for the client's handshake, it has nothing to send with the reply.
            script.greetingWithReply = mode() != TlsMode::Implicit;
            const Proxy::Test::FakeProxy proxy{script};

            auto result = loginThrough(makeConnection(), proxy, options());
            if (mode() != TlsMode::None)
            {
                ASSERT_FALSE(result) << "a self-signed certificate was trusted";
                ASSERT_EQ(result.error().kind, RemoteErrorKind::TrustRequired) << result.error().toString();
                const auto refused = connections_.back()->untrustedCertificate();
                ASSERT_TRUE(refused);
                result = loginThrough(makeConnection(), proxy, options(refused->publicKeySha256));
            }

            ASSERT_TRUE(result) << result.error().toString();
            EXPECT_EQ(result->greeting.code, 220);
            EXPECT_TRUE(result->homeDirectory.starts_with('/')) << result->homeDirectory;
            EXPECT_EQ(proxy.tunnels(), mode() == TlsMode::None ? 1 : 2);
            for (auto const& requested : proxy.requestedTargets())
            {
                EXPECT_EQ(requested.host, endpoint_.address);
                EXPECT_EQ(requested.port, port());
            }
        }
    }

    INSTANTIATE_TEST_SUITE_P(
        Conformance,
        ProxyLoginConformance,
        ::testing::Combine(
            ::testing::ValuesIn(selectedServers()),
            ::testing::Values(TlsMode::None, TlsMode::Explicit, TlsMode::Implicit)
        ),
        [](::testing::TestParamInfo<std::tuple<std::string, TlsMode>> const& info)
        {
            const auto mode = std::get<1>(info.param);
            if (mode == TlsMode::Explicit)
                return std::get<0>(info.param) + "Explicit";
            if (mode == TlsMode::Implicit)
                return std::get<0>(info.param) + "Implicit";
            return std::get<0>(info.param) + "Plain";
        }
    );
}

#endif
