#pragma once

#include <proxy/environment_url.hpp>

#include <utility/localized_message.hpp>

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace Proxy::Test
{
    TEST(EnvironmentUrlTests, SchemesDecideKindAndNameLookup)
    {
        const auto socks5 = parseProxyUrl("socks5://proxy:1080", "ALL_PROXY");
        ASSERT_TRUE(socks5);
        EXPECT_EQ(socks5->kind, ProxyKind::Socks5);
        EXPECT_FALSE(socks5->remoteNameResolution);

        const auto socks5h = parseProxyUrl("socks5h://proxy", "ALL_PROXY");
        ASSERT_TRUE(socks5h);
        EXPECT_EQ(socks5h->kind, ProxyKind::Socks5);
        EXPECT_TRUE(socks5h->remoteNameResolution);

        const auto socks = parseProxyUrl("socks://proxy", "ALL_PROXY");
        ASSERT_TRUE(socks);
        EXPECT_EQ(socks->kind, ProxyKind::Socks5);
        EXPECT_FALSE(socks->remoteNameResolution);

        const auto http = parseProxyUrl("http://proxy:3128", "ftp_proxy");
        ASSERT_TRUE(http);
        EXPECT_EQ(http->kind, ProxyKind::HttpConnect);
        EXPECT_TRUE(http->remoteNameResolution);
        EXPECT_EQ(http->port, 3128u);
        EXPECT_EQ(http->source, "ftp_proxy");
    }

    TEST(EnvironmentUrlTests, AValueWithoutSchemeIsHttpAndWithoutPortTakes1080)
    {
        const auto route = parseProxyUrl("proxy.example.com", "ALL_PROXY");
        ASSERT_TRUE(route);
        EXPECT_EQ(route->kind, ProxyKind::HttpConnect);
        EXPECT_EQ(route->host, "proxy.example.com");
        EXPECT_EQ(route->port, 1080u);
        EXPECT_FALSE(route->user);
        EXPECT_FALSE(route->password);
    }

    TEST(EnvironmentUrlTests, SchemeCaseAndATrailingPathDoNotMatter)
    {
        const auto route = parseProxyUrl("SOCKS5H://proxy:9050/", "all_proxy");
        ASSERT_TRUE(route);
        EXPECT_EQ(route->kind, ProxyKind::Socks5);
        EXPECT_TRUE(route->remoteNameResolution);
        EXPECT_EQ(route->host, "proxy");
        EXPECT_EQ(route->port, 9050u);
    }

    TEST(EnvironmentUrlTests, Ipv6LiteralsAreInBrackets)
    {
        const auto withPort = parseProxyUrl("socks5://[2001:db8::1]:1081", "ALL_PROXY");
        ASSERT_TRUE(withPort);
        EXPECT_EQ(withPort->host, "2001:db8::1");
        EXPECT_EQ(withPort->port, 1081u);

        const auto withoutPort = parseProxyUrl("http://[::1]", "ALL_PROXY");
        ASSERT_TRUE(withoutPort);
        EXPECT_EQ(withoutPort->host, "::1");
        EXPECT_EQ(withoutPort->port, 1080u);

        EXPECT_FALSE(parseProxyUrl("http://[::1", "ALL_PROXY"));
        EXPECT_FALSE(parseProxyUrl("http://[::1]x", "ALL_PROXY"));
    }

    TEST(EnvironmentUrlTests, CredentialsArePercentDecoded)
    {
        const auto route = parseProxyUrl("socks5h://me%40work:p%3Ass%2fw%25rd@proxy:1080", "ALL_PROXY");
        ASSERT_TRUE(route);
        EXPECT_EQ(route->user, "me@work");
        EXPECT_EQ(route->password, "p:ss/w%rd");
        EXPECT_EQ(route->host, "proxy");
    }

    TEST(EnvironmentUrlTests, AUserWithoutPasswordHasNoPassword)
    {
        const auto route = parseProxyUrl("http://me@proxy", "ALL_PROXY");
        ASSERT_TRUE(route);
        EXPECT_EQ(route->user, "me");
        EXPECT_FALSE(route->password);

        const auto emptyPassword = parseProxyUrl("http://me:@proxy", "ALL_PROXY");
        ASSERT_TRUE(emptyPassword);
        EXPECT_EQ(emptyPassword->password, "");
    }

    TEST(EnvironmentUrlTests, BrokenPercentEncodingIsRefusedWithoutShowingTheCredentials)
    {
        const auto user = parseProxyUrl("http://secretuser%4@proxy", "ALL_PROXY");
        ASSERT_FALSE(user);
        EXPECT_EQ(user.error().toString().find("secretuser"), std::string::npos);

        const auto password = parseProxyUrl("http://me:secret%zz@proxy", "ALL_PROXY");
        ASSERT_FALSE(password);
        EXPECT_EQ(password.error().toString().find("secret"), std::string::npos);
    }

    TEST(EnvironmentUrlTests, UnsupportedSchemesNameTheVariableAndTheWayOut)
    {
        for (auto const* value : {"socks4://proxy", "socks4a://proxy", "https://proxy", "ftp://proxy"})
        {
            const auto route = parseProxyUrl(value, "ALL_PROXY");
            ASSERT_FALSE(route) << value;
            EXPECT_NE(route.error().toString().find("ALL_PROXY"), std::string::npos) << route.error().toString();
            EXPECT_NE(route.error().toString().find("No proxy"), std::string::npos) << route.error().toString();
        }
    }

    TEST(EnvironmentUrlTests, AMissingHostOrABadPortIsRefused)
    {
        EXPECT_FALSE(parseProxyUrl("socks5://", "ALL_PROXY"));
        EXPECT_FALSE(parseProxyUrl("socks5://:1080", "ALL_PROXY"));
        EXPECT_FALSE(parseProxyUrl("socks5://user:pass@", "ALL_PROXY"));
        EXPECT_FALSE(parseProxyUrl("socks5://proxy:0", "ALL_PROXY"));
        EXPECT_FALSE(parseProxyUrl("socks5://proxy:65536", "ALL_PROXY"));
        EXPECT_FALSE(parseProxyUrl("socks5://proxy:12ab", "ALL_PROXY"));
    }

    TEST(EnvironmentUrlTests, EveryRefusalTellsItsReasonAndNamesTheVariable)
    {
        using enum ProxyUrlError::Reason;
        struct Refusal
        {
            std::string value;
            ProxyUrlError::Reason reason;
            std::string key;
        };
        const std::vector<Refusal> refusals{
            {"socks4://proxy", UnsupportedScheme, "unsupportedScheme"},
            {"user:x://proxy", UnreadableScheme, "unreadableScheme"},
            {"://proxy", UnreadableScheme, "unreadableScheme"},
            {"socks5://user:1/2@proxy", SlashInCredentials, "slashInCredentials"},
            {"socks5://%zz@proxy", UserEncoding, "userEncoding"},
            {"socks5://user:%zz@proxy", PasswordEncoding, "passwordEncoding"},
            {"socks5://user%3Asecret@proxy", ColonInUser, "colonInUser"},
            {"socks5://[::1", Ipv6WithoutBracket, "ipv6WithoutBracket"},
            {"socks5://[::1]x", TextAfterIpv6, "textAfterIpv6"},
            {"socks5://::1:3128", UnreadableHost, "unreadableHost"},
            {"user:secret:proxy", UnreadableHost, "unreadableHost"},
            {"user%3Asecret%40proxy:3128", UnreadableHost, "unreadableHost"},
            {"socks5://:1080", NoHost, "noHost"},
            {"socks5://proxy:0", InvalidPort, "invalidPort"},
        };
        for (auto const& [value, reason, key] : refusals)
        {
            const auto route = parseProxyUrl(value, "ALL_PROXY");
            ASSERT_FALSE(route) << value;
            EXPECT_EQ(route.error().reason, reason) << value;
            EXPECT_TRUE(route.error().toString().starts_with("The proxy in ALL_PROXY cannot be used: ")) << value;
            const auto localized = Utility::parseLocalizedMessage(route.error().toLocalizedMessage());
            EXPECT_EQ(localized.key, "backend.proxyVariable." + key) << value;
            ASSERT_FALSE(localized.arguments.empty()) << value;
            EXPECT_EQ(localized.arguments.front(), "ALL_PROXY") << value;
        }
    }

    TEST(EnvironmentUrlTests, AnEmptyPortTakesTheDefaultAsWithCurl)
    {
        const auto route = parseProxyUrl("socks5://proxy:", "ALL_PROXY");
        ASSERT_TRUE(route);
        EXPECT_EQ(route->port, 1080u);
    }

    TEST(EnvironmentUrlTests, ThePortRangeEndsAre1And65535)
    {
        const auto lowest = parseProxyUrl("socks5://proxy:1", "ALL_PROXY");
        ASSERT_TRUE(lowest);
        EXPECT_EQ(lowest->port, 1u);
        const auto highest = parseProxyUrl("socks5://proxy:65535", "ALL_PROXY");
        ASSERT_TRUE(highest);
        EXPECT_EQ(highest->port, 65535u);
    }
}
