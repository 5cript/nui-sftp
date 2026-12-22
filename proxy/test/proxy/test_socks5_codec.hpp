#pragma once

#include <proxy/socks5_codec.hpp>

#include <fmt/format.h>
#include <gtest/gtest.h>

#include <initializer_list>

namespace Proxy::Test
{
    namespace Socks5CodecSupport
    {
        inline std::string bytes(std::initializer_list<int> values)
        {
            std::string result{};
            for (const auto value : values)
                result.push_back(static_cast<char>(value));
            return result;
        }

        inline ProxyRoute
        socks5Route(std::optional<std::string> user = std::nullopt, std::optional<std::string> password = std::nullopt)
        {
            ProxyRoute route{};
            route.kind = ProxyKind::Socks5;
            route.host = "proxy";
            route.user = std::move(user);
            route.password = std::move(password);
            return route;
        }

        /**
         * @brief Feeds @p answer as the driver would, never more than bytesWanted(), at most @p chunk bytes per read.
         *        Returns what was left unread.
         */
        inline std::string feedAll(Socks5Codec& codec, std::string answer, std::size_t chunk = 4096u)
        {
            while (!codec.result() && !answer.empty())
            {
                const auto take = std::min({codec.bytesWanted(), chunk, answer.size()});
                codec.feed(std::string_view{answer}.substr(0, take));
                answer.erase(0, take);
            }
            return answer;
        }

        inline const auto noAuthentication = bytes({5, 0});
        /** @brief Dante's success answer, recorded through the spike. */
        inline const auto danteSuccess = bytes({5, 0, 0, 1, 0xac, 0x13, 0x00, 0x03, 0xe7, 0x1a});
    }

    using namespace Socks5CodecSupport;

    TEST(Socks5CodecTests, WithoutUserOnlyNoAuthenticationIsOffered)
    {
        auto codec = Socks5Codec::open(socks5Route(), {.host = "server", .port = 22u});
        ASSERT_TRUE(codec);
        EXPECT_EQ(codec->takeOutput(), bytes({5, 1, 0}));
        EXPECT_EQ(codec->takeOutput(), "");
        EXPECT_EQ(codec->bytesWanted(), 2u);
    }

    TEST(Socks5CodecTests, WithAUserNoAuthenticationAndUserAndPasswordAreOffered)
    {
        auto codec = Socks5Codec::open(socks5Route("me", "secret"), {.host = "server", .port = 22u});
        ASSERT_TRUE(codec);
        EXPECT_EQ(codec->takeOutput(), bytes({5, 2, 0, 2}));
    }

    TEST(Socks5CodecTests, ANameGoesToTheProxyWithItsPortInNetworkOrder)
    {
        auto codec = Socks5Codec::open(socks5Route(), {.host = "server.example", .port = 0x1234u});
        ASSERT_TRUE(codec);
        codec->takeOutput();
        codec->feed(noAuthentication);
        EXPECT_EQ(codec->takeOutput(), bytes({5, 1, 0, 3, 14}) + "server.example" + bytes({0x12, 0x34}));
        EXPECT_EQ(codec->bytesWanted(), 4u);
    }

    TEST(Socks5CodecTests, AddressesGoAsAddresses)
    {
        auto ipv4 = Socks5Codec::open(socks5Route(), {.host = "192.0.2.5", .port = 21u});
        ASSERT_TRUE(ipv4);
        ipv4->takeOutput();
        ipv4->feed(noAuthentication);
        EXPECT_EQ(ipv4->takeOutput(), bytes({5, 1, 0, 1, 192, 0, 2, 5, 0, 21}));

        auto ipv6 = Socks5Codec::open(socks5Route(), {.host = "2001:db8::1", .port = 22u});
        ASSERT_TRUE(ipv6);
        ipv6->takeOutput();
        ipv6->feed(noAuthentication);
        EXPECT_EQ(
            ipv6->takeOutput(), bytes({5, 1, 0, 4, 0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 22})
        );
    }

