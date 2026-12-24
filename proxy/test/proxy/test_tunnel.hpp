#pragma once

#include "support/connect_support.hpp"
#include "support/fake_proxy.hpp"

#include <proxy/tunnel.hpp>

#include <boost/asio/bind_cancellation_slot.hpp>
#include <boost/asio/cancellation_signal.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/write.hpp>
#include <gtest/gtest.h>

#include <exception>

#ifndef _WIN32
#    include <sys/resource.h>
#    include <unistd.h>
#endif

namespace Proxy::Test
{
    namespace TunnelSupport
    {
        namespace asio = boost::asio;
        using asio::ip::tcp;

        inline constexpr std::chrono::milliseconds generousTime{10000};
        inline constexpr std::chrono::milliseconds shortTime{200};

        inline tcp::endpoint endpointOf(FakeProxy const& proxy)
        {
            return {asio::ip::make_address("127.0.0.1"), proxy.port()};
        }

        /** @brief A socket, its context and a cancellation slot for the coroutines under test. */
        class CoroutineRunner
        {
          protected:
            asio::io_context context{1};
            tcp::socket socket{context};
            asio::cancellation_signal signal{};

            /**
             * @brief Runs @p work with the cancellation slot of @p signal until it is done. With @p until, runs until
             *        that holds, then does @p action. An exception out of @p work fails the test.
             */
            template <typename Result>
            Result
            run(asio::awaitable<Result> work,
                std::function<bool()> const& until = {},
                std::function<void()> const& action = {})
            {
                std::optional<Result> result{};
                asio::co_spawn(
                    context,
                    std::move(work),
                    asio::bind_cancellation_slot(
                        signal.slot(),
                        [&result](std::exception_ptr error, Result value)
                        {
                            if (error)
                                std::rethrow_exception(error);
                            result = std::move(value);
                        }
                    )
                );
                if (until)
                {
                    while (!until() && context.run_one())
                    {}
                    action();
                }
                context.run();
                context.restart();
                return std::move(*result);
            }

            /** @brief Cancels the coroutine through its slot, from the context's thread. */
            void cancelThroughTheSlot()
            {
                signal.emit(asio::cancellation_type::terminal);
            }

            /** @brief The target greets first and then echoes, so the tunnel stands and lost nothing. */
            void expectWorkingTunnel()
            {
                EXPECT_EQ(readWithin(context, socket, targetGreeting.size()), targetGreeting);
                asio::write(socket, asio::buffer(std::string_view{"ping"}));
                EXPECT_EQ(readWithin(context, socket, 4u), "ping");
            }
        };

        class TunnelTests
            : public ::testing::TestWithParam<ProxyKind>
            , protected CoroutineRunner
        {
          protected:
            FakeProxyScript script() const
            {
                return FakeProxyScript{.kind = GetParam()};
            }

            std::expected<void, ProxyError>
            handshakeThrough(FakeProxy const& proxy, ProxyRoute route, std::chrono::milliseconds time = generousTime)
            {
                socket.connect(endpointOf(proxy));
                return run(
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
                return run(connectThrough(socket, std::move(route), std::move(target), Clock::now() + time));
            }
        };

#ifndef _WIN32
        /** @brief The process gets no further descriptor while this lives. */
        class NoMoreDescriptors
        {
          public:
            NoMoreDescriptors()
            {
                EXPECT_EQ(getrlimit(RLIMIT_NOFILE, &saved_), 0);
                const auto lowestFree = dup(STDERR_FILENO);
                EXPECT_GE(lowestFree, 0);
                close(lowestFree);
                auto exhausted = saved_;
                exhausted.rlim_cur = static_cast<rlim_t>(lowestFree);
                EXPECT_EQ(setrlimit(RLIMIT_NOFILE, &exhausted), 0);
            }
            ~NoMoreDescriptors()
            {
                setrlimit(RLIMIT_NOFILE, &saved_);
            }
            NoMoreDescriptors(NoMoreDescriptors const&) = delete;
            NoMoreDescriptors& operator=(NoMoreDescriptors const&) = delete;
            NoMoreDescriptors(NoMoreDescriptors&&) = delete;
            NoMoreDescriptors& operator=(NoMoreDescriptors&&) = delete;

          private:
            rlimit saved_{};
        };
#endif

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
        expectWorkingTunnel();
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
        expectWorkingTunnel();
    }

    TEST_P(TunnelTests, AGreetingAfterTheAnswerArrivesToo)
    {
        auto separate = script();
        separate.greetingWithReply = false;
        FakeProxy proxy{separate};
        ASSERT_TRUE(handshakeThrough(proxy));
        expectWorkingTunnel();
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
        expectWorkingTunnel();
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
        EXPECT_EQ(result.error().kind, ProxyErrorKind::Cancelled) << result.error().message;
    }

