#pragma once

#include <proxy/decide.hpp>

#include <persistence/state/state.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <map>
#include <variant>

namespace Proxy::Test
{
    class DecideTests : public ::testing::Test
    {
      protected:
        std::map<std::string, std::string> environment{};

        EnvironmentLookup lookup() const
        {
            return [this](std::string const& name) -> std::optional<std::string>
            {
                const auto found = environment.find(name);
                if (found == environment.end())
                    return std::nullopt;
                return found->second;
            };
        }

        std::expected<std::optional<ProxyRoute>, std::string> decideFor(
            Persistence::ProxyOptions const& options,
            Protocol protocol,
            std::string const& host = "server.example.com"
        )
        {
            return decide(options, protocol, host, lookup());
        }

        const Persistence::ProxyOptions fromEnvironment{.mode = Persistence::ProxyMode::Environment};

        static Persistence::ProxyOptions manual(Persistence::ProxyMode mode)
        {
            return Persistence::ProxyOptions{.mode = mode, .host = std::string{"proxy.example.com"}};
        }

        /** @brief The proxy options of the session "server", resolved through its group as a connect reads them. */
        static Persistence::ProxyOptions
        resolvedFromConfig(nlohmann::json const& group, nlohmann::json const& sessionProxyOptions)
        {
            const auto state =
                nlohmann::json{
                    {"proxyOptions", {{"office", group}}},
                    {"sessions",
                        {{"server",
                            {{"type", "ssh"},
                                {"engine", {{"host", "server.example.com"}, {"proxyOptions", sessionProxyOptions}}}}}}},
                }
                    .get<Persistence::State>();
            auto session = state.sessions.at("server");
            state.resolveReferencesOf(session);
            return std::get<Persistence::SshSessionOptions>(session.engine).proxyOptions.value();
        }
    };

    TEST_F(DecideTests, NoProxyIgnoresTheEnvironment)
    {
        environment["ALL_PROXY"] = "socks5://proxy";
        const auto route = decideFor({.mode = Persistence::ProxyMode::None}, Protocol::Ssh);
        ASSERT_TRUE(route);
        EXPECT_FALSE(*route);
    }

    TEST_F(DecideTests, AnUnsetModeIgnoresTheEnvironment)
    {
        environment["ALL_PROXY"] = "socks5h://proxy:9050";
        const auto route = decideFor({}, Protocol::Ssh);
        ASSERT_TRUE(route);
        EXPECT_FALSE(*route);
    }

    TEST_F(DecideTests, TheEnvironmentModeTakesTheProxyOfTheVariable)
    {
        environment["ALL_PROXY"] = "socks5h://proxy:9050";
        const auto route = decideFor(fromEnvironment, Protocol::Ssh);
        ASSERT_TRUE(route);
        ASSERT_TRUE(*route);
        EXPECT_EQ((*route)->host, "proxy");
        EXPECT_EQ((*route)->port, 9050u);
        EXPECT_EQ((*route)->source, "ALL_PROXY");
    }

    TEST_F(DecideTests, AConfigWithoutAModeInTheSessionOrItsGroupIgnoresTheEnvironment)
    {
        environment["ALL_PROXY"] = "socks5h://proxy:9050";
        const auto options = resolvedFromConfig(nlohmann::json::object(), {{"$ref", "office"}});

        const auto route = decideFor(options, Protocol::Ssh);

        ASSERT_TRUE(route);
        EXPECT_FALSE(*route);
    }

    TEST_F(DecideTests, AConfigWithNoProxyInTheSessionOverASocks5GroupConnectsDirectly)
    {
        environment["ALL_PROXY"] = "socks5h://proxy:9050";
        const auto options =
            resolvedFromConfig({{"mode", "Socks5"}, {"host", "proxy.office"}}, {{"$ref", "office"}, {"mode", "None"}});

        const auto route = decideFor(options, Protocol::Ssh);

        ASSERT_TRUE(route);
        EXPECT_FALSE(*route);
    }

    TEST_F(DecideTests, WithoutVariablesTheConnectIsDirect)
    {
        const auto route = decideFor(fromEnvironment, Protocol::Ftp);
        ASSERT_TRUE(route);
        EXPECT_FALSE(*route);
    }

