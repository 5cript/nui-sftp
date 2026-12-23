#pragma once

#include <proxy/environment_report.hpp>
#include <proxy/environment_url.hpp>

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
        ASSERT_TRUE(report.ssh->problem);
        EXPECT_NE(report.ssh->problem->find("all_proxy"), std::string::npos);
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
            }
        )
        {
            const auto json = nlohmann::json(reportOf({{"ALL_PROXY", value}})).dump();
            EXPECT_EQ(json.find("cret"), std::string::npos) << json;
        }
    }

    TEST(EnvironmentReportTests, APasswordWithASlashIsNotTakenForAPort)
    {
        for (std::string const value : {"socks5://user:1234/x@proxy", "http://user:80/x@proxy:3128"})
        {
            const auto report = reportOf({{"ALL_PROXY", value}});
            ASSERT_TRUE(report.ssh);
            EXPECT_TRUE(report.ssh->url.empty()) << report.ssh->url;
            ASSERT_TRUE(report.ssh->problem);
            EXPECT_NE(report.ssh->problem->find("%2F"), std::string::npos) << *report.ssh->problem;
            EXPECT_EQ(report.ssh->problem->find("user:"), std::string::npos) << *report.ssh->problem;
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