    TEST(Socks5CodecTests, AnAddressGoesAsAddressAlsoWhenNamesAreLookedUpLocally)
    {
        auto local = socks5Route();
        local.remoteNameResolution = false;
        auto codec = Socks5Codec::open(local, {.host = "192.0.2.5", .port = 21u});
        ASSERT_TRUE(codec);
    }

    TEST(Socks5CodecTests, WhatSocks5CannotCarryIsRefusedBeforeAnythingIsSent)
    {
        auto local = socks5Route();
        local.remoteNameResolution = false;
        const auto name = Socks5Codec::open(local, {.host = "server", .port = 22u});
        ASSERT_FALSE(name);
        EXPECT_EQ(name.error().kind, ProxyErrorKind::InvalidRequest);

        EXPECT_FALSE(Socks5Codec::open(socks5Route(), {.host = std::string(256u, 'a'), .port = 22u}));
        EXPECT_TRUE(Socks5Codec::open(socks5Route(), {.host = std::string(255u, 'a'), .port = 22u}));
        EXPECT_FALSE(Socks5Codec::open(socks5Route(), {.host = "", .port = 22u}));
        EXPECT_FALSE(Socks5Codec::open(socks5Route(std::string(256u, 'u'), "p"), {.host = "server", .port = 22u}));
        EXPECT_FALSE(Socks5Codec::open(socks5Route("u", std::string(256u, 'p')), {.host = "server", .port = 22u}));
    }

    TEST(Socks5CodecTests, TheLoginGoesOutWhenTheProxyChoosesIt)
    {
        auto codec = Socks5Codec::open(socks5Route("me", "secret"), {.host = "server", .port = 22u});
        ASSERT_TRUE(codec);
        codec->takeOutput();
        codec->feed(bytes({5, 2}));
        EXPECT_EQ(codec->takeOutput(), bytes({1, 2}) + "me" + bytes({6}) + "secret");
        EXPECT_EQ(codec->bytesWanted(), 2u);
        codec->feed(bytes({1, 0}));
        EXPECT_EQ(codec->takeOutput(), bytes({5, 1, 0, 3, 6}) + "server" + bytes({0, 22}));
        EXPECT_EQ(feedAll(*codec, danteSuccess), "");
        ASSERT_TRUE(codec->result());
        EXPECT_TRUE(*codec->result());
    }

    TEST(Socks5CodecTests, AUserWithoutPasswordSendsAnEmptyOne)
    {
        auto codec = Socks5Codec::open(socks5Route("me"), {.host = "server", .port = 22u});
        ASSERT_TRUE(codec);
        codec->takeOutput();
        codec->feed(bytes({5, 2}));
        EXPECT_EQ(codec->takeOutput(), bytes({1, 2}) + "me" + bytes({0}));
    }

    TEST(Socks5CodecTests, AProxyThatNeedsNoLoginIsNotSentOne)
    {
        auto codec = Socks5Codec::open(socks5Route("me", "secret"), {.host = "server", .port = 22u});
        ASSERT_TRUE(codec);
        codec->takeOutput();
        codec->feed(noAuthentication);
        EXPECT_EQ(codec->takeOutput(), bytes({5, 1, 0, 3, 6}) + "server" + bytes({0, 22}));
    }

    TEST(Socks5CodecTests, ARefusedLoginIsAnAuthenticationFailure)
    {
        auto codec = Socks5Codec::open(socks5Route("me", "wrong"), {.host = "server", .port = 22u});
        ASSERT_TRUE(codec);
        codec->takeOutput();
        codec->feed(bytes({5, 2}));
        codec->takeOutput();
        codec->feed(bytes({1, 1}));
        ASSERT_TRUE(codec->result());
        EXPECT_EQ(codec->result()->error().kind, ProxyErrorKind::AuthenticationFailed);
        EXPECT_EQ(codec->bytesWanted(), 0u);
        EXPECT_EQ(codec->takeOutput(), "");
    }

