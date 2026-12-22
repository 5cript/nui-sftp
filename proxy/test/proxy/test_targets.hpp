#pragma once

#include <proxy/targets.hpp>

#include <gtest/gtest.h>

namespace Proxy::Test
{
    TEST(TargetsTests, OnlySocks5WithoutRemoteResolutionLooksUpANameLocally)
    {
        const ProxyRoute local{.kind = ProxyKind::Socks5, .host = "proxy", .remoteNameResolution = false};
        EXPECT_TRUE(looksUpLocally(local, "server.test"));
        EXPECT_FALSE(looksUpLocally(local, "192.0.2.10"));
        EXPECT_FALSE(looksUpLocally(local, "2001:db8::10"));
        EXPECT_FALSE(looksUpLocally({.kind = ProxyKind::Socks5, .host = "proxy"}, "server.test"));
        EXPECT_FALSE(
            looksUpLocally({.kind = ProxyKind::HttpConnect, .host = "proxy", .remoteNameResolution = false}, "server")
        );
    }

    TEST(TargetsTests, EachTargetLeftGetsItsShareOfTheTimeLeft)
    {
        const auto deadline = Clock::now() + std::chrono::seconds{10};
        EXPECT_LE(handshakeEnd(deadline, 1u), deadline);
        EXPECT_GT(handshakeEnd(deadline, 1u), deadline - std::chrono::seconds{1});
        EXPECT_LE(handshakeEnd(deadline, 2u), Clock::now() + std::chrono::seconds{5});
        EXPECT_GT(handshakeEnd(deadline, 2u), Clock::now() + std::chrono::seconds{4});
        const auto past = Clock::now() - std::chrono::seconds{1};
        EXPECT_LE(handshakeEnd(past, 3u), Clock::now());
    }

    TEST(TargetsTests, AnUnreachableTargetOrAShareThatRanOutLeavesTheNextTargetBeforeTheDeadline)
    {
        const auto later = Clock::now() + std::chrono::seconds{10};
        const auto past = Clock::now() - std::chrono::seconds{1};
        EXPECT_TRUE(triesNextTarget({.kind = ProxyErrorKind::TargetUnreachable}, later));
        EXPECT_TRUE(triesNextTarget({.kind = ProxyErrorKind::TimedOut}, later));
        EXPECT_FALSE(triesNextTarget({.kind = ProxyErrorKind::TargetUnreachable}, past));
        for (
            const auto kind :
            {ProxyErrorKind::NoConnection,
                ProxyErrorKind::UserRequired,
                ProxyErrorKind::AuthenticationFailed,
                ProxyErrorKind::Refused,
                ProxyErrorKind::MalformedReply,
                ProxyErrorKind::InvalidRequest,
                ProxyErrorKind::Cancelled}
        )
            EXPECT_FALSE(triesNextTarget({.kind = kind}, later)) << static_cast<int>(kind);
    }
}