    TEST_P(TunnelTests, ACancelThroughTheSlotEndsTheHandshakeWithoutThrowing)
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
                        cancelThroughTheSlot();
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
        expectWorkingTunnel();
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
        EXPECT_NE(target.error().message.find("Could not connect to the proxy"), std::string::npos)
            << target.error().message;
    }

    INSTANTIATE_TEST_SUITE_P(
        BothKinds,
        TunnelTests,
        ::testing::Values(ProxyKind::Socks5, ProxyKind::HttpConnect),
        kindName
    );

    class ConnectTests
        : public ::testing::Test
        , protected CoroutineRunner
    {
      protected:
        LookupGate gate{};

        /** @brief The fake proxy's route under the name proxy.test. */
        static ProxyRoute namedRoute(FakeProxy const& proxy)
        {
            auto route = proxy.route();
            route.host = "proxy.test";
            return route;
        }

        std::expected<Target, ProxyError> connectWith(
            ProxyRoute route,
            Detail::NameLookup lookup,
            std::chrono::milliseconds time = generousTime,
            std::function<bool()> const& until = {},
            std::function<void()> const& action = {}
        )
        {
            return run(
                Detail::connectThrough(
                    socket,
                    std::move(route),
                    {.host = "server.example", .port = 21u},
                    Clock::now() + time,
                    std::move(lookup)
                ),
                until,
                action
            );
        }
    };

    TEST_F(ConnectTests, TheProxysNameIsLookedUp)
    {
        FakeProxy proxy{{.kind = ProxyKind::Socks5}};
        const auto target = connectWith(namedRoute(proxy), lookupOf({{"proxy.test", {endpointOf(proxy)}}}));
        ASSERT_TRUE(target) << target.error().message;
        expectWorkingTunnel();
    }

    TEST_F(ConnectTests, AFailedLookUpIsNoConnection)
    {
        FakeProxy proxy{{.kind = ProxyKind::Socks5}};
        const auto target = connectWith(namedRoute(proxy), lookupOf({}));
        ASSERT_FALSE(target);
        EXPECT_EQ(target.error().kind, ProxyErrorKind::NoConnection);
        EXPECT_NE(target.error().message.find("Looking up the proxy proxy.test"), std::string::npos);
    }

    TEST_F(ConnectTests, ALookUpThatOutlastsTheDeadlineIsGivenUp)
    {
        FakeProxy proxy{{.kind = ProxyKind::Socks5}};
        const auto start = Clock::now();
        const auto target = connectWith(namedRoute(proxy), gate.hangingLookup(), shortTime);
        ASSERT_FALSE(target);
        EXPECT_EQ(target.error().kind, ProxyErrorKind::TimedOut);
        EXPECT_GE(Clock::now() - start, shortTime);
        EXPECT_EQ(proxy.connections(), 0);
    }

    TEST_F(ConnectTests, ACancelThroughTheSlotEndsTheLookUp)
    {
        FakeProxy proxy{{.kind = ProxyKind::Socks5}};
        const auto lookup = gate.hangingLookup(
            [this]
            {
                asio::post(
                    context,
                    [this]
                    {
                        cancelThroughTheSlot();
                    }
                );
            }
        );
        const auto target = connectWith(namedRoute(proxy), lookup);
        ASSERT_FALSE(target);
        EXPECT_EQ(target.error().kind, ProxyErrorKind::Cancelled);
        EXPECT_EQ(proxy.connections(), 0);
    }

    TEST_F(ConnectTests, TheCallersCloseDuringTheTcpConnectEndsItWithoutTryingTheNextAddress)
    {
        FakeProxy proxy{{.kind = ProxyKind::Socks5}};
        FullListener stalled{context};
        const auto target = connectWith(
            namedRoute(proxy),
            lookupOf({{"proxy.test", {stalled.endpoint(), endpointOf(proxy)}}}),
            generousTime,
            [this]
            {
                return socket.is_open();
            },
            [this]
            {
                socket.close();
            }
        );
        ASSERT_FALSE(target);
        EXPECT_EQ(target.error().kind, ProxyErrorKind::Cancelled);
        EXPECT_EQ(proxy.connections(), 0);
        EXPECT_FALSE(socket.is_open());
    }

#ifndef _WIN32
    TEST_F(ConnectTests, ASocketThatCannotBeOpenedIsNoConnectionAndNamesTheReason)
    {
        const auto endpoint = tcp::endpoint{asio::ip::make_address("127.0.0.1"), 9u};
        const auto target = [&]
        {
            const NoMoreDescriptors exhausted{};
            return connectWith(
                {.kind = ProxyKind::Socks5, .host = "proxy.test", .port = endpoint.port()},
                lookupOf({{"proxy.test", {endpoint, endpoint}}})
            );
        }();
        ASSERT_FALSE(target);
        EXPECT_EQ(target.error().kind, ProxyErrorKind::NoConnection) << target.error().message;
        const auto reason = make_error_code(boost::system::errc::too_many_files_open).message();
        EXPECT_NE(target.error().message.find(reason), std::string::npos) << target.error().message;
    }
#endif

