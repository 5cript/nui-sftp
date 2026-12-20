#pragma once

#include "support/connect_support.hpp"
#include "support/fake_proxy.hpp"

#include <proxy/tunnel.hpp>

#include <boost/asio/io_context.hpp>
#include <gtest/gtest.h>

namespace Proxy::Test
{
    TEST(BlockingTunnelTests, TheReleasedSocketLeadsToTheTarget)
    {
        FakeProxy proxy{{.kind = ProxyKind::HttpConnect}};
        auto tunnel =
            connectThroughBlocking(proxy.route(), {.host = "server.example", .port = 22u}, std::chrono::seconds{10});
        ASSERT_TRUE(tunnel) << tunnel.error().message;
        EXPECT_EQ(tunnel->target.host, "server.example");

        boost::asio::io_context context{1};
        boost::asio::ip::tcp::socket socket{context};
        socket.assign(boost::asio::ip::tcp::v4(), tunnel->socket);
        EXPECT_EQ(readWithin(context, socket, targetGreeting.size()), targetGreeting);
    }

    TEST(BlockingTunnelTests, ItReturnsAtItsTimeout)
    {
        FakeProxy proxy{{.kind = ProxyKind::Socks5, .stall = true}};
        const auto start = Clock::now();
        const auto tunnel = connectThroughBlocking(
            proxy.route(), {.host = "server.example", .port = 22u}, std::chrono::milliseconds{200}
        );
        ASSERT_FALSE(tunnel);
        EXPECT_EQ(tunnel.error().kind, ProxyErrorKind::TimedOut);
        EXPECT_GE(Clock::now() - start, std::chrono::milliseconds{200});
    }

    TEST(BlockingTunnelTests, ItReturnsAtItsTimeoutAlsoWhileALookUpHangs)
    {
        FakeProxy proxy{{.kind = ProxyKind::Socks5}};
        LookupGate gate{};
        auto route = proxy.route();
        route.host = "proxy.test";
        const auto start = Clock::now();
        const auto tunnel = Detail::connectThroughBlocking(
            route, {.host = "server.example", .port = 22u}, std::chrono::milliseconds{200}, gate.hangingLookup()
        );
        ASSERT_FALSE(tunnel);
        EXPECT_EQ(tunnel.error().kind, ProxyErrorKind::TimedOut);
        EXPECT_GE(Clock::now() - start, std::chrono::milliseconds{200});
    }

    TEST(BlockingTunnelTests, AFailureComesBackWithItsKind)
    {
        FakeProxy proxy{{.kind = ProxyKind::Socks5, .login = FakeLogin{.user = "me", .password = "secret"}}};
        const auto tunnel =
            connectThroughBlocking(proxy.route(), {.host = "server.example", .port = 22u}, std::chrono::seconds{10});
        ASSERT_FALSE(tunnel);
        EXPECT_EQ(tunnel.error().kind, ProxyErrorKind::UserRequired);
    }

    TEST(BlockingTunnelTests, HandlesAboveSixteenBitsAreRefused)
    {
        EXPECT_FALSE(Detail::refusalOfHandle(0u));
        EXPECT_FALSE(Detail::refusalOfHandle(0xffffu));
        const auto refusal = Detail::refusalOfHandle(0x10000u);
        ASSERT_TRUE(refusal);
        EXPECT_EQ(refusal->kind, ProxyErrorKind::NoConnection);
        EXPECT_NE(refusal->message.find("65536"), std::string::npos);
    }
}
