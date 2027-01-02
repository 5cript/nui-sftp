#pragma once

#include <ftp/support/server_fleet.hpp>
#include <ftp/support/server_profile.hpp>

#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

extern std::filesystem::path temporaryRoot;

namespace FileTransferProtocol::Test
{
    namespace
    {
        std::filesystem::path writeProfile(std::string_view content)
        {
            const auto directory = temporaryRoot / "server-profile";
            std::filesystem::create_directories(directory);
            const auto file = directory / "profile.json";
            std::ofstream{file} << content;
            return file;
        }
    }

    TEST(ServerProfileTests, EverySelectedServerHasAProfile)
    {
        const auto servers = selectedServers();
        ASSERT_FALSE(servers.empty());
        for (auto const& server : servers)
        {
            const auto profile = serverProfile(server);
            ASSERT_TRUE(profile.has_value()) << profile.error();
            EXPECT_EQ(profile->name, server);
            EXPECT_FALSE(profile->users.empty());
            for (auto const* const variant : {"default", "limits"})
                EXPECT_TRUE(profile->variants.contains(variant)) << variant;
            if (profile->launcher == Launcher::Docker)
            {
                EXPECT_TRUE(std::filesystem::exists(profile->directory / "Dockerfile"));
                EXPECT_TRUE(profile->variants.contains("throttled"));
            }
            // Without it the cases for it would be gone and nothing would fail.
            if (profile->launcher == Launcher::VirtualMachine)
                EXPECT_TRUE(profile->variants.contains("keep"));
        }
    }

    TEST(ServerProfileTests, AProfileNamesItsServerAfterItsDirectory)
    {
        const auto profile = serverProfile("vsftpd");
        ASSERT_TRUE(profile.has_value()) << profile.error();
        EXPECT_EQ(profile->name, "vsftpd");
        EXPECT_EQ(profile->implicitPort, 990u);
        EXPECT_EQ(profile->expectations.modificationTime, ModificationTimeCommand::Mdtm);
        EXPECT_FALSE(profile->expectations.repliesTell550Causes);
        EXPECT_TRUE(profile->expectations.resumesDataSessions);
    }

    TEST(ServerProfileTests, TheEnvironmentOverridesTheConfiguredServers)
    {
        char const* const inherited = std::getenv("NUI_SFTP_FTP_TEST_SERVERS");
        const auto before = inherited == nullptr ? std::string{} : std::string{inherited};
        const auto setServers = [](std::string const& servers)
        {
#ifdef _WIN32
            ::_putenv_s("NUI_SFTP_FTP_TEST_SERVERS", servers.c_str());
#else
            ::setenv("NUI_SFTP_FTP_TEST_SERVERS", servers.c_str(), 1);
#endif
        };
        setServers("proftpd,iis");
        EXPECT_EQ(selectedServers(), (std::vector<std::string>{"proftpd", "iis"}));
        useConfiguredServers();
        const auto configured = selectedServers();
        EXPECT_FALSE(configured.empty());
        EXPECT_NE(configured, (std::vector<std::string>{"proftpd", "iis"}));
        setServers(before);
    }

    TEST(ServerProfileTests, AMissingFileIsAnError)
    {
        EXPECT_FALSE(loadServerProfile(temporaryRoot / "does-not-exist.json").has_value());
    }

    TEST(ServerProfileTests, BrokenJsonIsAnError)
    {
        const auto profile = loadServerProfile(writeProfile("{"));
        EXPECT_FALSE(profile.has_value());
    }

    TEST(ServerProfileTests, AMissingFieldIsAnError)
    {
        const auto profile = loadServerProfile(writeProfile(R"({"launcher": "docker"})"));
        EXPECT_FALSE(profile.has_value());
    }

    TEST(ServerProfileTests, AnUnknownExpectationIsAnError)
    {
        const auto valid = serverProfile("vsftpd");
        ASSERT_TRUE(valid.has_value()) << valid.error();
        std::ifstream stream{valid->directory / "profile.json"};
        std::string text{std::istreambuf_iterator<char>{stream}, {}};
        const std::string known = R"("modificationTime": "mdtm")";
        text.replace(text.find(known), known.size(), R"("modificationTime": "shrugs")");

        const auto profile = loadServerProfile(writeProfile(text));
        ASSERT_FALSE(profile.has_value());
        EXPECT_NE(profile.error().find("modificationTime: unknown value 'shrugs'"), std::string::npos)
            << profile.error();
    }
}