    TEST(Socks5CodecTests, NoAcceptableMethodMeansAUserIsRequiredWhenNoneWasGiven)
    {
        auto withoutUser = Socks5Codec::open(socks5Route(), {.host = "server", .port = 22u});
        ASSERT_TRUE(withoutUser);
        withoutUser->feed(bytes({5, 0xff}));
        ASSERT_TRUE(withoutUser->result());
        EXPECT_EQ(withoutUser->result()->error().kind, ProxyErrorKind::UserRequired);

        auto withUser = Socks5Codec::open(socks5Route("me", "secret"), {.host = "server", .port = 22u});
        ASSERT_TRUE(withUser);
        withUser->feed(bytes({5, 0xff}));
        ASSERT_TRUE(withUser->result());
        EXPECT_EQ(withUser->result()->error().kind, ProxyErrorKind::Refused);
    }

    TEST(Socks5CodecTests, AnswersOutsideTheProtocolAreMalformed)
    {
        const auto kindAfter = [](std::optional<std::string> user, std::string const& answer)
        {
            auto codec = Socks5Codec::open(socks5Route(std::move(user), "p"), {.host = "server", .port = 22u});
            feedAll(*codec, answer);
            return codec->result() ? std::optional{codec->result()->error().kind} : std::nullopt;
        };
        EXPECT_EQ(kindAfter(std::nullopt, bytes({4, 0})), ProxyErrorKind::MalformedReply);
        EXPECT_EQ(kindAfter(std::nullopt, bytes({5, 2})), ProxyErrorKind::MalformedReply);
        EXPECT_EQ(kindAfter(std::nullopt, bytes({5, 1})), ProxyErrorKind::MalformedReply);
        EXPECT_EQ(kindAfter(std::nullopt, noAuthentication + bytes({4, 0, 0, 1})), ProxyErrorKind::MalformedReply);
        EXPECT_EQ(kindAfter(std::nullopt, noAuthentication + bytes({5, 0, 0, 2})), ProxyErrorKind::MalformedReply);
    }

    TEST(Socks5CodecTests, ASocks4AnswerSaysSo)
    {
        for (const auto reply : {0x5a, 0x5b, 0x5d})
        {
            auto codec = Socks5Codec::open(socks5Route(), {.host = "server", .port = 22u});
            codec->feed(bytes({0, reply}));
            ASSERT_TRUE(codec->result());
            EXPECT_EQ(codec->result()->error().kind, ProxyErrorKind::MalformedReply);
            EXPECT_NE(codec->result()->error().message.find("SOCKS4"), std::string::npos) << reply;
        }
        auto other = Socks5Codec::open(socks5Route(), {.host = "server", .port = 22u});
        other->feed(bytes({0, 1}));
        ASSERT_TRUE(other->result());
        EXPECT_EQ(other->result()->error().message.find("SOCKS4"), std::string::npos);
    }

    TEST(Socks5CodecTests, EveryReplyCodeHasItsKind)
    {
        const std::pair<int, ProxyErrorKind> expected[] = {
            {1, ProxyErrorKind::Refused},
            {2, ProxyErrorKind::Refused},
            {3, ProxyErrorKind::TargetUnreachable},
            {4, ProxyErrorKind::TargetUnreachable},
            {5, ProxyErrorKind::TargetUnreachable},
            {6, ProxyErrorKind::TargetUnreachable},
            {7, ProxyErrorKind::Refused},
            {8, ProxyErrorKind::TargetUnreachable},
            {9, ProxyErrorKind::Refused},
            {0xff, ProxyErrorKind::Refused},
        };
        for (auto const& [code, kind] : expected)
        {
            auto codec = Socks5Codec::open(socks5Route(), {.host = "server", .port = 22u});
            feedAll(*codec, noAuthentication + bytes({5, code, 0, 1}));
            ASSERT_TRUE(codec->result()) << code;
            EXPECT_EQ(codec->result()->error().kind, kind) << code;
            EXPECT_NE(codec->result()->error().message.find(fmt::format("({})", code)), std::string::npos) << code;
        }
    }

