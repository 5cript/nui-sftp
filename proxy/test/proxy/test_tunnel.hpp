#pragma once

#include "support/fake_proxy.hpp"

#include <proxy/tunnel.hpp>

#include <boost/asio/co_spawn.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/write.hpp>
#include <gtest/gtest.h>

#include <exception>

namespace Proxy::Test
{
    namespace TunnelSupport
    {
        namespace asio = boost::asio;
        using asio::ip::tcp;

        inline constexpr std::chrono::milliseconds generousTime{10000};
        inline constexpr std::chrono::milliseconds shortTime{200};

        /** @brief Runs @p work on @p context until it is done. */
        template <typename Result>
        Result runOn(asio::io_context& context, asio::awaitable<Result> work)
        {
            std::optional<Result> result{};
            asio::co_spawn(
                context,
                std::move(work),
                [&result](std::exception_ptr error, Result value)
                {
                    if (error)
                        std::rethrow_exception(error);
                    result = std::move(value);
                }
            );
            context.run();
            context.restart();
            return std::move(*result);
        }

        /** @brief The next bytes of the tunnel, as many as @p expected has. */
        inline std::string readExactly(tcp::socket& socket, std::size_t count)
        {
            std::string bytes(count, '\0');
            asio::read(socket, asio::buffer(bytes));
            return bytes;
        }

        /** @brief The target greets first and then echoes, so the tunnel stands and lost nothing. */
        inline void expectWorkingTunnel(tcp::socket& socket)
        {
            EXPECT_EQ(readExactly(socket, targetGreeting.size()), targetGreeting);
            asio::write(socket, asio::buffer(std::string_view{"ping"}));
            EXPECT_EQ(readExactly(socket, 4u), "ping");
        }

        class TunnelTests : public ::testing::TestWithParam<ProxyKind>
        {
          protected:
            asio::io_context context{1};
            tcp::socket socket{context};

            FakeProxyScript script() const
            {
                return FakeProxyScript{.kind = GetParam()};
            }

            std::expected<void, ProxyError>
            handshakeThrough(FakeProxy const& proxy, ProxyRoute route, std::chrono::milliseconds time = generousTime)
            {
                socket.connect(tcp::endpoint{asio::ip::make_address("127.0.0.1"), proxy.port()});
                return runOn(
                    context,
                    handshake(socket, std::move(route), {.host = "server.example", .port = 22u}, Clock::now() + time)
                );
            }

            std::expected<void, ProxyError> handshakeThrough(FakeProxy const& proxy)
            {
                return handshakeThrough(proxy, proxy.route());
            }

            std::expected<Target, ProxyError>
            connectThroughTo(ProxyRoute route, Target target, std::chrono::milliseconds time = generousTime)
            {
                return runOn(context, connectThrough(socket, std::move(route), std::move(target), Clock::now() + time));
            }
        };

        inline std::string kindName(::testing::TestParamInfo<ProxyKind> const& info)
        {
            return info.param == ProxyKind::Socks5 ? "Socks5" : "HttpConnect";
        }
    }

    using namespace TunnelSupport;

    TEST_P(TunnelTests, AHandshakeLeavesTheTargetsFirstBytesInTheSocket)
    {
        FakeProxy proxy{script()};
        ASSERT_TRUE(handshakeThrough(proxy));
        expectWorkingTunnel(socket);
        EXPECT_EQ(proxy.tunnels(), 1);
        ASSERT_EQ(proxy.requestedTargets().size(), 1u);
        EXPECT_EQ(proxy.requestedTargets()[0].host, "server.example");
        EXPECT_EQ(proxy.requestedTargets()[0].port, 22u);
    }

    TEST_P(TunnelTests, AnAnswerInSingleBytesIsReadExactly)
    {
        auto split = script();
        split.splitReply = true;
        FakeProxy proxy{split};
        ASSERT_TRUE(handshakeThrough(proxy));
        expectWorkingTunnel(socket);
    }

    TEST_P(TunnelTests, AGreetingAfterTheAnswerArrivesToo)
    {
        auto separate = script();
        separate.greetingWithReply = false;
        FakeProxy proxy{separate};
        ASSERT_TRUE(handshakeThrough(proxy));
        expectWorkingTunnel(socket);
    }