    TEST_F(DecideTests, FtpReadsItsOwnVariablesFirstLowerCaseBeforeUpperCase)
    {
        environment["ALL_PROXY"] = "http://all-upper";
        environment["all_proxy"] = "http://all-lower";
        environment["FTP_PROXY"] = "http://ftp-upper";
        environment["ftp_proxy"] = "http://ftp-lower";
        const auto order = {"ftp_proxy", "FTP_PROXY", "all_proxy", "ALL_PROXY"};
        for (auto const* expected : order)
        {
            const auto route = decideFor(fromEnvironment, Protocol::Ftp);
            ASSERT_TRUE(route && *route);
            EXPECT_EQ((*route)->source, expected);
            environment.erase(expected);
        }
    }

    TEST_F(DecideTests, SshReadsOnlyAllProxy)
    {
        environment["ftp_proxy"] = "http://ftp";
        environment["http_proxy"] = "http://web";
        environment["https_proxy"] = "http://web";
        const auto direct = decideFor(fromEnvironment, Protocol::Ssh);
        ASSERT_TRUE(direct);
        EXPECT_FALSE(*direct);

        environment["ALL_PROXY"] = "socks5://upper";
        environment["all_proxy"] = "socks5://lower";
        const auto route = decideFor(fromEnvironment, Protocol::Ssh);
        ASSERT_TRUE(route && *route);
        EXPECT_EQ((*route)->host, "lower");
    }

    TEST_F(DecideTests, AnEmptyVariableCountsAsUnset)
    {
        environment["all_proxy"] = "";
        environment["ALL_PROXY"] = "socks5://upper";
        const auto route = decideFor(fromEnvironment, Protocol::Ssh);
        ASSERT_TRUE(route && *route);
        EXPECT_EQ((*route)->host, "upper");
    }

    TEST_F(DecideTests, NoProxyListsHostsConnectedToDirectlyLowerCaseFirst)
    {
        environment["ALL_PROXY"] = "socks5://proxy";
        environment["NO_PROXY"] = "server.example.com";
        environment["no_proxy"] = "other.example.com";
        const auto lowerWins = decideFor(fromEnvironment, Protocol::Ssh);
        ASSERT_TRUE(lowerWins);
        EXPECT_TRUE(*lowerWins);

        environment.erase("no_proxy");
        const auto bypassed = decideFor(fromEnvironment, Protocol::Ssh);
        ASSERT_TRUE(bypassed);
        EXPECT_FALSE(*bypassed);
    }

    TEST_F(DecideTests, AnUnusableVariableIsAnErrorNotADirectConnect)
    {
        environment["ALL_PROXY"] = "socks4://proxy";
        const auto route = decideFor(fromEnvironment, Protocol::Ssh);
        ASSERT_FALSE(route);
        EXPECT_NE(route.error().find("ALL_PROXY"), std::string::npos);
    }

    TEST_F(DecideTests, ABypassedHostConnectsDirectlyEvenWithAnUnusableVariable)
    {
        environment["ALL_PROXY"] = "socks4://proxy";
        environment["NO_PROXY"] = "*";
        const auto route = decideFor(fromEnvironment, Protocol::Ssh);
        ASSERT_TRUE(route);
        EXPECT_FALSE(*route);
    }

    TEST_F(DecideTests, ManualModesTakeTheirDefaults)
    {
        const auto socks5 = decideFor(manual(Persistence::ProxyMode::Socks5), Protocol::Ssh);
        ASSERT_TRUE(socks5 && *socks5);
        EXPECT_EQ((*socks5)->kind, ProxyKind::Socks5);
        EXPECT_EQ((*socks5)->port, 1080u);
        EXPECT_TRUE((*socks5)->remoteNameResolution);
        EXPECT_EQ((*socks5)->source, "settings");
        EXPECT_FALSE((*socks5)->user);

        const auto http = decideFor(manual(Persistence::ProxyMode::HttpConnect), Protocol::Ftp);
        ASSERT_TRUE(http && *http);
        EXPECT_EQ((*http)->kind, ProxyKind::HttpConnect);
        EXPECT_EQ((*http)->port, 1080u);
    }

