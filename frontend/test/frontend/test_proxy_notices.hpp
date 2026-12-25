#pragma once

#include <frontend/settings/proxy_notices.hpp>
#include <frontend/settings/tag_entries.hpp>

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <vector>

namespace ProxyNoticesTest
{
    using Kind = ProxyNotice::Kind;
    using Persistence::ProxyMode;

    inline SharedData::ProxyVariable variable(std::string const& name)
    {
        return SharedData::ProxyVariable{.name = name, .url = "socks5://" + name};
    }

    inline std::vector<Kind> kindsOf(ProxyFacts const& facts)
    {
        std::vector<Kind> kinds{};
        for (auto const& notice : proxyNotices(facts))
            kinds.push_back(notice.kind);
        return kinds;
    }

    TEST(ProxyNoticesTests, NothingIsSaidAboutTheEnvironmentBeforeItIsKnown)
    {
        EXPECT_TRUE(proxyNotices({.mode = ProxyMode::Environment}).empty());
    }

    TEST(ProxyNoticesTests, TheEnvironmentIsNotMentionedUntilItIsChosen)
    {
        EXPECT_TRUE(proxyNotices({.environment = SharedData::ProxyEnvironment{.ssh = variable("ALL_PROXY")}}).empty());
    }

    TEST(ProxyNoticesTests, AnEnvironmentWithoutProxiesIsNamedOnce)
    {
        EXPECT_EQ(
            kindsOf({.mode = ProxyMode::Environment, .environment = SharedData::ProxyEnvironment{}}),
            std::vector{Kind::EnvironmentEmpty}
        );
    }

    TEST(ProxyNoticesTests, OneVariableForBothProtocolsIsOneNotice)
    {
        const auto notices = proxyNotices({
            .mode = ProxyMode::Environment,
            .environment = SharedData::ProxyEnvironment{.ssh = variable("ALL_PROXY"), .ftp = variable("ALL_PROXY")},
        });
        const std::vector<ProxyNotice> expected{{
            .kind = Kind::EnvironmentProxy,
            .protocols = ProxyProtocols::Both,
            .arguments = {"socks5://ALL_PROXY", "ALL_PROXY"},
        }};
        EXPECT_EQ(notices, expected);
    }

    TEST(ProxyNoticesTests, AProxyOnlyForFtpLeavesSshDirect)
    {
        const SharedData::ProxyEnvironment environment{.ftp = variable("ftp_proxy"), .noProxy = "localhost"};
        const std::vector<ProxyNotice> expected{
            {.kind = Kind::EnvironmentDirect, .protocols = ProxyProtocols::Ssh},
            {.kind = Kind::EnvironmentProxy,
                .protocols = ProxyProtocols::Ftp,
                .arguments = {"socks5://ftp_proxy", "ftp_proxy"}},
            {.kind = Kind::EnvironmentExceptions, .protocols = ProxyProtocols::Both, .arguments = {"localhost"}},
        };
        EXPECT_EQ(proxyNotices({.mode = ProxyMode::Environment, .environment = environment}), expected);
        EXPECT_EQ(
            kindsOf({.mode = ProxyMode::Environment, .protocols = ProxyProtocols::Ssh, .environment = environment}),
            std::vector{Kind::EnvironmentDirect}
        );
    }

    TEST(ProxyNoticesTests, AnUnusableVariableShowsItsProblem)
    {
        const SharedData::ProxyEnvironment environment{
            .ssh = SharedData::ProxyVariable{.name = "all_proxy", .problem = "not supported"}
        };
        const std::vector<ProxyNotice> expected{{
            .kind = Kind::EnvironmentUnusable,
            .protocols = ProxyProtocols::Ssh,
            .arguments = {"not supported"},
        }};
        EXPECT_EQ(
            proxyNotices(
                {.mode = ProxyMode::Environment, .protocols = ProxyProtocols::Ssh, .environment = environment}
            ),
            expected
        );
    }