    TEST(Socks5CodecTests, DanteRefusalsAsRecorded)
    {
        // Rule "block", answered with the name the client sent (spike Q5).
        auto blocked = Socks5Codec::open(socks5Route(), {.host = "proxy-spike-ftp-vsftpd", .port = 9u});
        feedAll(*blocked, noAuthentication + bytes({5, 2, 0, 3, 0x16}) + "proxy-spike-ftp-vsftpd" + bytes({0, 9}));
        ASSERT_TRUE(blocked->result());
        EXPECT_EQ(blocked->result()->error().kind, ProxyErrorKind::Refused);

        auto unknown = Socks5Codec::open(socks5Route(), {.host = "nosuchhost.invalid", .port = 21u});
        feedAll(*unknown, noAuthentication + bytes({5, 4, 0, 3, 0x12}) + "nosuchhost.invalid" + bytes({0, 0x15}));
        ASSERT_TRUE(unknown->result());
        EXPECT_EQ(unknown->result()->error().kind, ProxyErrorKind::TargetUnreachable);

        auto timedOut = Socks5Codec::open(socks5Route(), {.host = "192.0.2.1", .port = 21u});
        feedAll(*timedOut, noAuthentication + bytes({5, 6, 0, 1, 0, 0, 0, 0, 0, 0}));
        ASSERT_TRUE(timedOut->result());
        EXPECT_EQ(timedOut->result()->error().kind, ProxyErrorKind::TargetUnreachable);
    }

    TEST(Socks5CodecTests, EveryAddressTypeOfTheAnswerIsTakenExactlyAndTheTargetsBytesStay)
    {
        const std::string answers[] = {
            danteSuccess,
            bytes({5, 0, 0, 4, 0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 22}),
            bytes({5, 0, 0, 3, 5}) + "proxy" + bytes({0x04, 0x38}),
            bytes({5, 0, 0, 3, 0, 0x04, 0x38}),
        };
        const std::string greeting = "220 (vsFTPd 3.0.5)\r\n";
        for (auto const& answer : answers)
        {
            auto codec = Socks5Codec::open(socks5Route(), {.host = "server", .port = 21u});
            EXPECT_EQ(feedAll(*codec, noAuthentication + answer + greeting), greeting);
            ASSERT_TRUE(codec->result());
            EXPECT_TRUE(*codec->result());
            EXPECT_EQ(codec->bytesWanted(), 0u);
        }
    }

    TEST(Socks5CodecTests, AnswersSplitAtEveryByteGiveTheSameResult)
    {
        const auto exchange = bytes({5, 2}) + bytes({1, 0}) + danteSuccess + std::string{"SSH-2.0-x\r\n"};
        for (std::size_t chunk = 1u; chunk <= exchange.size(); ++chunk)
        {
            auto codec = Socks5Codec::open(socks5Route("me", "secret"), {.host = "server", .port = 22u});
            EXPECT_EQ(feedAll(*codec, exchange, chunk), "SSH-2.0-x\r\n") << chunk;
            ASSERT_TRUE(codec->result()) << chunk;
            EXPECT_TRUE(*codec->result()) << chunk;
        }
    }

    TEST(Socks5CodecTests, FeedingMoreThanWantedTakesOnlyWhatIsWanted)
    {
        auto codec = Socks5Codec::open(socks5Route(), {.host = "server", .port = 22u});
        codec->feed(noAuthentication + "extra");
        EXPECT_EQ(codec->bytesWanted(), 4u);
        EXPECT_FALSE(codec->result());
    }
}