    TEST_P(TunnelTests, ALoginIsSentAndChecked)
    {
        auto demanding = script();
        demanding.login = FakeLogin{.user = "me", .password = "secret"};
        FakeProxy proxy{demanding};
        auto route = proxy.route();
        route.user = "me";
        route.password = "secret";
        ASSERT_TRUE(handshakeThrough(proxy, route));
        expectWorkingTunnel(socket);
    }

    TEST_P(TunnelTests, AMissingLoginIsReportedAsAUserRequired)
    {
        auto demanding = script();
        demanding.login = FakeLogin{.user = "me", .password = "secret"};
        FakeProxy proxy{demanding};
        const auto result = handshakeThrough(proxy);
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().kind, ProxyErrorKind::UserRequired);
    }

    TEST_P(TunnelTests, AWrongPasswordIsAnAuthenticationFailure)
    {
        auto demanding = script();
        demanding.login = FakeLogin{.user = "me", .password = "secret"};
        FakeProxy proxy{demanding};
        auto route = proxy.route();
        route.user = "me";
        route.password = "wrong";
        const auto result = handshakeThrough(proxy, route);
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().kind, ProxyErrorKind::AuthenticationFailed);
        EXPECT_EQ(result.error().message.find("wrong"), std::string::npos);
    }

    TEST_P(TunnelTests, ARefusalIsReported)
    {
        auto refusing = script();
        refusing.socksRefusal = 2u;
        refusing.httpRefusal = "403 Forbidden";
        refusing.refusedConnects = 1;
        FakeProxy proxy{refusing};
        const auto result = handshakeThrough(proxy);
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().kind, ProxyErrorKind::Refused);
        EXPECT_EQ(proxy.tunnels(), 0);
    }

    TEST_P(TunnelTests, AProxyThatClosesDuringTheHandshakeIsReported)
    {
        auto closing = script();
        closing.closeInHandshake = true;
        FakeProxy proxy{closing};
        const auto result = handshakeThrough(proxy);
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().kind, ProxyErrorKind::Refused);
    }

    TEST_P(TunnelTests, AProxyThatNeverAnswersEndsAtTheDeadline)
    {
        auto stalling = script();
        stalling.stall = true;
        FakeProxy proxy{stalling};
        const auto start = Clock::now();
        const auto result = handshakeThrough(proxy, proxy.route(), shortTime);
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().kind, ProxyErrorKind::TimedOut);
        EXPECT_GE(Clock::now() - start, shortTime);
    }

    TEST_P(TunnelTests, TheCallersCloseEndsTheHandshake)
    {
        auto stalling = script();
        stalling.stall = true;
        FakeProxy proxy{stalling};
        proxy.onStall(
            [this]
            {
                asio::post(
                    context,
                    [this]
                    {
                        socket.close();
                    }
                );
            }
        );
        const auto result = handshakeThrough(proxy, proxy.route(), generousTime);
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().kind, ProxyErrorKind::Cancelled);
    }

    TEST_P(TunnelTests, ConnectThroughLeadsToTheTarget)
    {
        FakeProxy proxy{script()};
        const auto target = connectThroughTo(proxy.route(), {.host = "server.example", .port = 21u});
        ASSERT_TRUE(target);
        EXPECT_EQ(target->host, "server.example");
        EXPECT_EQ(target->port, 21u);
        expectWorkingTunnel(socket);
    }

    TEST_P(TunnelTests, ConnectThroughStopsAtTheProxysAnswerAndClosesTheSocket)
    {
        auto refusing = script();
        refusing.socksRefusal = 2u;
        refusing.httpRefusal = "403 Forbidden";
        refusing.refusedConnects = 100;
        FakeProxy proxy{refusing};
        const auto target = connectThroughTo(proxy.route(), {.host = "server.example", .port = 21u});
        ASSERT_FALSE(target);
        EXPECT_EQ(target.error().kind, ProxyErrorKind::Refused);
        EXPECT_EQ(proxy.connections(), 1);
        EXPECT_FALSE(socket.is_open());
    }

    TEST_P(TunnelTests, NoListeningProxyIsNoConnection)
    {
        tcp::acceptor unused{context, tcp::endpoint{asio::ip::make_address("127.0.0.1"), 0}};
        ProxyRoute route{.kind = GetParam(), .host = "127.0.0.1", .port = unused.local_endpoint().port()};
        unused.close();
        const auto target = connectThroughTo(route, {.host = "server.example", .port = 21u});
        ASSERT_FALSE(target);
        EXPECT_EQ(target.error().kind, ProxyErrorKind::NoConnection);
        EXPECT_NE(target.error().message.find("127.0.0.1"), std::string::npos) << target.error().message;
    }

    TEST_P(TunnelTests, AProxyNameThatDoesNotResolveIsNoConnection)
    {
        ProxyRoute route{.kind = GetParam(), .host = "no-such-proxy.invalid", .port = 1080u};
        const auto target = connectThroughTo(route, {.host = "server.example", .port = 21u});
        ASSERT_FALSE(target);
        EXPECT_EQ(target.error().kind, ProxyErrorKind::NoConnection);
    }

    INSTANTIATE_TEST_SUITE_P(
        BothKinds,
        TunnelTests,
        ::testing::Values(ProxyKind::Socks5, ProxyKind::HttpConnect),
        kindName
    );

    class LocalNameLookupTests : public ::testing::Test
    {
      protected:
        asio::io_context context{1};
        tcp::socket socket{context};

        /** @brief The addresses the system gives for localhost, as connectThrough() gets them. */
        std::vector<std::string> localhostAddresses()
        {
            tcp::resolver resolver{context};
            std::vector<std::string> addresses{};
            for (auto const& entry : resolver.resolve("localhost", "21"))
                addresses.push_back(entry.endpoint().address().to_string());
            return addresses;
        }

        static ProxyRoute localLookup(FakeProxy const& proxy)
        {
            auto route = proxy.route();
            route.remoteNameResolution = false;
            return route;
        }
    };

    TEST_F(LocalNameLookupTests, EveryAddressIsTriedWhileTheProxyReportsItUnreachable)
    {
        FakeProxy proxy{{.kind = ProxyKind::Socks5, .socksRefusal = 4u, .refusedConnects = 100}};
        const auto addresses = localhostAddresses();
        const auto result = runOn(
            context,
            connectThrough(socket, localLookup(proxy), {.host = "localhost", .port = 21u}, Clock::now() + generousTime)
        );
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().kind, ProxyErrorKind::TargetUnreachable);
        const auto requested = proxy.requestedTargets();
        ASSERT_EQ(requested.size(), addresses.size());
        for (std::size_t index = 0u; index < requested.size(); ++index)
        {
            EXPECT_NE(requested[index].addressType, 3);
            EXPECT_EQ(requested[index].host, addresses[index]);
        }
        EXPECT_EQ(proxy.connections(), static_cast<int>(addresses.size()));
    }

    TEST_F(LocalNameLookupTests, TheAddressThatWorkedIsReturned)
    {
        const auto addresses = localhostAddresses();
        if (addresses.size() < 2u)
            GTEST_SKIP() << "localhost has one address here";
        FakeProxy proxy{{.kind = ProxyKind::Socks5, .socksRefusal = 4u, .refusedConnects = 1}};
        const auto result = runOn(
            context,
            connectThrough(socket, localLookup(proxy), {.host = "localhost", .port = 21u}, Clock::now() + generousTime)
        );
        ASSERT_TRUE(result);
        EXPECT_EQ(result->host, addresses[1]);
        expectWorkingTunnel(socket);
    }

    TEST_F(LocalNameLookupTests, AnotherRefusalEndsTheAttempts)
    {
        FakeProxy proxy{{.kind = ProxyKind::Socks5, .socksRefusal = 2u, .refusedConnects = 100}};
        const auto result = runOn(
            context,
            connectThrough(socket, localLookup(proxy), {.host = "localhost", .port = 21u}, Clock::now() + generousTime)
        );
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().kind, ProxyErrorKind::Refused);
        EXPECT_EQ(proxy.connections(), 1);
    }
}
