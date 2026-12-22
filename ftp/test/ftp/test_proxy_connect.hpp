#pragma once

#include <ftp/client/control_connection.hpp>
#include <ftp/client/login.hpp>
#include <ftp/engine/resolver.hpp>
#include <ftp/pool/destination.hpp>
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
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>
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

        /**
         * @brief What the test's lookups find, and which ran. Shared with the resolver's threads, which may outlive
         *        the test: ftp.test is the server, proxy.test is 127.0.0.1, an address is itself.
         */
        struct LookupTable
        {
            /** @brief Hanging lookups end once @p releasedWhen is ready. */
            explicit LookupTable(std::shared_future<void> releasedWhen)
                : released{std::move(releasedWhen)}
            {}

            std::shared_future<void> released{};
            std::mutex mutex{};
            std::vector<std::string> lookedUp{};
            std::string serverAddress{};
            /** @brief The address a host's first lookup finds, later ones find the usual. */
            std::map<std::string, std::string> firstAnswers{};
            /** @brief Hosts whose lookups wait until the test ends. */
            std::set<std::string> hangingHosts{};

            void answerFirst(std::string host, std::string address)
            {
                std::scoped_lock lock{mutex};
                firstAnswers.insert_or_assign(std::move(host), std::move(address));
            }

            void hang(std::string host)
            {
                std::scoped_lock lock{mutex};
                hangingHosts.insert(std::move(host));
            }

            ResolveResult lookUp(std::string const& host, std::uint16_t port)
            {
                std::unique_lock lock{mutex};
                lookedUp.push_back(host);
                if (hangingHosts.contains(host))
                {
                    lock.unlock();
                    released.wait();
                    return std::unexpected(
                        RemoteIo::RemoteError{.kind = RemoteErrorKind::NoConnection, .message = "The test ended"}
                    );
                }
                const auto address = addressOf(host);
                if (!address)
                    return std::unexpected(
                        RemoteIo::RemoteError{
                            .kind = RemoteErrorKind::NoConnection, .message = fmt::format("No such host: {}", host)
                        }
                    );
                return Endpoints{{asio::ip::make_address(*address), port}};
            }

          private:
            /** @brief Under mutex. */
            std::optional<std::string> addressOf(std::string const& host)
            {
                if (const auto first = firstAnswers.find(host); first != firstAnswers.end())
                {
                    auto address = first->second;
                    firstAnswers.erase(first);
                    return address;
                }
                if (host == "ftp.test")
                    return serverAddress;
                if (host == "proxy.test")
                    return std::string{"127.0.0.1"};
                boost::system::error_code error{};
                std::ignore = asio::ip::make_address(host, error);
                if (error)
                    return std::nullopt;
                return host;
            }
        };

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
            std::scoped_lock lock{lookups_->mutex};
            lookups_->serverAddress = server_->address();
        }

        void TearDown() override
        {
            releaseLookups_.set_value();
            for (auto const& connection : connections_)
                connection->close();
            pool_.reset();
            EXPECT_TRUE(server_->waitUntilDisconnected());
            for (auto const& failure : server_->failures())
                ADD_FAILURE() << failure;
        }

        std::shared_ptr<ControlConnection> makeConnection(std::chrono::milliseconds connectTimeout = 10s)
        {
            auto connection = ControlConnection::create(
                threads_.get_executor(),
                ControlConnectionOptions{.connectTimeout = connectTimeout, .commandTimeout = 10s}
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

        /**
         * @brief A pool on the server named "ftp.test", whose lookups the test answers and counts.
         *
         * @param adjust Changes the options before the pool takes them.
         */
        std::shared_ptr<Pool> makePool(Proxy::ProxyRoute route, std::function<void(PoolOptions&)> const& adjust = {})
        {
            PoolOptions options{
                .host = "ftp.test",
                .port = server_->port(),
                .proxy = std::move(route),
                .login = {.credentials = {.user = "user", .password = "password"}},
                .control = {.connectTimeout = 10s, .commandTimeout = 10s},
                .transferConnections = 1u,
            };
            if (adjust)
                adjust(options);
            pool_ = Pool::create(asio::make_strand(threads_.get_executor()), resolver_, std::move(options));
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
            std::scoped_lock lock{lookups_->mutex};
            return lookups_->lookedUp;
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
        std::promise<void> releaseLookups_{};
        std::shared_ptr<LookupTable> lookups_ = std::make_shared<LookupTable>(releaseLookups_.get_future().share());
        std::shared_ptr<Resolver> resolver_ = std::make_shared<Resolver>(
            ResolverOptions{},
            [lookups = lookups_](std::string const& host, std::uint16_t port) -> ResolveResult
            {
                return lookups->lookUp(host, port);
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
        EXPECT_EQ(login.error().kind, RemoteErrorKind::ProxyTargetUnreachable) << login.error().toString();
        EXPECT_EQ(lookedUp().size(), 1u);
        EXPECT_EQ(proxy.connections(), 1);
    }

    TEST_F(ProxyConnectTests, AServerAtAnAddressTheProxyCannotReachIsLookedUpAgainWhenLookedUpHere)
    {
        server_->addConnection(loginThenDisconnect());
        const Proxy::Test::FakeProxy proxy{forwarding(Proxy::ProxyKind::Socks5)};
        auto route = proxy.route();
        route.remoteNameResolution = false;
        // Nothing listens there, so the proxy answers that the server refused the connection.
        lookups_->answerFirst("ftp.test", "::1");
        const auto pool = makePool(route);

        const auto login = start(pool);

        ASSERT_TRUE(login) << login.error().toString();
        EXPECT_EQ(lookedUp(), (std::vector<std::string>{"127.0.0.1", "ftp.test", "127.0.0.1", "ftp.test"}));
        const auto requested = proxy.requestedTargets();
        ASSERT_EQ(requested.size(), 2u);
        EXPECT_EQ(requested[0].host, "::1");
        EXPECT_EQ(requested[1].host, server_->address());
    }

    TEST_F(ProxyConnectTests, AProxyThatTakesNoConnectionIsLookedUpAgain)
    {
        server_->addConnection(loginThenDisconnect());
        auto script = forwarding(Proxy::ProxyKind::Socks5);
        script.names = {{"ftp.test", server_->address()}};
        const Proxy::Test::FakeProxy proxy{script};
        auto route = proxy.route();
        route.host = "proxy.test";
        lookups_->answerFirst("proxy.test", "::1");
        const auto pool = makePool(route);

        const auto login = start(pool);

        ASSERT_TRUE(login) << login.error().toString();
        EXPECT_EQ(lookedUp(), (std::vector<std::string>{"proxy.test", "proxy.test"}));
        EXPECT_EQ(proxy.connections(), 1);
    }

    TEST_F(ProxyConnectTests, AFailedLookupOfTheProxyNamesTheProxy)
    {
        const Proxy::Test::FakeProxy proxy{forwarding(Proxy::ProxyKind::Socks5)};
        auto route = proxy.route();
        route.host = "nosuch.test";
        const auto pool = makePool(route);

        const auto login = start(pool);

        ASSERT_FALSE(login);
        EXPECT_EQ(login.error().kind, RemoteErrorKind::NoConnection) << login.error().toString();
        EXPECT_TRUE(
            login.error().message.starts_with(fmt::format("Failed to connect through the {}", Proxy::describe(route)))
        ) << login.error().message;
        EXPECT_EQ(lookedUp(), std::vector<std::string>{"nosuch.test"});
        EXPECT_EQ(proxy.connections(), 0);
    }

    TEST_F(ProxyConnectTests, ALookupOfTheProxyThatTakesTooLongNamesTheProxyOnce)
    {
        const Proxy::Test::FakeProxy proxy{forwarding(Proxy::ProxyKind::Socks5)};
        auto route = proxy.route();
        route.host = "hang.test";
        lookups_->hang("hang.test");
        const auto pool = makePool(
            route,
            [](PoolOptions& options)
            {
                options.resolveTimeout = 200ms;
            }
        );

        const auto login = start(pool);

        ASSERT_FALSE(login);
        EXPECT_EQ(login.error().kind, RemoteErrorKind::TimedOut) << login.error().toString();
        EXPECT_EQ(
            login.error().message,
            fmt::format(
                "Failed to connect through the {}: The lookup of the proxy took too long", Proxy::describe(route)
            )
        );
        EXPECT_EQ(proxy.connections(), 0);
    }

    TEST_F(ProxyConnectTests, AServerGivenByItsAddressIsNotLookedUpForTheProxy)
    {
        server_->addConnection(loginThenDisconnect());
        const Proxy::Test::FakeProxy proxy{forwarding(Proxy::ProxyKind::Socks5)};
        auto route = proxy.route();
        route.remoteNameResolution = false;
        const auto pool = makePool(
            route,
            [this](PoolOptions& options)
            {
                options.host = server_->address();
            }
        );

        const auto login = start(pool);

        ASSERT_TRUE(login) << login.error().toString();
        EXPECT_EQ(lookedUp(), std::vector<std::string>{"127.0.0.1"});
        const auto requested = proxy.requestedTargets();
        ASSERT_EQ(requested.size(), 1u);
        EXPECT_EQ(requested.front().host, server_->address());
    }

    TEST_F(ProxyConnectTests, AProxyThatDemandsALoginOfARouteWithoutUserFailsItsAuthentication)
    {
        for (const auto kind : {Proxy::ProxyKind::Socks5, Proxy::ProxyKind::HttpConnect})
        {
            auto script = forwarding(kind);
            script.login = Proxy::Test::FakeLogin{.user = "proxyuser", .password = "right"};
            const Proxy::Test::FakeProxy proxy{script};
            const auto connection = makeConnection();

            const auto greeting = connectThrough(connection, {loopback(proxy.port())}, passage(proxy, {server()}));

            ASSERT_FALSE(greeting);
            EXPECT_EQ(greeting.error().kind, RemoteErrorKind::ProxyAuthenticationFailed) << greeting.error().toString();
        }
    }

    TEST_F(ProxyConnectTests, AHandshakeThatOutlastsTheConnectTimeoutNamesTheProxy)
    {
        auto script = forwarding(Proxy::ProxyKind::Socks5);
        script.stall = true;
        const Proxy::Test::FakeProxy proxy{script};
        const auto connection = makeConnection(300ms);
        const auto start = std::chrono::steady_clock::now();

        const auto greeting = connectThrough(connection, {loopback(proxy.port())}, passage(proxy, {server()}));

        ASSERT_FALSE(greeting);
        EXPECT_EQ(greeting.error().kind, RemoteErrorKind::TimedOut) << greeting.error().toString();
        EXPECT_NE(greeting.error().message.find(Proxy::describe(proxy.route())), std::string::npos)
            << greeting.error().message;
        EXPECT_GE(std::chrono::steady_clock::now() - start, 300ms);
    }

    TEST_F(ProxyConnectTests, ATargetTheProxyNeverReachesLeavesTheNextTargetItsShareOfTheTime)
    {
        server_->addConnection(Script{}.reply("220 Ready").expectDisconnect());
        auto script = forwarding(Proxy::ProxyKind::Socks5);
        script.stalledConnects = 1;
        const Proxy::Test::FakeProxy proxy{script};
        const auto connection = makeConnection(1s);

        const auto greeting = connectThrough(
            connection,
            {loopback(proxy.port())},
            passage(proxy, {{.host = "192.0.2.1", .port = server_->port()}, server()})
        );

        ASSERT_TRUE(greeting) << greeting.error().toString();
        ASSERT_TRUE(connection->tunnelTarget());
        EXPECT_EQ(connection->tunnelTarget()->host, server_->address());
        EXPECT_EQ(proxy.connections(), 2);
    }

    TEST(DestinationTests, TheSameAddressesAndTargetsInAnyOrderAreTheSameDestination)
    {
        const auto endpoint = [](std::string const& address)
        {
            return boost::asio::ip::tcp::endpoint{boost::asio::ip::make_address(address), 21u};
        };
        const auto passage = [](std::vector<std::string> const& hosts)
        {
            ProxyPassage result{};
            for (auto const& host : hosts)
                result.targets.push_back({.host = host, .port = 21u});
            return result;
        };
        const Destination direct{.endpoints = {endpoint("192.0.2.1"), endpoint("192.0.2.2")}};
        const Destination proxied{
            .endpoints = {endpoint("192.0.2.1")}, .proxy = passage({"198.51.100.1", "198.51.100.2"})
        };

        EXPECT_TRUE(sameDestination(direct, {.endpoints = {endpoint("192.0.2.2"), endpoint("192.0.2.1")}}));
        EXPECT_FALSE(sameDestination(direct, {.endpoints = {endpoint("192.0.2.1")}}));
        EXPECT_FALSE(sameDestination(direct, {.endpoints = direct.endpoints, .proxy = passage({})}));
        EXPECT_TRUE(sameDestination(
            proxied, {.endpoints = proxied.endpoints, .proxy = passage({"198.51.100.2", "198.51.100.1"})}
        ));
        EXPECT_FALSE(sameDestination(proxied, {.endpoints = proxied.endpoints, .proxy = passage({"198.51.100.1"})}));
        EXPECT_FALSE(sameDestination(
            proxied, {.endpoints = proxied.endpoints, .proxy = passage({"198.51.100.1", "198.51.100.3"})}
        ));
        EXPECT_FALSE(sameDestination(proxied, {.endpoints = {endpoint("192.0.2.2")}, .proxy = proxied.proxy}));
    }

    TEST(DestinationTests, OnlyALocallyLookedUpServerTakesASecondLookup)
    {
        const Proxy::ProxyRoute remote{.host = "proxy"};
        const Proxy::ProxyRoute local{.host = "proxy", .remoteNameResolution = false};
        EXPECT_EQ(lookupsFor(std::nullopt, "ftp.test"), 1);
        EXPECT_EQ(lookupsFor(remote, "ftp.test"), 1);
        EXPECT_EQ(lookupsFor(local, "ftp.test"), 2);
        EXPECT_EQ(lookupsFor(local, "192.0.2.1"), 1);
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
