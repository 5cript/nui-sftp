#pragma once

#include <proxy/http_connect_codec.hpp>

#include <gtest/gtest.h>

namespace Proxy::Test
{
    namespace HttpConnectCodecSupport
    {
        inline ProxyRoute
        httpRoute(std::optional<std::string> user = std::nullopt, std::optional<std::string> password = std::nullopt)
        {
            ProxyRoute route{};
            route.kind = ProxyKind::HttpConnect;
            route.host = "proxy";
            route.user = std::move(user);
            route.password = std::move(password);
            return route;
        }

        /**
         * @brief Drives the codec like the peeking driver over @p stream, each peek seeing at most @p window bytes.
         *        Returns what was left in the stream.
         */
        inline std::string consumeAll(HttpConnectCodec& codec, std::string stream, std::size_t window = 4096u)
        {
            while (!codec.result() && !stream.empty())
            {
                const auto taken = codec.consume(std::string_view{stream}.substr(0, window));
                stream.erase(0, taken);
            }
            return stream;
        }

        inline std::optional<ProxyErrorKind>
        errorAfter(std::string const& answer, std::optional<std::string> user = std::nullopt)
        {
            auto codec = HttpConnectCodec::open(httpRoute(std::move(user), "p"), {.host = "server", .port = 21u});
            consumeAll(*codec, answer);
            if (!codec->result() || *codec->result())
                return std::nullopt;
            return codec->result()->error().kind;
        }

        inline constexpr std::string_view squidSuccess = "HTTP/1.1 200 Connection established\r\n\r\n";
        inline constexpr std::string_view tinyproxySuccess =
            "HTTP/1.1 200 Connection established\r\nProxy-agent: tinyproxy\r\n\r\n";
        inline constexpr std::string_view squidForbidden =
            "HTTP/1.1 403 Forbidden\r\nServer: squid/7.6-VCS\r\nMime-Version: 1.0\r\nDate: Sun, 20 Dec 2026 15:40:15 "
            "GMT\r\n"
            "Content-Type: text/html;charset=utf-8\r\nContent-Length: 3073\r\nX-Squid-Error: ERR_ACCESS_DENIED 0\r\n"
            "Vary: Accept-Language\r\nContent-Language: en\r\nCache-Status: addfeb81acfd\r\n"
            "Via: 1.1 addfeb81acfd (squid/7.6-VCS)\r\nConnection: keep-alive\r\n\r\n";
        inline constexpr std::string_view squidUnreachable =
            "HTTP/1.1 503 Service Unavailable\r\nServer: squid/7.6-VCS\r\nX-Squid-Error: ERR_CONNECT_FAIL 111\r\n\r\n";
        inline constexpr std::string_view tinyproxyAuthentication =
            "HTTP/1.0 407 Proxy Authentication Required\r\n"
            "Server: tinyproxy\r\nContent-Type: text/html\r\n\r\n";
    }

    using namespace HttpConnectCodecSupport;

    TEST(HttpConnectCodecTests, TheRequestNamesTheTargetTwice)
    {
        auto codec = HttpConnectCodec::open(httpRoute(), {.host = "server.example", .port = 21u});
        ASSERT_TRUE(codec);
        EXPECT_EQ(codec->takeOutput(), "CONNECT server.example:21 HTTP/1.1\r\nHost: server.example:21\r\n\r\n");
        EXPECT_EQ(codec->takeOutput(), "");
    }

    TEST(HttpConnectCodecTests, Ipv6TargetsAreInBrackets)
    {
        auto codec = HttpConnectCodec::open(httpRoute(), {.host = "2001:db8::1", .port = 22u});
        ASSERT_TRUE(codec);
        EXPECT_EQ(codec->takeOutput(), "CONNECT [2001:db8::1]:22 HTTP/1.1\r\nHost: [2001:db8::1]:22\r\n\r\n");
    }