    TEST_F(ConnectTests, ACancelThroughTheSlotEndsTheTcpConnect)
    {
        FakeProxy proxy{{.kind = ProxyKind::Socks5}};
        FullListener stalled{context};
        const auto target = connectWith(
            namedRoute(proxy),
            lookupOf({{"proxy.test", {stalled.endpoint(), endpointOf(proxy)}}}),
            generousTime,
            [this]
            {
                return socket.is_open();
            },
            [this]
            {
                cancelThroughTheSlot();
            }
        );
        ASSERT_FALSE(target);
        EXPECT_EQ(target.error().kind, ProxyErrorKind::Cancelled);
        EXPECT_EQ(proxy.connections(), 0);
        EXPECT_FALSE(socket.is_open());
    }

    class LocalNameLookupTests : public ConnectTests
    {
      protected:
        /** @brief Addresses the proxy only gets as requests, so they need not exist. */
        const Detail::Endpoints serverAddresses{
            {asio::ip::make_address("192.0.2.10"), 21u},
            {asio::ip::make_address("2001:db8::10"), 21u},
        };

        std::expected<Target, ProxyError>
        connectLocally(FakeProxy const& proxy, std::chrono::milliseconds time = generousTime)
        {
            auto route = proxy.route();
            route.remoteNameResolution = false;
            return run(
                Detail::connectThrough(
                    socket,
                    route,
                    {.host = "server.test", .port = 21u},
                    Clock::now() + time,
                    lookupOf({{"server.test", serverAddresses}})
                )
            );
        }
    };

    TEST_F(LocalNameLookupTests, EveryAddressIsTriedWhileTheProxyReportsItUnreachable)
    {
        FakeProxy proxy{{.kind = ProxyKind::Socks5, .socksRefusal = 4u, .refusedConnects = 100}};
        const auto result = connectLocally(proxy);
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().kind, ProxyErrorKind::TargetUnreachable);
        const auto requested = proxy.requestedTargets();
        ASSERT_EQ(requested.size(), 2u);
        EXPECT_EQ(requested[0].host, "192.0.2.10");
        EXPECT_EQ(requested[0].addressType, 1);
        EXPECT_EQ(requested[1].host, "2001:db8::10");
        EXPECT_EQ(requested[1].addressType, 4);
        EXPECT_EQ(proxy.connections(), 2);
    }

    TEST_F(LocalNameLookupTests, TheAddressThatWorkedIsReturned)
    {
        FakeProxy proxy{{.kind = ProxyKind::Socks5, .socksRefusal = 4u, .refusedConnects = 1}};
        const auto result = connectLocally(proxy);
        ASSERT_TRUE(result) << result.error().message;
        EXPECT_EQ(result->host, "2001:db8::10");
        expectWorkingTunnel();
    }

    TEST_F(LocalNameLookupTests, AnotherRefusalEndsTheAttempts)
    {
        FakeProxy proxy{{.kind = ProxyKind::Socks5, .socksRefusal = 2u, .refusedConnects = 100}};
        const auto result = connectLocally(proxy);
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().kind, ProxyErrorKind::Refused);
        EXPECT_EQ(proxy.connections(), 1);
    }

    TEST_F(LocalNameLookupTests, AnAddressTypeTheProxyDoesNotTakeLeavesTheNextAddress)
    {
        FakeProxy proxy{{.kind = ProxyKind::Socks5, .socksRefusal = 8u, .refusedConnects = 1}};
        const auto result = connectLocally(proxy);
        ASSERT_TRUE(result) << result.error().message;
        EXPECT_EQ(result->host, "2001:db8::10");
        expectWorkingTunnel();
    }

    TEST_F(LocalNameLookupTests, AnAddressTheProxyNeverReachesLeavesTheNextItsShareOfTheTime)
    {
        const std::chrono::milliseconds time{1000};
        FakeProxy proxy{{.kind = ProxyKind::Socks5, .stalledConnects = 1}};
        const auto start = Clock::now();
        const auto result = connectLocally(proxy, time);
        ASSERT_TRUE(result) << result.error().message;
        EXPECT_EQ(result->host, "2001:db8::10");
        EXPECT_GE(Clock::now() - start, time / 2);
        expectWorkingTunnel();
        EXPECT_EQ(proxy.requestedTargets().size(), 2u);
    }
}
