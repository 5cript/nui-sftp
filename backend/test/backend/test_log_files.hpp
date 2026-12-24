#pragma once

#include <log/log.hpp>
#include <log/log_files.hpp>
#include <paths/native.hpp>
#include <utility/temporary_directory.hpp>
#include <version.hpp>

#include <fmt/format.h>
#include <gtest/gtest.h>
#include <spdlog/spdlog.h>

#include <filesystem>
#include <optional>
#include <set>
#include <string>

extern std::filesystem::path temporaryRoot;

namespace Test::LogFileCases
{
    /**
     * @brief The release in the name of the build, found without the code under test.
     */
    inline std::string releaseOfBuild()
    {
        const std::string version{VERSION};
        return version.substr(0, version.find('-'));
    }

    class LogFilesTest : public ::testing::Test
    {
      protected:
        std::set<std::string> names() const
        {
            std::set<std::string> found{};
            for (auto const& entry : std::filesystem::directory_iterator{directory_.path()})
                found.insert(Paths::nativeToUtf8(entry.path().filename()));
            return found;
        }

        Utility::TemporaryDirectory directory_{temporaryRoot, true};
    };

    TEST_F(LogFilesTest, TheFileNameHoldsTheVersion)
    {
        EXPECT_EQ(Log::logFileName("nui-sftp", {.major = 1, .minor = 16, .patch = 2}), "nui-sftp-1.16.2.log");
    }

    TEST_F(LogFilesTest, TheVersionOfTheApplicationIsTheReleaseOfTheBuild)
    {
        const auto version = Log::applicationVersion();
        EXPECT_EQ(fmt::format("{}.{}.{}", version.major, version.minor, version.patch), releaseOfBuild());
    }

    TEST_F(LogFilesTest, TheReleaseIsTakenFromTheStartOfAVersion)
    {
        const Log::ReleaseVersion release{.major = 1, .minor = 15, .patch = 20};
        EXPECT_EQ(Log::parseReleaseVersion("1.15.20"), release);
        EXPECT_EQ(Log::parseReleaseVersion("1.15.20-9-gcca806303-dirty"), release);
        EXPECT_EQ(Log::parseReleaseVersion("1.15.20-rc.1"), release);
        for (auto const* text : {"", "1", "1.15", "1.15.", "v1.15.20", "1..20", "-1.15.20", "1.99999999999.0"})
            EXPECT_EQ(Log::parseReleaseVersion(text), std::nullopt) << text;
    }

    TEST_F(LogFilesTest, BracesInTheLogDirectoryArePartOfThePath)
    {
        const auto directory = directory_.path();
        EXPECT_EQ(Log::resolveLogDirectory(directory / "{appName}" / "logs"), directory / "nui-sftp" / "logs");
        for (auto const* name : {"{logs}", "{", "}", "{}", "{0}"})
            EXPECT_EQ(Log::resolveLogDirectory(directory / name), directory / name);
    }

    TEST_F(LogFilesTest, TheApplicationLogsToAFileNamedAfterItsVersion)
    {
        const auto previous = spdlog::default_logger();
        Log::Logger::setupGlobalSinks(Log::Level::Info, directory_.path(), false);
        spdlog::set_default_logger(previous);

        EXPECT_EQ(names(), std::set<std::string>{fmt::format("nui-sftp-{}.log", releaseOfBuild())});
    }
}