    TEST_F(DecideTests, AManualIpv6HostLosesItsBrackets)
    {
        auto options = manual(Persistence::ProxyMode::Socks5);
        options.host = "[::1]";
        const auto route = decideFor(options, Protocol::Ssh);
        ASSERT_TRUE(route && *route);
        EXPECT_EQ((*route)->host, "::1");
        EXPECT_NE(describe(**route).find("[::1]:1080"), std::string::npos) << describe(**route);
    }

    TEST_F(DecideTests, ManualModesIgnoreTheEnvironment)
    {
        environment["ALL_PROXY"] = "socks4://broken";
        environment["NO_PROXY"] = "*";
        const auto route = decideFor(manual(Persistence::ProxyMode::Socks5), Protocol::Ssh);
        ASSERT_TRUE(route && *route);
        EXPECT_EQ((*route)->host, "proxy.example.com");
    }

    TEST_F(DecideTests, ManualSettingsCarryPortUserAndNameLookup)
    {
        auto options = manual(Persistence::ProxyMode::Socks5);
        options.port = 9050;
        options.user = "me";
        options.remoteNameResolution = false;
        const auto route = decideFor(options, Protocol::Ssh);
        ASSERT_TRUE(route && *route);
        EXPECT_EQ((*route)->port, 9050u);
        EXPECT_EQ((*route)->user, "me");
        EXPECT_FALSE((*route)->password);
        EXPECT_FALSE((*route)->remoteNameResolution);
    }

    TEST_F(DecideTests, HttpAlwaysLetsTheProxyLookUpNames)
    {
        auto options = manual(Persistence::ProxyMode::HttpConnect);
        options.remoteNameResolution = false;
        const auto route = decideFor(options, Protocol::Ftp);
        ASSERT_TRUE(route && *route);
        EXPECT_TRUE((*route)->remoteNameResolution);
    }

    TEST_F(DecideTests, AnEmptyUserIsNoUser)
    {
        auto options = manual(Persistence::ProxyMode::HttpConnect);
        options.user = "";
        const auto route = decideFor(options, Protocol::Ftp);
        ASSERT_TRUE(route && *route);
        EXPECT_FALSE((*route)->user);
    }

    TEST_F(DecideTests, ManualModesNeedAHostAndAValidPort)
    {
        EXPECT_FALSE(decideFor({.mode = Persistence::ProxyMode::Socks5}, Protocol::Ssh));
        EXPECT_FALSE(decideFor({.mode = Persistence::ProxyMode::Socks5, .host = std::string{}}, Protocol::Ssh));
        auto options = manual(Persistence::ProxyMode::HttpConnect);
        options.port = 0;
        EXPECT_FALSE(decideFor(options, Protocol::Ssh));
        options.port = 65536;
        EXPECT_FALSE(decideFor(options, Protocol::Ssh));
    }

    TEST_F(DecideTests, TheBypassListOfManualModesConnectsDirectly)
    {
        auto options = manual(Persistence::ProxyMode::Socks5);
        options.bypassHosts = std::vector<std::string>{".example.com"};
        const auto bypassed = decideFor(options, Protocol::Ssh, "server.example.com");
        ASSERT_TRUE(bypassed);
        EXPECT_FALSE(*bypassed);
        const auto proxied = decideFor(options, Protocol::Ssh, "server.example.org");
        ASSERT_TRUE(proxied);
        EXPECT_TRUE(*proxied);
    }

    TEST(DescribeTests, NamesKindHostPortAndSourceButNoCredentials)
    {
        ProxyRoute route{
            .kind = ProxyKind::Socks5,
            .host = "2001:db8::1",
            .port = 1080u,
            .user = std::string{"secretuser"},
            .password = std::string{"secretpassword"},
            .remoteNameResolution = true,
            .source = "ALL_PROXY"
        };
        const auto text = describe(route);
        EXPECT_NE(text.find("[2001:db8::1]:1080"), std::string::npos) << text;
        EXPECT_NE(text.find("ALL_PROXY"), std::string::npos) << text;
        EXPECT_EQ(text.find("secret"), std::string::npos) << text;
    }
}
