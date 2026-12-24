#pragma once

#include <log/log.hpp>
#include <log/log_files.hpp>
#include <paths/native.hpp>
#include <utility/temporary_directory.hpp>
#include <version.hpp>

#include <fmt/format.h>
#include <gtest/gtest.h>
#include <spdlog/spdlog.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#ifndef _WIN32
#    include <unistd.h>
#endif

extern std::filesystem::path temporaryRoot;

namespace Test::LogFileCases
{
    constexpr Log::ReleaseVersion clean = Log::firstReleaseWithCleanLogs;
    constexpr std::array<std::string_view, 2> bothStems{"nui-sftp", "worker"};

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
        static std::filesystem::path
        writeInto(std::filesystem::path const& directory, std::string_view name, std::string_view content = "secret")
        {
            std::filesystem::create_directories(directory);
            const auto path = directory / name;
            std::ofstream{path, std::ios::binary} << content;
            return path;
        }

        std::filesystem::path write(std::string_view name, std::string_view content = "secret") const
        {
            return writeInto(directory_.path(), name, content);
        }

        static std::string read(std::filesystem::path const& path)
        {
            std::ifstream stream{path, std::ios::binary};
            return {std::istreambuf_iterator<char>{stream}, std::istreambuf_iterator<char>{}};
        }

        std::set<std::string> names() const
        {
            return names(directory_.path());
        }