    TEST(HttpConnectCodecTests, AUserGoesAsBasicAuthentication)
    {
        auto codec = HttpConnectCodec::open(httpRoute("Aladdin", "open sesame"), {.host = "server", .port = 21u});
        ASSERT_TRUE(codec);
        EXPECT_EQ(
            codec->takeOutput(),
            "CONNECT server:21 HTTP/1.1\r\nHost: server:21\r\nProxy-Authorization: Basic "
            "QWxhZGRpbjpvcGVuIHNlc2FtZQ==\r\n\r\n"
        );
        auto withoutPassword = HttpConnectCodec::open(httpRoute("ab"), {.host = "server", .port = 21u});
        EXPECT_NE(withoutPassword->takeOutput().find("Basic YWI6\r\n"), std::string::npos);
        auto twoBytes = HttpConnectCodec::open(httpRoute("a", "b"), {.host = "server", .port = 21u});
        EXPECT_NE(twoBytes->takeOutput().find("Basic YTpi\r\n"), std::string::npos);
    }

    TEST(HttpConnectCodecTests, WhatCannotGoIntoTheRequestIsRefused)
    {
        EXPECT_EQ(
            HttpConnectCodec::open(httpRoute("a:b", "p"), {.host = "server", .port = 21u}).error().kind,
            ProxyErrorKind::InvalidRequest
        );
        EXPECT_EQ(
            HttpConnectCodec::open(httpRoute(), {.host = "server\r\nX: y", .port = 21u}).error().kind,
            ProxyErrorKind::InvalidRequest
        );
        EXPECT_EQ(
            HttpConnectCodec::open(httpRoute(), {.host = "", .port = 21u}).error().kind, ProxyErrorKind::InvalidRequest
        );
    }

    TEST(HttpConnectCodecTests, RecordedSuccessesLeaveTheTargetsBytes)
    {
        const std::string greeting = "220 ProFTPD Server ready.\r\n";
        for (const auto answer : {squidSuccess, tinyproxySuccess, std::string_view{"HTTP/1.0 200 OK\r\n\r\n"}})
        {
            auto codec = HttpConnectCodec::open(httpRoute(), {.host = "server", .port = 21u});
            EXPECT_EQ(consumeAll(*codec, std::string{answer} + greeting), greeting) << answer;
            ASSERT_TRUE(codec->result());
            EXPECT_TRUE(*codec->result());
            EXPECT_EQ(codec->consume(greeting), 0u);
        }
    }

    TEST(HttpConnectCodecTests, AnswersSplitAtEveryByteGiveTheSameResult)
    {
        const std::string stream = std::string{tinyproxySuccess} + "SSH-2.0-x\r\n";
        for (std::size_t window = 1u; window <= stream.size(); ++window)
        {
            auto codec = HttpConnectCodec::open(httpRoute(), {.host = "server", .port = 22u});
            EXPECT_EQ(consumeAll(*codec, stream, window), "SSH-2.0-x\r\n") << window;
            ASSERT_TRUE(codec->result()) << window;
            EXPECT_TRUE(*codec->result()) << window;
        }
    }

    TEST(HttpConnectCodecTests, AnEndThatLooksStartedTwiceIsStillFound)
    {
        auto codec = HttpConnectCodec::open(httpRoute(), {.host = "server", .port = 22u});
        EXPECT_EQ(consumeAll(*codec, "HTTP/1.1 200 OK\r\nX: \r\r\n\r\n\r\nrest", 3u), "\r\nrest");
        ASSERT_TRUE(codec->result());
        EXPECT_TRUE(*codec->result());
    }

    TEST(HttpConnectCodecTests, LinesMayEndInABareLineFeed)
    {
        const std::string greeting = "220 ready\r\n";
        for (
            const auto answer : {
                std::string_view{"HTTP/1.1 200 OK\n\n"},
                std::string_view{"HTTP/1.0 200 OK\nProxy-agent: x\n\r\n"},
                std::string_view{"HTTP/1.1 200 OK\r\nProxy-agent: x\n\n"},
            }
        )
        {
            for (std::size_t window = 1u; window <= answer.size(); ++window)
            {
                auto codec = HttpConnectCodec::open(httpRoute(), {.host = "server", .port = 21u});
                EXPECT_EQ(consumeAll(*codec, std::string{answer} + greeting, window), greeting) << answer;
                ASSERT_TRUE(codec->result());
                EXPECT_TRUE(*codec->result());
            }
        }
        auto refused = HttpConnectCodec::open(httpRoute(), {.host = "server", .port = 21u});
        consumeAll(*refused, "HTTP/1.1 403 Forbidden\nServer: x\n\n");
        ASSERT_TRUE(refused->result());
        EXPECT_NE(refused->result()->error().message.find("\"HTTP/1.1 403 Forbidden\""), std::string::npos)
            << refused->result()->error().message;
    }

