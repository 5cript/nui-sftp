#pragma once

#include <proxy/environment_report.hpp>
#include <proxy/environment_url.hpp>

#include <utility/localized_message.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <map>
#include <optional>
#include <string>

namespace Proxy::Test
{
    namespace
    {
        SharedData::ProxyEnvironment reportOf(std::map<std::string, std::string> const& environment)
        {
            return reportEnvironment(
                [&environment](std::string const& name) -> std::optional<std::string>
                {
                    const auto found = environment.find(name);
                    if (found == environment.end())
                        return std::nullopt;
                    return found->second;
                }
            );
        }
    }

    TEST(EnvironmentReportTests, AnEnvironmentWithoutProxyVariablesReportsNothing)
    {
        const auto report = reportOf({{"http_proxy", "http://web"}, {"https_proxy", "http://web"}});
        EXPECT_FALSE(report.ssh);
        EXPECT_FALSE(report.ftp);
        EXPECT_FALSE(report.noProxy);
    }

    TEST(EnvironmentReportTests, EachProtocolReportsTheVariableItsConnectsUse)
    {
        const auto report = reportOf({
            {"ftp_proxy", "http://files:3128"},
            {"ALL_PROXY", "socks5h://all:1081"},
            {"NO_PROXY", "localhost,10.0.0.0/8"},
        });
        ASSERT_TRUE(report.ssh);
        EXPECT_EQ(report.ssh->name, "ALL_PROXY");
        EXPECT_EQ(report.ssh->url, "socks5h://all:1081");
        EXPECT_FALSE(report.ssh->problem);
        ASSERT_TRUE(report.ftp);
        EXPECT_EQ(report.ftp->name, "ftp_proxy");
        EXPECT_EQ(report.ftp->url, "http://files:3128");
        EXPECT_EQ(report.noProxy, "localhost,10.0.0.0/8");
    }

    TEST(EnvironmentReportTests, AnUnusableValueReportsItsProblemInsteadOfTheUrl)
    {
        const auto report = reportOf({{"all_proxy", "socks4://user:secret@proxy"}});
        ASSERT_TRUE(report.ssh);
        EXPECT_EQ(report.ssh->name, "all_proxy");
        EXPECT_TRUE(report.ssh->url.empty());
        EXPECT_EQ(
            report.ssh->problem,
            Utility::localizedMessage("backend.proxyVariable.unsupportedScheme", "all_proxy", "socks4")
        );
    }

    TEST(EnvironmentReportTests, NoPasswordIsInTheReport)
    {
        for (
            std::string const value : {
                "socks5://user:secret@proxy:1080",
                "user:secret@proxy",
                "http://user:se:cret@secret@proxy/secret",
                "http://user:secret@proxy:port",
                "socks4://user:secret@proxy",
                "socks5://user:%zzsecret@proxy",
                "socks5://user:1234cret/x@proxy",
                "socks5://user:cret/x@proxy",
                "user:cret://x@proxy",
                "socks5://user:secret:proxy:1080",
                "user:secret:proxy:3128",
                "http://user:secret%40proxy:3128",
                "user%3Asecret%40proxy:3128",
                "proxy:3128:user:secret",
                "proxy:secret:user:12345",
                "http://user%3Asecret@proxy:3128",
            }
        )
        {
            const auto json = nlohmann::json(reportOf({{"ALL_PROXY", value}})).dump();
            EXPECT_EQ(json.find("cret"), std::string::npos) << json;
            if (const auto route = parseProxyUrl(value, "ALL_PROXY"); !route)
                EXPECT_EQ(route.error().toString().find("cret"), std::string::npos) << route.error().toString();
        }
    }

    TEST(EnvironmentReportTests, APasswordWithASlashIsNotTakenForAPort)
    {
        for (std::string const value : {"socks5://user:1234/x@proxy", "http://user:80/x@proxy:3128"})
        {
            const auto report = reportOf({{"ALL_PROXY", value}});
            ASSERT_TRUE(report.ssh);
            EXPECT_TRUE(report.ssh->url.empty()) << report.ssh->url;
            EXPECT_EQ(
                report.ssh->problem,
                Utility::localizedMessage("backend.proxyVariable.slashInCredentials", "ALL_PROXY")
            );
        }
    }

    TEST(EnvironmentReportTests, WithoutPasswordKeepsTheRestOfTheValue)
    {
        EXPECT_EQ(withoutPassword("socks5://user:secret@proxy:1080"), "socks5://user:***@proxy:1080");
        EXPECT_EQ(withoutPassword("socks5h://user@proxy"), "socks5h://user@proxy");
        EXPECT_EQ(withoutPassword("proxy:3128"), "proxy:3128");
        EXPECT_EQ(withoutPassword("http://[::1]:3128/"), "http://[::1]:3128");
    }
}