    TEST(ProxyNoticesTests, AJumpIsRefusedWithAProxyOfTheSettingsAndWinsOverTheEnvironment)
    {
        for (const auto mode : {ProxyMode::Socks5, ProxyMode::HttpConnect})
        {
            EXPECT_EQ(
                kindsOf({.mode = mode, .protocols = ProxyProtocols::Ssh, .hasHost = true, .hasJump = true}),
                std::vector{Kind::JumpRefused}
            );
            EXPECT_EQ(
                kindsOf({
                    .mode = mode,
                    .protocols = ProxyProtocols::Ssh,
                    .hasHost = true,
                    .hasBypassHosts = true,
                    .hasJump = true,
                }),
                std::vector{Kind::JumpRefusedWithExceptions}
            );
        }
        EXPECT_EQ(
            kindsOf({
                .mode = ProxyMode::Environment,
                .protocols = ProxyProtocols::Ssh,
                .environment = SharedData::ProxyEnvironment{.ssh = variable("ALL_PROXY")},
                .hasJump = true,
            }),
            (std::vector{Kind::EnvironmentProxy, Kind::JumpInsteadOfProxy})
        );
        EXPECT_TRUE(proxyNotices({.mode = ProxyMode::None, .protocols = ProxyProtocols::Ssh, .hasJump = true}).empty());
    }

    TEST(ProxyNoticesTests, TheDataConnectionNoticeIsForFtpNamesTheProxyLooksUp)
    {
        const auto noticesOf = [](ProxyMode mode, ProxyProtocols protocols, bool remoteNameResolution)
        {
            return kindsOf({
                .mode = mode,
                .protocols = protocols,
                .hasHost = true,
                .remoteNameResolution = remoteNameResolution,
            });
        };
        const std::vector shown{Kind::DataConnectionServer};
        EXPECT_EQ(noticesOf(ProxyMode::Socks5, ProxyProtocols::Ftp, true), shown);
        EXPECT_EQ(noticesOf(ProxyMode::Socks5, ProxyProtocols::Both, true), shown);
        EXPECT_TRUE(noticesOf(ProxyMode::Socks5, ProxyProtocols::Ssh, true).empty());
        EXPECT_TRUE(noticesOf(ProxyMode::Socks5, ProxyProtocols::Ftp, false).empty());
        // An HTTP proxy looks names up whatever the setting for SOCKS5 says.
        EXPECT_EQ(noticesOf(ProxyMode::HttpConnect, ProxyProtocols::Ftp, true), shown);
        EXPECT_EQ(noticesOf(ProxyMode::HttpConnect, ProxyProtocols::Ftp, false), shown);
        EXPECT_TRUE(noticesOf(ProxyMode::HttpConnect, ProxyProtocols::Ssh, true).empty());
    }

    TEST(ProxyNoticesTests, AProxyOfTheSettingsNeedsAHost)
    {
        for (const auto mode : {ProxyMode::Socks5, ProxyMode::HttpConnect})
            EXPECT_EQ(kindsOf({.mode = mode, .protocols = ProxyProtocols::Ssh}), std::vector{Kind::HostMissing});
        EXPECT_TRUE(proxyNotices({.mode = ProxyMode::None}).empty());
    }

    TEST(ProxyNoticesTests, AUserNameTellsThatItTravelsUnencrypted)
    {
        EXPECT_EQ(
            kindsOf({
                .mode = ProxyMode::HttpConnect,
                .protocols = ProxyProtocols::Ssh,
                .hasHost = true,
                .hasUser = true,
            }),
            std::vector{Kind::CredentialsUnencrypted}
        );
    }

    TEST(ProxyNoticesTests, NoneAndAnEmptyTextAreNoJump)
    {
        constexpr auto posix = Paths::LocalPlatform::Posix;
        EXPECT_FALSE(jumpCounts(posix, std::nullopt, std::nullopt));
        EXPECT_FALSE(jumpCounts(posix, "", ""));
        EXPECT_FALSE(jumpCounts(posix, "None", "none"));
        EXPECT_TRUE(jumpCounts(posix, "alice@bastion", std::nullopt));
        EXPECT_TRUE(jumpCounts(posix, "none", "nc %h %p"));
    }

    TEST(ProxyNoticesTests, NoJumpDecidesAboutTheProxyOnWindows)
    {
        EXPECT_FALSE(jumpCounts(Paths::LocalPlatform::Windows, "alice@bastion", "nc %h %p"));
    }

    TEST(TagEntriesTests, TagsAreSplitAtCommasWithoutBlanksAndRepetitions)
    {
        const std::vector<std::string> expected{"localhost", "10.0.0.0/8", ".example.com"};
        EXPECT_EQ(tagEntriesOf({"localhost", " 10.0.0.0/8, .example.com ,,localhost", " "}), expected);
        EXPECT_TRUE(tagEntriesOf({}).empty());
    }
}