    TEST(HttpConnectCodecTests, A407MeansAUserIsRequiredOrTheLoginFailed)
    {
        EXPECT_EQ(errorAfter(std::string{tinyproxyAuthentication}), ProxyErrorKind::UserRequired);
        EXPECT_EQ(errorAfter(std::string{tinyproxyAuthentication}, "me"), ProxyErrorKind::AuthenticationFailed);
        EXPECT_EQ(
            errorAfter("HTTP/1.1 407 Proxy Authentication Required\r\n\r\n", "me"), ProxyErrorKind::AuthenticationFailed
        );
    }

    TEST(HttpConnectCodecTests, OtherStatusesAreRefusalsQuotingTheStatusLine)
    {
        auto codec = HttpConnectCodec::open(httpRoute(), {.host = "server", .port = 9u});
        consumeAll(*codec, std::string{squidForbidden} + "<html>body</html>");
        ASSERT_TRUE(codec->result());
        EXPECT_EQ(codec->result()->error().kind, ProxyErrorKind::Refused);
        EXPECT_NE(codec->result()->error().message.find("HTTP/1.1 403 Forbidden"), std::string::npos);
        EXPECT_EQ(errorAfter(std::string{squidUnreachable}), ProxyErrorKind::Refused);
        EXPECT_EQ(errorAfter("HTTP/1.1 500 Unable to connect\r\n\r\n"), ProxyErrorKind::Refused);
        EXPECT_EQ(errorAfter("HTTP/1.1 301 Moved\r\n\r\n"), ProxyErrorKind::Refused);
    }

    TEST(HttpConnectCodecTests, StatusLinesOutsideHttp1AreMalformed)
    {
        EXPECT_EQ(errorAfter("SSH-2.0-OpenSSH\r\n\r\n"), ProxyErrorKind::MalformedReply);
        EXPECT_EQ(errorAfter("HTTP/2 200\r\n\r\n"), ProxyErrorKind::MalformedReply);
        EXPECT_EQ(errorAfter("HTTP/1.1 20 OK\r\n\r\n"), ProxyErrorKind::MalformedReply);
        EXPECT_EQ(errorAfter("HTTP/1.1 2000 OK\r\n\r\n"), ProxyErrorKind::MalformedReply);
        EXPECT_EQ(errorAfter("HTTP/1.1  200 OK\r\n\r\n"), ProxyErrorKind::MalformedReply);
        EXPECT_EQ(errorAfter("\r\n\r\n"), ProxyErrorKind::MalformedReply);
        EXPECT_EQ(errorAfter("HTTP/1.1 200\r\n\r\n"), std::nullopt);
    }

    TEST(HttpConnectCodecTests, AMalformedStatusLineIsQuotedPrintably)
    {
        auto codec = HttpConnectCodec::open(httpRoute(), {.host = "server", .port = 21u});
        consumeAll(*codec, std::string{"\x01\x02junk"} + "\r\n\r\n");
        ASSERT_TRUE(codec->result());
        EXPECT_NE(codec->result()->error().message.find("??junk"), std::string::npos)
            << codec->result()->error().message;
    }

    TEST(HttpConnectCodecTests, AHeadWithoutEndIsMalformedOnceItIsTooLong)
    {
        auto codec = HttpConnectCodec::open(httpRoute(), {.host = "server", .port = 21u});
        const std::string endless = "HTTP/1.1 200 OK\r\n" + std::string(HttpConnectCodec::longestHead, 'x');
        consumeAll(*codec, endless, 1000u);
        ASSERT_TRUE(codec->result());
        EXPECT_EQ(codec->result()->error().kind, ProxyErrorKind::MalformedReply);
    }
}