        static std::set<std::string> names(std::filesystem::path const& directory)
        {
            std::set<std::string> found{};
            for (auto const& entry : std::filesystem::directory_iterator{directory})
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

    TEST_F(LogFilesTest, WipesLogsWithoutAVersionAndOfEarlierVersions)
    {
        const std::vector<std::string> logs{
            "nui-sftp.log",
            "nui-sftp.1.log",
            "nui-sftp.3.log",
            "worker.log",
            "worker.2.log",
            "nui-sftp-1.15.0.log",
            "nui-sftp-1.15.12.3.log",
            "nui-sftp-0.99.99.log",
            "worker-1.9.0.1.log",
        };
        for (auto const& name : logs)
            write(name);

        const auto result = Log::wipeLogsBefore(directory_.path(), bothStems, clean);

        EXPECT_EQ(result.removed.size(), logs.size());
        EXPECT_TRUE(result.failures.empty());
        EXPECT_TRUE(names().empty());
    }

    TEST_F(LogFilesTest, KeepsLogsOfTheVersionAndLaterOnes)
    {
        const std::set<std::string> kept{
            "nui-sftp-1.16.0.log",
            "nui-sftp-1.16.0.1.log",
            "nui-sftp-1.100.0.log",
            "nui-sftp-2.0.0.log",
            "worker-1.16.0.log",
        };
        for (auto const& name : kept)
            write(name);

        EXPECT_TRUE(Log::wipeLogsBefore(directory_.path(), bothStems, clean).removed.empty());
        EXPECT_EQ(names(), kept);
    }

    TEST_F(LogFilesTest, KeepsEverythingThatIsNoLogOfTheApplication)
    {
        std::set<std::string> kept{
            "other.log",
            "nui-sftp.log.txt",
            "nui-sftp.old.log",
            "nui-sftp.0.log",
            "nui-sftp.4.log",
            "nui-sftp.01.log",
            "nui-sftp.20261224.log",
            "nui-sftp-notes.log",
            "nui-sftp-1.15.log",
            "nui-sftp-1.15.0-copy.log",
            "my-nui-sftp.log",
            "workers.log",
            "nui-sftp",
        };
        for (auto const& name : kept)
            write(name);
        std::filesystem::create_directory(directory_.path() / "worker.log");
        kept.insert("worker.log");

        const auto result = Log::wipeLogsBefore(directory_.path(), bothStems, clean);

        EXPECT_TRUE(result.removed.empty());
        EXPECT_TRUE(result.failures.empty());
        EXPECT_EQ(names(), kept);
    }

    TEST_F(LogFilesTest, TheContentIsOverwrittenBeforeTheFileIsRemoved)
    {
        // Longer than one block and no multiple of it.
        const std::string content(200'001, 's');
        const auto log = write("nui-sftp.log", content);
        // A second name of the same file still shows its content once the log is gone.
        const auto witness = directory_.path() / "witness";
        std::filesystem::create_hard_link(log, witness);

        ASSERT_EQ(Log::wipeLogsBefore(directory_.path(), bothStems, clean).removed.size(), 1u);

        EXPECT_FALSE(std::filesystem::exists(log));
        const auto overwritten = read(witness);
        ASSERT_EQ(overwritten.size(), content.size());
        EXPECT_EQ(overwritten.find("ssssssss"), std::string::npos);
        EXPECT_NE(overwritten.substr(0, 1000), overwritten.substr(65'536, 1000));
    }

    TEST_F(LogFilesTest, WipesAnEmptyLog)
    {
        write("nui-sftp.log", "");
        EXPECT_EQ(Log::wipeLogsBefore(directory_.path(), bothStems, clean).removed.size(), 1u);
        EXPECT_TRUE(names().empty());
    }

    TEST_F(LogFilesTest, AMissingDirectoryIsNoError)
    {
        const auto result = Log::wipeLogsBefore(directory_.path() / "missing", bothStems, clean);
        EXPECT_TRUE(result.removed.empty());
        EXPECT_TRUE(result.failures.empty());
    }

#ifdef _WIN32
    TEST_F(LogFilesTest, ALogAnotherInstanceHasOpenIsOverwrittenAndRemovedLater)
    {
        const std::string content(1000, 's');
        const auto held = write("nui-sftp.log", content);
        write("nui-sftp.1.log");
        {
            const std::ofstream otherInstance{held, std::ios::app | std::ios::binary};
            ASSERT_TRUE(otherInstance.is_open());

            const auto result = Log::wipeLogsBefore(directory_.path(), bothStems, clean);

            ASSERT_EQ(result.failures.size(), 1u);
            EXPECT_EQ(result.failures.front().path, held);
            EXPECT_TRUE(result.failures.front().error);
            EXPECT_EQ(names(), std::set<std::string>{"nui-sftp.log"});
            EXPECT_EQ(read(held).find("ssssssss"), std::string::npos);
        }
        EXPECT_EQ(Log::wipeLogsBefore(directory_.path(), bothStems, clean).removed.size(), 1u);
        EXPECT_TRUE(names().empty());
    }
#else
    TEST_F(LogFilesTest, DoesNotFollowALink)
    {
        const auto target = write("precious", "content");
        std::filesystem::create_symlink(target, directory_.path() / "nui-sftp.log");

        EXPECT_TRUE(Log::wipeLogsBefore(directory_.path(), bothStems, clean).removed.empty());
        EXPECT_EQ(read(target), "content");
    }

    TEST_F(LogFilesTest, ALogThatCannotBeWipedIsReportedAndDoesNotStopTheOthers)
    {
        if (::geteuid() == 0)
            GTEST_SKIP() << "root may write everything";
        const auto refused = write("nui-sftp.1.log");
        std::filesystem::permissions(refused, std::filesystem::perms::owner_read);
        for (auto const* name : {"nui-sftp.log", "nui-sftp.2.log", "worker.log"})
            write(name);

        const auto result = Log::wipeLogsBefore(directory_.path(), bothStems, clean);

        EXPECT_EQ(result.removed.size(), 3u);
        ASSERT_EQ(result.failures.size(), 1u);
        EXPECT_EQ(result.failures.front().path, refused);
        EXPECT_TRUE(result.failures.front().error);
    }
#endif

    TEST_F(LogFilesTest, OnlyLogsOfTheApplicationAreWipedInTheConfiguredDirectory)
    {
        const auto configured = directory_.path() / "configured";
        const auto worker = directory_.path() / "worker";
        for (auto const& directory : {configured, worker})
        {
            for (auto const* name : {"nui-sftp.log", "nui-sftp-1.15.0.log", "worker.log", "worker-1.2.3.log"})
                writeInto(directory, name);
        }

        Log::tidyLogs(configured, worker, clean);

        EXPECT_EQ(names(configured), (std::set<std::string>{"worker.log", "worker-1.2.3.log"}));
        EXPECT_TRUE(names(worker).empty());
    }

    TEST_F(LogFilesTest, TheConfiguredDirectoryMayBeTheOneOfTheWorker)
    {
        write("nui-sftp.log");
        write("worker.log");
        Log::tidyLogs(directory_.path() / "", directory_.path(), clean);
        EXPECT_TRUE(names().empty());
    }

    TEST_F(LogFilesTest, ALogDirectoryWithBracesIsTidied)
    {
        const auto configured = directory_.path() / "{logs}";
        writeInto(configured, "nui-sftp.log");
        Log::tidyLogs(configured, directory_.path() / "missing", clean);
        EXPECT_TRUE(names(configured).empty());
    }

    TEST_F(LogFilesTest, AReleaseThatWritesUncleanLogsItselfWipesNothing)
    {
        write("nui-sftp.log");
        write("nui-sftp-1.14.0.log");
        Log::tidyLogs(directory_.path(), directory_.path(), {.major = 1, .minor = 15, .patch = 0});
        EXPECT_EQ(names().size(), 2u);
    }

    TEST_F(LogFilesTest, KeepsTheLogsOfTheReleaseBeforeAndRemovesOlderOnes)
    {
        const std::set<std::string> kept{
            "nui-sftp-1.17.2.log",
            "nui-sftp-1.17.2.3.log",
            "nui-sftp-1.18.0.log",
            "nui-sftp-1.18.0.1.log",
            "nui-sftp-1.20.0.log",
            // The worker has not logged with 1.17.2.
            "worker-1.16.0.log",
            "worker-1.18.0.log",
        };
        for (auto const& name : kept)
            write(name);
        for (auto const* name : {"nui-sftp-1.16.0.log", "nui-sftp-1.16.0.2.log", "nui-sftp-1.17.1.log"})
            write(name);

        const auto result =
            Log::removeOutdatedLogs(directory_.path(), bothStems, {.major = 1, .minor = 18, .patch = 0});

        EXPECT_EQ(result.removed.size(), 3u);
        EXPECT_TRUE(result.failures.empty());
        EXPECT_EQ(names(), kept);
    }

    TEST_F(LogFilesTest, LogsThatHaveToBeOverwrittenAreNotJustRemoved)
    {
        const std::set<std::string> kept{"nui-sftp.log", "nui-sftp-1.14.0.log", "nui-sftp-1.15.0.log"};
        for (auto const& name : kept)
            write(name);

        const auto result =
            Log::removeOutdatedLogs(directory_.path(), bothStems, {.major = 1, .minor = 18, .patch = 0});

        EXPECT_TRUE(result.removed.empty());
        EXPECT_EQ(names(), kept);
    }

    TEST_F(LogFilesTest, TidyingWipesUncleanLogsAndRemovesOutdatedOnes)
    {
        for (
            auto const* name :
            {"nui-sftp.log", "nui-sftp-1.15.0.log", "nui-sftp-1.16.0.log", "nui-sftp-1.17.0.log", "nui-sftp-1.18.0.log"}
        )
            write(name);

        Log::tidyLogs(directory_.path(), directory_.path(), {.major = 1, .minor = 18, .patch = 0});

        EXPECT_EQ(names(), (std::set<std::string>{"nui-sftp-1.17.0.log", "nui-sftp-1.18.0.log"}));
    }
}
