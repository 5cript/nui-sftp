#pragma once

#include <backend/sftp/local_copy_operation.hpp>
#include <paths/native.hpp>
#include <utility/extended_length_path.hpp>
#include <utility/temporary_directory.hpp>

#include <nui/utility/scope_exit.hpp>

#include <fmt/format.h>
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <array>
#include <map>
#include <tuple>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#ifdef _WIN32
#    ifndef WIN32_LEAN_AND_MEAN
#        define WIN32_LEAN_AND_MEAN
#    endif
#    include <windows.h>
#else
#    include <fcntl.h>
#    include <sys/stat.h>
#    include <sys/wait.h>
#    include <unistd.h>
#endif

extern std::filesystem::path temporaryRoot;

namespace Test
{
    class LocalCopyOperationTests : public ::testing::Test
    {
      protected:
        static Paths::LocalPath local(std::filesystem::path const& path)
        {
            return Paths::LocalPath::make(path).value();
        }

        static SharedData::LocalCopyEntry
        entry(std::filesystem::path const& source, std::filesystem::path const& destination, bool mayOverwrite = false)
        {
            return {.source = local(source), .destination = local(destination), .mayOverwrite = mayOverwrite};
        }

        LocalCopyOperation::LocalCopyOperationOptions
        options(std::vector<SharedData::LocalCopyEntry> entries, bool move)
        {
            return {
                .progress =
                    [this](LocalCopyOperation::Progress const& progress)
                {
                    progress_.push_back(progress);
                },
                .scanProgress =
                    [this](std::uint64_t bytes, std::uint64_t entries)
                {
                    scannedBytes_ = bytes;
                    scannedEntries_ = entries;
                },
                .entries = std::move(entries),
                .move = move,
            };
        }

        /**
         * @brief Works @p operation until it ends, at most @p maximumSteps times.
         */
        static std::expected<Operation::WorkStatus, Operation::Error>
        workToEnd(LocalCopyOperation& operation, int maximumSteps = 10000)
        {
            for (int step = 0; step < maximumSteps; ++step)
            {
                auto result = operation.work();
                if (!result || *result == Operation::WorkStatus::Complete)
                    return result;
            }
            return Operation::WorkStatus::MoreWork;
        }

        static void write(std::filesystem::path const& path, std::string const& content)
        {
            std::filesystem::create_directories(path.parent_path());
            std::ofstream{path, std::ios::binary} << content;
        }

        static std::string read(std::filesystem::path const& path)
        {
            std::ifstream stream{path, std::ios::binary};
            return {std::istreambuf_iterator<char>{stream}, std::istreambuf_iterator<char>{}};
        }

        static bool makeDirectoryLink(std::filesystem::path const& link, std::filesystem::path const& target)
        {
            std::error_code error;
            std::filesystem::create_directory_symlink(target, link, error);
            return !error;
        }

        static std::size_t countEntries(std::filesystem::path const& directory)
        {
            std::size_t count = 0;
            for ([[maybe_unused]] auto const& item : std::filesystem::directory_iterator{directory})
                ++count;
            return count;
        }

        /**
         * @brief Makes @p directory read-only, so that a move has to copy what is in it.
         * @return False when that does not stop this user or system.
         */
        static bool preventRenames(std::filesystem::path const& directory)
        {
            using std::filesystem::perms;
            std::filesystem::permissions(directory, perms::owner_read | perms::owner_exec);
            std::error_code error{};
            std::filesystem::create_directory(directory / "probe", error);
            if (error)
                return true;
            std::filesystem::remove(directory / "probe", error);
            std::filesystem::permissions(directory, perms::owner_all);
            return false;
        }

        /**
         * @brief Works @p operation until it copied at least @p bytes of a file.
         */
        bool workUntilBytes(LocalCopyOperation& operation, std::uint64_t bytes)
        {
            const auto isThere = [this, bytes]()
            {
                return !progress_.empty() && progress_.back().fileBytesDone >= bytes;
            };
            progress_.clear();
            for (int step = 0; step < 1000 && !isThere(); ++step)
                std::ignore = operation.work();
            return isThere();
        }

        /**
         * @brief How many finished items are below @p directory.
         */
        static std::size_t progressedEntries(std::filesystem::path const& directory)
        {
            std::size_t count = 0;
            for (auto const& item : std::filesystem::recursive_directory_iterator{directory})
                count += item.path().filename().string().starts_with(".") ? 0u : 1u;
            return count;
        }

        Utility::TemporaryDirectory root_{temporaryRoot, true};
        std::vector<LocalCopyOperation::Progress> progress_{};
        std::uint64_t scannedBytes_{0};
        std::uint64_t scannedEntries_{0};
    };

    TEST_F(LocalCopyOperationTests, SameOrBelowComparesWholeComponents)
    {
        EXPECT_TRUE(LocalCopyOperation::isSameOrBelow("/a/b", "/a/b"));
        EXPECT_TRUE(LocalCopyOperation::isSameOrBelow("/a/b/c", "/a/b/"));
        EXPECT_TRUE(LocalCopyOperation::isSameOrBelow("/a/b/./c", "/a/b"));
        EXPECT_FALSE(LocalCopyOperation::isSameOrBelow("/a/bc", "/a/b"));
        EXPECT_FALSE(LocalCopyOperation::isSameOrBelow("/a", "/a/b"));
        EXPECT_FALSE(LocalCopyOperation::isSameOrBelow("/a/b/../c", "/a/b"));
    }

    TEST_F(LocalCopyOperationTests, CopiesATreeAndKeepsTheSource)
    {
        const auto source = root_.path() / "source";
        write(source / "top.txt", "top");
        write(source / "inner" / "deep" / "deep.txt", std::string(3000, 'x'));
        std::filesystem::create_directories(source / "empty");
        const auto modified = std::filesystem::last_write_time(source / "top.txt") - std::chrono::hours{24};
        std::filesystem::last_write_time(source / "top.txt", modified);
        std::filesystem::create_directories(root_.path() / "target");

        LocalCopyOperation operation{options({entry(source, root_.path() / "target" / "source")}, false)};
        const auto result = workToEnd(operation);
        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(*result, Operation::WorkStatus::Complete);
        EXPECT_TRUE(operation.getFailed().empty());

        const auto copy = root_.path() / "target" / "source";
        EXPECT_EQ(read(copy / "top.txt"), "top");
        EXPECT_EQ(read(copy / "inner" / "deep" / "deep.txt"), std::string(3000, 'x'));
        EXPECT_TRUE(std::filesystem::is_directory(copy / "empty"));
        EXPECT_EQ(std::filesystem::last_write_time(copy / "top.txt"), modified);
        EXPECT_EQ(countEntries(copy), 3u) << "no partial file is left behind";
        EXPECT_EQ(read(source / "top.txt"), "top");

        EXPECT_EQ(scannedEntries_, 6u) << "source, top.txt, inner, deep, deep.txt and empty";
        EXPECT_EQ(scannedBytes_, 3003u);
        ASSERT_FALSE(progress_.empty());
        EXPECT_EQ(progress_.back().entriesDone, 6u);
        EXPECT_EQ(progress_.back().entriesTotal, 6u);
        EXPECT_EQ(progress_.back().bytesDone, 3003u);
        EXPECT_EQ(progress_.back().bytesTotal, 3003u);
    }

    TEST_F(LocalCopyOperationTests, TwoCopiesToOneDestinationAtTheSameTimeDoNotMix)
    {
        const std::string one(64u * 1024u, '1');
        const std::string two(64u * 1024u, '2');
        write(root_.path() / "one.txt", one);
        write(root_.path() / "two.txt", two);
        const auto target = root_.path() / "target.txt";
        const auto smallSteps = [this, &target](std::string const& source)
        {
            auto stepping = options({entry(root_.path() / source, target, true)}, false);
            stepping.chunkSize = 1024u;
            stepping.stepBudget = std::chrono::milliseconds{0};
            return stepping;
        };
        LocalCopyOperation first{smallSteps("one.txt")};
        LocalCopyOperation second{smallSteps("two.txt")};
        const auto step = [](LocalCopyOperation& operation, bool& ended)
        {
            const auto result = ended ? Operation::WorkStatus::Complete : operation.work();
            ended = !result.has_value() || *result == Operation::WorkStatus::Complete;
        };
        bool firstEnded = false;
        bool secondEnded = false;
        for (int round = 0; round < 1000 && !(firstEnded && secondEnded); ++round)
        {
            step(first, firstEnded);
            step(second, secondEnded);
        }
        ASSERT_TRUE(firstEnded && secondEnded);
        EXPECT_TRUE(first.getFailed().empty());
        EXPECT_TRUE(second.getFailed().empty());
        const auto content = read(target);
        EXPECT_TRUE(content == one || content == two) << "the target holds parts of both";
        EXPECT_EQ(countEntries(root_.path()), 3u) << "no partial file is left behind";
    }

    TEST_F(LocalCopyOperationTests, LinksAreCopiedAsLinks)
    {
        const auto outside = root_.path() / "outside";
        write(outside / "file.txt", "outside");
        const auto source = root_.path() / "source";
        std::filesystem::create_directories(source);
        if (!makeDirectoryLink(source / "directoryLink", outside))
            GTEST_SKIP() << "links cannot be created here";
        std::filesystem::create_symlink(outside / "file.txt", source / "fileLink");

        LocalCopyOperation operation{options({entry(source, root_.path() / "copy")}, false)};
        const auto result = workToEnd(operation);
        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_TRUE(operation.getFailed().empty());

        const auto copy = root_.path() / "copy";
        EXPECT_TRUE(std::filesystem::is_symlink(copy / "directoryLink"));
        EXPECT_TRUE(std::filesystem::is_symlink(copy / "fileLink"));
        EXPECT_EQ(std::filesystem::read_symlink(copy / "fileLink"), outside / "file.txt");
        EXPECT_EQ(countEntries(outside), 1u) << "nothing is written through a link";
    }

#ifdef _WIN32
    TEST_F(LocalCopyOperationTests, AJunctionIsCopiedAsAJunction)
    {
        const auto outside = root_.path() / "outside";
        write(outside / "file.txt", "outside");
        const auto source = root_.path() / "source";
        write(source / "plain.txt", "plain");
        const auto command =
            "cmd /c mklink /J \"" + (source / "junction").string() + "\" \"" + outside.string() + "\" >nul";
        ASSERT_EQ(std::system(command.c_str()), 0);

        LocalCopyOperation operation{options({entry(source, root_.path() / "copy")}, false)};
        const auto result = workToEnd(operation);
        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_TRUE(operation.getFailed().empty());

        const auto copy = root_.path() / "copy";
        std::error_code error{};
        EXPECT_EQ(Utility::noFollowKindOf(copy / "junction", error), Utility::NoFollowKind::Link);
        EXPECT_TRUE(std::filesystem::equivalent(copy / "junction", outside));
        EXPECT_EQ(read(copy / "plain.txt"), "plain");
        EXPECT_EQ(countEntries(outside), 1u) << "nothing is written through the junction";
    }
#endif

    TEST_F(LocalCopyOperationTests, ACopyOntoItselfTakesAFreeName)
    {
        write(root_.path() / "report.txt", "report");
        write(root_.path() / "folder" / "inside.txt", "inside");

        LocalCopyOperation first{options(
            {entry(root_.path() / "report.txt", root_.path() / "report.txt"),
             entry(root_.path() / "folder", root_.path() / "folder")},
            false
        )};
        ASSERT_TRUE(workToEnd(first).has_value());
        LocalCopyOperation second{options({entry(root_.path() / "report.txt", root_.path() / "report.txt")}, false)};
        ASSERT_TRUE(workToEnd(second).has_value());

        EXPECT_EQ(read(root_.path() / "report (copy).txt"), "report");
        EXPECT_EQ(read(root_.path() / "report (copy 2).txt"), "report");
        EXPECT_EQ(read(root_.path() / "folder (copy)" / "inside.txt"), "inside");
        EXPECT_EQ(read(root_.path() / "report.txt"), "report");
    }

    TEST_F(LocalCopyOperationTests, ADirectoryIsNotCopiedIntoItself)
    {
        write(root_.path() / "folder" / "inside.txt", "inside");

        for (bool const move : {false, true})
        {
            LocalCopyOperation operation{
                options({entry(root_.path() / "folder", root_.path() / "folder" / "folder")}, move)
            };
            const auto result = workToEnd(operation);
            ASSERT_FALSE(result.has_value()) << "move: " << move;
            EXPECT_EQ(result.error().type, Operation::ErrorType::CopyFailed);
            ASSERT_EQ(operation.getFailed().size(), 1u);
            EXPECT_EQ(operation.getFailed().front().second.type, Operation::ErrorType::CopyIntoItself);
            EXPECT_EQ(countEntries(root_.path() / "folder"), 1u);
        }
    }

    TEST_F(LocalCopyOperationTests, ADirectoryIsNotCopiedIntoItselfThroughALink)
    {
        const auto folder = root_.path() / "folder";
        write(folder / "inside" / "file", "content");
        if (!makeDirectoryLink(root_.path() / "way", folder / "inside"))
            GTEST_SKIP() << "No permission to create symlinks";
        for (const bool move : {false, true})
        {
            LocalCopyOperation operation{options({entry(folder, root_.path() / "way" / "folder")}, move)};
            EXPECT_FALSE(workToEnd(operation).has_value()) << move;
            ASSERT_EQ(operation.getFailed().size(), 1u) << move;
            EXPECT_EQ(operation.getFailed().front().second.type, Operation::ErrorType::CopyIntoItself) << move;
            EXPECT_EQ(countEntries(folder / "inside"), 1u) << move;
        }
    }

    TEST_F(LocalCopyOperationTests, ANameAsLongAsTheFileSystemAllowsIsCopied)
    {
        const auto name = std::string(251, 'n') + ".txt";
        write(Utility::extendedLengthPath(root_.path() / "from" / name), "new");
        write(Utility::extendedLengthPath(root_.path() / "to" / name), "old");
        LocalCopyOperation operation{
            options({entry(root_.path() / "from" / name, root_.path() / "to" / name, true)}, false)
        };
        const auto result = workToEnd(operation);
        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(read(Utility::extendedLengthPath(root_.path() / "to" / name)), "new");
        EXPECT_EQ(countEntries(root_.path() / "to"), 1u);
    }

    TEST_F(LocalCopyOperationTests, ADirectoryOfWhichAFileFailsArrivesInPart)
    {
        const auto source = root_.path() / "folder";
        write(source / "good", "good");
        write(source / "bad", "bad");
        // Nothing replaces a directory by a file.
        std::filesystem::create_directories(root_.path() / "target" / "bad" / "inside");
        LocalCopyOperation operation{options({entry(source, root_.path() / "target", true)}, false)};
        const auto result = workToEnd(operation);
        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(operation.getFailed().size(), 1u);
        EXPECT_EQ(read(root_.path() / "target" / "good"), "good");
    }

    TEST_F(LocalCopyOperationTests, ADirectoryOfWhichNothingArrivesFails)
    {
        write(root_.path() / "folder" / "file", "file");
        // Nothing replaces a directory by a file.
        std::filesystem::create_directories(root_.path() / "target" / "folder" / "file");
        LocalCopyOperation operation{
            options({entry(root_.path() / "folder", root_.path() / "target" / "folder", true)}, false)
        };
        EXPECT_FALSE(workToEnd(operation).has_value());
        EXPECT_EQ(operation.getFailed().size(), 1u);
    }

    TEST_F(LocalCopyOperationTests, AFileThatAppearsWhileItIsCopiedStays)
    {
        const auto target = root_.path() / "target";
        write(root_.path() / "file", std::string(64, 'x'));
        write(root_.path() / "folder" / "file", std::string(64, 'x'));
        std::filesystem::create_directories(target);
        for (
            auto const& [name, file] :
            std::map<std::string, std::filesystem::path>{{"file", "file"}, {"folder", "folder/file"}}
        )
        {
            auto settings = options({entry(root_.path() / name, target / name)}, false);
            settings.stepBudget = std::chrono::milliseconds{0};
            settings.progressInterval = std::chrono::milliseconds{0};
            settings.chunkSize = 8u;
            LocalCopyOperation operation{std::move(settings)};
            ASSERT_TRUE(workUntilBytes(operation, 8u)) << name;
            write(target / file, "of another program");

            std::ignore = workToEnd(operation);
            ASSERT_EQ(operation.getFailed().size(), 1u) << name;
            EXPECT_EQ(operation.getFailed().front().second.type, Operation::ErrorType::FileExists) << name;
            EXPECT_EQ(read(target / file), "of another program") << name;
            EXPECT_EQ(countEntries((target / file).parent_path()), 1u) << name;
            std::filesystem::remove_all(target / name);
        }
    }

    TEST_F(LocalCopyOperationTests, ACancelTellsWhatWasRenamedByThen)
    {
        constexpr std::size_t files = 20u;
        std::filesystem::create_directories(root_.path() / "target");
        std::vector<SharedData::LocalCopyEntry> entries{};
        for (std::size_t index = 0; index < files; ++index)
        {
            const auto name = std::to_string(index);
            write(root_.path() / "source" / name, name);
            entries.push_back(entry(root_.path() / "source" / name, root_.path() / "target" / name));
        }
        auto settings = options(std::move(entries), true);
        settings.stepBudget = std::chrono::milliseconds{0};
        LocalCopyOperation operation{std::move(settings)};
        for (int step = 0; step < 7; ++step)
            std::ignore = operation.work();
        ASSERT_TRUE(operation.cancel(true).has_value());

        const auto arrived = countEntries(root_.path() / "target");
        EXPECT_GT(arrived, 0u);
        EXPECT_LT(arrived, files);
        ASSERT_FALSE(progress_.empty());
        EXPECT_TRUE(progress_.back().isWhatArrived);
        EXPECT_EQ(progress_.back().entriesDone, arrived);
        EXPECT_EQ(progress_.back().entriesTotal, files);
    }

    TEST_F(LocalCopyOperationTests, ACancelCountsWhatIsInARenamedDirectory)
    {
        const auto target = root_.path() / "target" / "folder";
        for (auto const* const name : {"1", "2", "3"})
        {
            write(root_.path() / "folder" / "a" / name, "content");
            write(root_.path() / "folder" / "b" / name, "content");
        }
        std::filesystem::create_directories(target);
        auto settings = options({entry(root_.path() / "folder", target, true)}, true);
        settings.stepBudget = std::chrono::milliseconds{0};
        LocalCopyOperation operation{std::move(settings)};
        for (int step = 0; step < 1000 && countEntries(target) == 0u; ++step)
            std::ignore = operation.work();
        ASSERT_EQ(countEntries(target), 1u);
        ASSERT_TRUE(operation.cancel(true).has_value());
        ASSERT_FALSE(progress_.empty());
        EXPECT_EQ(progress_.back().entriesDone, 4u);
    }

    /**
     * @brief Needs one directory under two names with different devices. The environment variable
     *        NUI_SFTP_TEST_TWO_DEVICES names a directory whose "disk" and "pool" are the same, as with an overlay.
     */
    TEST_F(LocalCopyOperationTests, WhatIsMovedOntoItselfThroughAnotherDeviceStays)
    {
        auto const* const variable = std::getenv("NUI_SFTP_TEST_TWO_DEVICES");
        if (variable == nullptr)
            GTEST_SKIP() << "NUI_SFTP_TEST_TWO_DEVICES is not set";
        const std::filesystem::path base{variable};
        write(base / "pool" / "file", "content");
        write(base / "pool" / "folder" / "inner", "content");
        std::filesystem::create_directories(base / "pool" / "folder" / "empty");
        std::filesystem::create_symlink("file", base / "pool" / "link");
        for (auto const* const name : {"file", "folder", "link"})
        {
            LocalCopyOperation operation{options({entry(base / "disk" / name, base / "pool" / name, true)}, true)};
            EXPECT_FALSE(workToEnd(operation).has_value()) << name;
            ASSERT_EQ(operation.getFailed().size(), 1u) << name;
            EXPECT_EQ(operation.getFailed().front().second.type, Operation::ErrorType::CopyIntoItself) << name;
        }
        EXPECT_EQ(read(base / "pool" / "file"), "content");
        EXPECT_EQ(read(base / "pool" / "folder" / "inner"), "content");
        EXPECT_TRUE(std::filesystem::exists(base / "pool" / "folder" / "empty"));
        EXPECT_TRUE(std::filesystem::is_symlink(base / "pool" / "link"));
        EXPECT_EQ(countEntries(base / "pool"), 3u);
    }

#ifdef __linux__
    /**
     * @brief Runs the test above in a mount namespace of its own, with an overlay whose upper directory is the disk.
     */
    TEST_F(LocalCopyOperationTests, WhatIsMovedOntoItselfThroughAnOverlayStays)
    {
        constexpr int noOverlay = 77;
        for (auto const* const name : {"lower", "disk", "work", "pool"})
            std::filesystem::create_directories(root_.path() / name);
        const auto script = root_.path() / "run.sh";
        write(
            script,
            "cd \"$1\" || exit 77\n"
            "mount -t overlay overlay -o lowerdir=lower,upperdir=disk,workdir=work pool || exit 77\n"
            "NUI_SFTP_TEST_TWO_DEVICES=\"$1\" exec \"$2\" "
            "--gtest_filter=LocalCopyOperationTests.WhatIsMovedOntoItselfThroughAnotherDeviceStays\n"
        );
        const auto command = fmt::format(
            "unshare --map-root-user --mount sh '{}' '{}' '{}' > '{}' 2>&1 || exit $?",
            script.string(),
            root_.path().string(),
            std::filesystem::read_symlink("/proc/self/exe").string(),
            (root_.path() / "output.txt").string()
        );
        const auto status = std::system(command.c_str());
        const auto output = read(root_.path() / "output.txt");
        if (WIFEXITED(status) && (WEXITSTATUS(status) == noOverlay || !output.contains("[==========]")))
            GTEST_SKIP() << "No overlay can be mounted here: " << output;
        EXPECT_EQ(status, 0) << output;
        EXPECT_TRUE(output.contains("[  PASSED  ] 1 test")) << output;
    }
#endif

    TEST_F(LocalCopyOperationTests, ADirectoryIsNotMergedWithTheOneItLiesIn)
    {
        const auto outer = root_.path() / "foo";
        const auto inner = outer / "foo";
        for (const bool move : {false, true})
        {
            write(inner / "x", "upper");
            write(inner / "foo" / "x", "lower");
            LocalCopyOperation operation{options({entry(inner, outer, true)}, move)};
            const auto result = workToEnd(operation);

            EXPECT_FALSE(result.has_value());
            ASSERT_EQ(operation.getFailed().size(), 1u);
            EXPECT_EQ(operation.getFailed().front().second.type, Operation::ErrorType::CopyIntoItself);
            EXPECT_EQ(read(inner / "x"), "upper");
            EXPECT_EQ(read(inner / "foo" / "x"), "lower");
            EXPECT_FALSE(std::filesystem::exists(outer / "x"));
        }
    }

    TEST_F(LocalCopyOperationTests, ADirectoryIsMovedUpIntoTheOneItLiesIn)
    {
        const auto top = root_.path() / "foo";
        for (auto const& inner : {top / "foo", top / "deeper" / "foo"})
        {
            write(inner / "a", "a");
            write(inner / "sub" / "b", "b");
            write(top / "stays", "stays");
            LocalCopyOperation operation{options({entry(inner, top, true)}, true)};
            ASSERT_TRUE(workToEnd(operation).has_value()) << inner;

            EXPECT_TRUE(operation.getFailed().empty()) << inner;
            EXPECT_EQ(read(top / "a"), "a") << inner;
            EXPECT_EQ(read(top / "sub" / "b"), "b") << inner;
            EXPECT_EQ(read(top / "stays"), "stays") << inner;
            EXPECT_FALSE(std::filesystem::exists(inner)) << inner;
            std::filesystem::remove_all(top);
        }
    }

    TEST_F(LocalCopyOperationTests, ADirectoryThatContainsItsOwnPlaceIsNotMovedUp)
    {
        const auto top = root_.path() / "foo";
        const auto inner = top / "deeper" / "foo";
        write(inner / "deeper" / "foo" / "x", "lower");
        write(inner / "x", "upper");
        LocalCopyOperation operation{options({entry(inner, top, true)}, true)};
        EXPECT_FALSE(workToEnd(operation).has_value());
        ASSERT_EQ(operation.getFailed().size(), 1u);
        EXPECT_EQ(operation.getFailed().front().second.type, Operation::ErrorType::CopyIntoItself);
        EXPECT_EQ(read(inner / "x"), "upper");
        EXPECT_EQ(read(inner / "deeper" / "foo" / "x"), "lower");
    }

    TEST_F(LocalCopyOperationTests, AFileReplacesALinkToTheDirectoryItLiesIn)
    {
        for (const bool move : {false, true})
        {
            const auto directory = root_.path() / "opt" / "tool";
            write(directory / "tool", "program");
            std::filesystem::create_directories(root_.path() / "bin");
            if (!makeDirectoryLink(root_.path() / "bin" / "tool", directory))
                GTEST_SKIP() << "No permission to create symlinks";
            LocalCopyOperation operation{
                options({entry(directory / "tool", root_.path() / "bin" / "tool", true)}, move)
            };
            ASSERT_TRUE(workToEnd(operation).has_value()) << move;
            EXPECT_FALSE(std::filesystem::is_symlink(root_.path() / "bin" / "tool")) << move;
            EXPECT_EQ(read(root_.path() / "bin" / "tool"), "program") << move;
            EXPECT_EQ(std::filesystem::exists(directory / "tool"), !move);
            std::filesystem::remove_all(root_.path() / "bin");
        }
    }

    TEST_F(LocalCopyOperationTests, ADirectoryThatALinkLeadsToIsKnownAsTheSame)
    {
        write(root_.path() / "foo" / "foo" / "x", "content");
        if (!makeDirectoryLink(root_.path() / "link", root_.path()))
            GTEST_SKIP() << "No permission to create symlinks";
        const auto outer = root_.path() / "foo";
        for (
            auto const& item : {
                entry(outer / "foo", root_.path() / "link" / "foo", true),
                entry(outer, root_.path() / "link" / "foo" / "foo" / "foo", true),
            }
        )
        {
            LocalCopyOperation operation{options({item}, false)};
            std::ignore = workToEnd(operation);
            ASSERT_EQ(operation.getFailed().size(), 1u);
            EXPECT_EQ(operation.getFailed().front().second.type, Operation::ErrorType::CopyIntoItself);
            EXPECT_EQ(countEntries(outer), 1u);
            EXPECT_EQ(countEntries(outer / "foo"), 1u);
        }
    }

    TEST_F(LocalCopyOperationTests, ALinkNeverReplacesTheFileItLeadsTo)
    {
        const auto from = root_.path() / "from";
        const auto to = root_.path() / "to";
        for (const bool move : {false, true})
        {
            for (auto const* const directory : {"single", "tree"})
            {
                std::filesystem::remove_all(from);
                std::filesystem::remove_all(to);
                write(to / directory / "report", "precious");
                std::filesystem::create_directories(from / directory);
                // One points there directly, one by another link.
                std::error_code error{};
                std::filesystem::create_symlink(to / directory / "report", from / "chain", error);
                if (error)
                    GTEST_SKIP() << "No permission to create symlinks";
                const auto relativeTarget = std::filesystem::path{"../../to"} / directory / "report";
                for (auto const& target : {relativeTarget, from / "chain"})
                {
                    std::filesystem::remove(from / directory / "report");
                    std::filesystem::create_symlink(target, from / directory / "report");
                    const auto item = std::string_view{directory} == "single"
                        ? entry(from / directory / "report", to / directory / "report", true)
                        : entry(from / directory, to / directory, true);
                    LocalCopyOperation operation{options({item}, move)};
                    std::ignore = workToEnd(operation);

                    EXPECT_EQ(operation.getFailed().size(), 1u) << directory << move << target;
                    EXPECT_FALSE(std::filesystem::is_symlink(to / directory / "report")) << directory << move << target;
                    EXPECT_EQ(read(to / directory / "report"), "precious") << directory << move << target;
                    EXPECT_TRUE(std::filesystem::is_symlink(from / directory / "report"));
                }
            }
        }
    }

    TEST_F(LocalCopyOperationTests, ALinkNeverReplacesTheLinkItPointsTo)
    {
        write(root_.path() / "file", "content");
        std::filesystem::create_directories(root_.path() / "to");
        std::error_code error{};
        std::filesystem::create_symlink(root_.path() / "file", root_.path() / "to" / "link", error);
        if (error)
            GTEST_SKIP() << "No permission to create symlinks";
        std::filesystem::create_symlink(root_.path() / "to" / "link", root_.path() / "link");
        LocalCopyOperation operation{
            options({entry(root_.path() / "link", root_.path() / "to" / "link", true)}, false)
        };
        std::ignore = workToEnd(operation);
        EXPECT_EQ(operation.getFailed().size(), 1u);
        EXPECT_EQ(read(root_.path() / "to" / "link"), "content");
    }

    TEST_F(LocalCopyOperationTests, ALinkNeverReplacesALinkOnItsWay)
    {
        const auto from = root_.path() / "from";
        const auto to = root_.path() / "to";
        write(root_.path() / "data" / "file", "content");
        std::filesystem::create_directories(from);
        std::filesystem::create_directories(to);
        std::error_code error{};
        std::filesystem::create_symlink(root_.path() / "data" / "file", to / "file", error);
        if (error || !makeDirectoryLink(to / "directory", root_.path() / "data"))
            GTEST_SKIP() << "No permission to create symlinks";
        std::filesystem::create_symlink("../to/file", from / "next");
        std::filesystem::create_symlink("next", from / "file");
        std::filesystem::create_symlink(to / "directory" / "file", from / "directory");
        for (const bool move : {false, true})
        {
            for (auto const* const name : {"file", "directory"})
            {
                LocalCopyOperation operation{options({entry(from / name, to / name, true)}, move)};
                std::ignore = workToEnd(operation);
                EXPECT_EQ(operation.getFailed().size(), 1u) << name << move;
                EXPECT_TRUE(std::filesystem::is_symlink(from / name)) << name << move;
            }
            EXPECT_EQ(read(to / "file"), "content") << move;
            EXPECT_EQ(read(to / "directory" / "file"), "content") << move;
        }
    }

    TEST_F(LocalCopyOperationTests, ALinkNeverReplacesALinkToADirectoryOnItsWay)
    {
        const auto root = root_.path();
        write(root / "data" / "sub" / "file", "content");
        for (auto const* const name : {"from", "to", "between"})
            std::filesystem::create_directories(root / name);
        if (!makeDirectoryLink(root / "to" / "link", root / "data") ||
            !makeDirectoryLink(root / "between" / "link", root / "to" / "link" / "sub"))
            GTEST_SKIP() << "No permission to create symlinks";
        std::error_code error{};
        std::filesystem::create_symlink(root / "between" / "link" / "file", root / "from" / "link", error);
        if (error)
            GTEST_SKIP() << "No permission to create symlinks";
        for (const bool move : {false, true})
        {
            LocalCopyOperation operation{options({entry(root / "from" / "link", root / "to" / "link", true)}, move)};
            std::ignore = workToEnd(operation);
            EXPECT_EQ(operation.getFailed().size(), 1u) << move;
            EXPECT_EQ(read(root / "to" / "link" / "sub" / "file"), "content") << move;
            EXPECT_EQ(read(root / "from" / "link"), "content") << move;
        }
    }

    TEST_F(LocalCopyOperationTests, ALinkNeverReplacesAFileItLeadsToFromItsNewPlace)
    {
        const auto root = root_.path();
        write(root / "to" / "report", "content");
        write(root / "from" / "latest", "other");
        std::error_code error{};
        std::filesystem::create_symlink("latest", root / "from" / "report", error);
        if (error)
            GTEST_SKIP() << "No permission to create symlinks";
        std::filesystem::create_symlink("report", root / "to" / "latest");
        for (const bool move : {false, true})
        {
            LocalCopyOperation operation{
                options({entry(root / "from" / "report", root / "to" / "report", true)}, move)
            };
            std::ignore = workToEnd(operation);
            EXPECT_EQ(operation.getFailed().size(), 1u) << move;
            EXPECT_EQ(read(root / "to" / "report"), "content") << move;
            EXPECT_EQ(read(root / "from" / "report"), "other") << move;
        }
    }

    TEST_F(LocalCopyOperationTests, ARelativeLinkReplacesAFileItLeadsPast)
    {
        const auto root = root_.path();
        write(root / "to" / "report", "old");
        write(root / "to" / "latest", "content");
        std::filesystem::create_directories(root / "from");
        std::error_code error{};
        std::filesystem::create_symlink("../from/../to/./latest", root / "from" / "report", error);
        if (error)
            GTEST_SKIP() << "No permission to create symlinks";
        LocalCopyOperation operation{options({entry(root / "from" / "report", root / "to" / "report", true)}, false)};
        ASSERT_TRUE(workToEnd(operation).has_value());
        EXPECT_TRUE(operation.getFailed().empty());
        EXPECT_EQ(read(root / "to" / "report"), "content");
    }

    TEST_F(LocalCopyOperationTests, LinksThatLeadToEachOtherAreCopied)
    {
        std::filesystem::create_directories(root_.path() / "to");
        std::error_code error{};
        std::filesystem::create_symlink("second", root_.path() / "first", error);
        if (error)
            GTEST_SKIP() << "No permission to create symlinks";
        std::filesystem::create_symlink("first", root_.path() / "second");
        write(root_.path() / "to" / "first", "old");
        LocalCopyOperation operation{
            options({entry(root_.path() / "first", root_.path() / "to" / "first", true)}, false)
        };
        ASSERT_TRUE(workToEnd(operation).has_value());
        EXPECT_EQ(std::filesystem::read_symlink(root_.path() / "to" / "first"), "second");
    }

    TEST_F(LocalCopyOperationTests, ALinkReplacesAnotherLinkToTheSameFile)
    {
        write(root_.path() / "file", "content");
        std::filesystem::create_directories(root_.path() / "to");
        std::error_code error{};
        std::filesystem::create_symlink(root_.path() / "file", root_.path() / "link", error);
        if (error)
            GTEST_SKIP() << "No permission to create symlinks";
        std::filesystem::create_symlink("../file", root_.path() / "to" / "link");
        LocalCopyOperation operation{
            options({entry(root_.path() / "link", root_.path() / "to" / "link", true)}, false)
        };
        ASSERT_TRUE(workToEnd(operation).has_value());
        EXPECT_TRUE(operation.getFailed().empty());
        EXPECT_EQ(std::filesystem::read_symlink(root_.path() / "to" / "link"), root_.path() / "file");
    }

    TEST_F(LocalCopyOperationTests, AnExistingDestinationIsKeptWithoutConsent)
    {
        write(root_.path() / "source.txt", "new");
        write(root_.path() / "target" / "source.txt", "old");
        write(root_.path() / "other.txt", "other");

        LocalCopyOperation operation{options(
            {entry(root_.path() / "source.txt", root_.path() / "target" / "source.txt"),
             entry(root_.path() / "other.txt", root_.path() / "target" / "other.txt")},
            true
        )};
        const auto result = workToEnd(operation);
        ASSERT_TRUE(result.has_value()) << "the other entry arrived";
        ASSERT_EQ(operation.getFailed().size(), 1u);
        EXPECT_EQ(operation.getFailed().front().second.type, Operation::ErrorType::FileExists);
        EXPECT_EQ(read(root_.path() / "target" / "source.txt"), "old");
        EXPECT_EQ(read(root_.path() / "source.txt"), "new");
        EXPECT_EQ(read(root_.path() / "target" / "other.txt"), "other");
        EXPECT_FALSE(std::filesystem::exists(root_.path() / "other.txt"));
    }

    TEST_F(LocalCopyOperationTests, ConsentReplacesAFileAndMergesADirectory)
    {
        write(root_.path() / "source.txt", "new");
        write(root_.path() / "target" / "source.txt", "old");
        write(root_.path() / "folder" / "a.txt", "new a");
        write(root_.path() / "target" / "folder" / "a.txt", "old a");
        write(root_.path() / "target" / "folder" / "b.txt", "old b");

        LocalCopyOperation operation{options(
            {entry(root_.path() / "source.txt", root_.path() / "target" / "source.txt", true),
             entry(root_.path() / "folder", root_.path() / "target" / "folder", true)},
            false
        )};
        const auto result = workToEnd(operation);
        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_TRUE(operation.getFailed().empty());
        EXPECT_EQ(read(root_.path() / "target" / "source.txt"), "new");
        EXPECT_EQ(read(root_.path() / "target" / "folder" / "a.txt"), "new a");
        EXPECT_EQ(read(root_.path() / "target" / "folder" / "b.txt"), "old b");
    }

    TEST_F(LocalCopyOperationTests, AFileAndADirectoryNeverReplaceEachOther)
    {
        write(root_.path() / "name", "file");
        write(root_.path() / "target" / "name" / "inside.txt", "inside");

        LocalCopyOperation operation{options({entry(root_.path() / "name", root_.path() / "target" / "name", true)}, true)};
        ASSERT_FALSE(workToEnd(operation).has_value());
        ASSERT_EQ(operation.getFailed().size(), 1u);
        EXPECT_EQ(operation.getFailed().front().second.type, Operation::ErrorType::OperationNotPossibleOnFileType);
        EXPECT_EQ(read(root_.path() / "name"), "file");
        EXPECT_EQ(read(root_.path() / "target" / "name" / "inside.txt"), "inside");
    }

    TEST_F(LocalCopyOperationTests, AMoveRenamesWithoutScanning)
    {
        write(root_.path() / "file.txt", "file");
        write(root_.path() / "folder" / "inner" / "inside.txt", "inside");
        std::filesystem::create_directories(root_.path() / "target");

        LocalCopyOperation operation{options(
            {entry(root_.path() / "file.txt", root_.path() / "target" / "file.txt"),
             entry(root_.path() / "folder", root_.path() / "target" / "folder")},
            true
        )};
        const auto result = workToEnd(operation);
        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_TRUE(operation.getFailed().empty());
        EXPECT_FALSE(std::filesystem::exists(root_.path() / "file.txt"));
        EXPECT_FALSE(std::filesystem::exists(root_.path() / "folder"));
        EXPECT_EQ(read(root_.path() / "target" / "file.txt"), "file");
        EXPECT_EQ(read(root_.path() / "target" / "folder" / "inner" / "inside.txt"), "inside");
        EXPECT_EQ(scannedEntries_, 2u) << "each rename counts as one entry, nothing below is walked";
        ASSERT_FALSE(progress_.empty());
        EXPECT_EQ(progress_.back().entriesDone, 2u);
    }

    TEST_F(LocalCopyOperationTests, AMoveIntoAnExistingDirectoryMergesAndRemovesTheSource)
    {
        write(root_.path() / "folder" / "a.txt", "new a");
        write(root_.path() / "folder" / "sub" / "c.txt", "c");
        write(root_.path() / "target" / "folder" / "b.txt", "old b");

        LocalCopyOperation operation{
            options({entry(root_.path() / "folder", root_.path() / "target" / "folder", true)}, true)
        };
        const auto result = workToEnd(operation);
        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_TRUE(operation.getFailed().empty());
        EXPECT_FALSE(std::filesystem::exists(root_.path() / "folder"));
        EXPECT_EQ(read(root_.path() / "target" / "folder" / "a.txt"), "new a");
        EXPECT_EQ(read(root_.path() / "target" / "folder" / "b.txt"), "old b");
        EXPECT_EQ(read(root_.path() / "target" / "folder" / "sub" / "c.txt"), "c");
    }

    TEST_F(LocalCopyOperationTests, AMoveIntoAnExistingDirectoryRenamesItsItems)
    {
        write(root_.path() / "folder" / "a.txt", "new a");
        write(root_.path() / "target" / "folder" / "b.txt", "old b");
        std::filesystem::create_hard_link(root_.path() / "folder" / "a.txt", root_.path() / "witness.txt");

        LocalCopyOperation operation{
            options({entry(root_.path() / "folder", root_.path() / "target" / "folder", true)}, true)
        };
        const auto result = workToEnd(operation);
        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_TRUE(operation.getFailed().empty());
        EXPECT_FALSE(std::filesystem::exists(root_.path() / "folder"));
        EXPECT_TRUE(std::filesystem::equivalent(root_.path() / "target" / "folder" / "a.txt", root_.path() / "witness.txt"))
            << "the file is renamed, not copied";
    }

    TEST_F(LocalCopyOperationTests, NamesThatDifferInCaseAreTwoWhereTheFileSystemSaysSo)
    {
        write(root_.path() / "folder" / "Notes", "new upper");
        if (std::filesystem::exists(root_.path() / "folder" / "notes"))
            GTEST_SKIP() << "This file system ignores case";
        write(root_.path() / "folder" / "notes", "new lower");
        write(root_.path() / "target" / "folder" / "Notes", "old");
        write(root_.path() / "target" / "folder" / "notes", "old");
        for (const bool move : {false, true})
        {
            LocalCopyOperation operation{
                options({entry(root_.path() / "folder", root_.path() / "target" / "folder", true)}, move)
            };
            ASSERT_TRUE(workToEnd(operation).has_value());
            EXPECT_TRUE(operation.getFailed().empty());
            EXPECT_EQ(read(root_.path() / "target" / "folder" / "Notes"), "new upper");
            EXPECT_EQ(read(root_.path() / "target" / "folder" / "notes"), "new lower");
        }
        EXPECT_FALSE(std::filesystem::exists(root_.path() / "folder"));
    }

    TEST_F(LocalCopyOperationTests, EntriesOfOneRequestDoNotReplaceEachOther)
    {
        for (const bool move : {false, true})
        {
            write(root_.path() / "one" / "a.txt", "one");
            write(root_.path() / "two" / "a.txt", "two");
            write(root_.path() / "target" / "a.txt", "old");
            LocalCopyOperation operation{options(
                {
                    entry(root_.path() / "one" / "a.txt", root_.path() / "target" / "a.txt", true),
                    entry(root_.path() / "two" / "a.txt", root_.path() / "target" / "a.txt", true),
                },
                move
            )};
            ASSERT_TRUE(workToEnd(operation).has_value());
            ASSERT_EQ(operation.getFailed().size(), 1u);
            EXPECT_EQ(operation.getFailed().front().second.type, Operation::ErrorType::FileExists);
            EXPECT_EQ(read(root_.path() / "target" / "a.txt"), "one");
            EXPECT_EQ(read(root_.path() / "two" / "a.txt"), "two");
        }
    }

    TEST_F(LocalCopyOperationTests, EntriesThatMeetThroughALinkDoNotReplaceEachOther)
    {
        write(root_.path() / "one" / "a.txt", "one");
        write(root_.path() / "two" / "a.txt", "two");
        std::filesystem::create_directory(root_.path() / "target");
        std::filesystem::create_directory(root_.path() / "other");
        if (!makeDirectoryLink(root_.path() / "link", root_.path() / "target"))
            GTEST_SKIP() << "Links cannot be created here";
        write(root_.path() / "three" / "a.txt", "three");
        LocalCopyOperation operation{options(
            {
                entry(root_.path() / "one" / "a.txt", root_.path() / "target" / "a.txt", true),
                entry(root_.path() / "two" / "a.txt", root_.path() / "link" / "a.txt", true),
                entry(root_.path() / "three" / "a.txt", root_.path() / "other" / "a.txt", true),
            },
            true
        )};
        ASSERT_TRUE(workToEnd(operation).has_value());
        ASSERT_EQ(operation.getFailed().size(), 1u);
        EXPECT_EQ(operation.getFailed().front().second.type, Operation::ErrorType::FileExists);
        EXPECT_EQ(read(root_.path() / "target" / "a.txt"), "one");
        EXPECT_EQ(read(root_.path() / "two" / "a.txt"), "two");
        EXPECT_EQ(read(root_.path() / "other" / "a.txt"), "three") << "the same name elsewhere is no obstacle";
    }

    TEST_F(LocalCopyOperationTests, AFileThatEndsTooEarlyIsNoCopy)
    {
        for (const bool move : {false, true})
        {
            const auto source = root_.path() / "folder" / "big";
            const auto target = root_.path() / "target" / "folder" / "big";
            write(source, std::string(20 * 1024, 'c'));
            write(target, "old");
            if (move && !preventRenames(source.parent_path()))
                GTEST_SKIP() << "Files cannot be kept from being renamed here";
            auto settings = options({entry(root_.path() / "folder", root_.path() / "target" / "folder", true)}, move);
            settings.stepBudget = std::chrono::milliseconds{0};
            settings.progressInterval = std::chrono::milliseconds{0};
            settings.chunkSize = 1024;
            LocalCopyOperation operation{std::move(settings)};
            ASSERT_TRUE(workUntilBytes(operation, 4 * 1024));
            std::filesystem::permissions(source.parent_path(), std::filesystem::perms::owner_all);
            // The same as a disk that cannot read further, where the standard library calls that the end.
            std::filesystem::resize_file(source, 8 * 1024);
            EXPECT_FALSE(workToEnd(operation).has_value()) << "nothing arrived in the directory";
            ASSERT_EQ(operation.getFailed().size(), 1u);
            EXPECT_EQ(operation.getFailed().front().second.type, Operation::ErrorType::SourceFileNotGood);
            EXPECT_EQ(std::filesystem::file_size(source), 8u * 1024u);
            EXPECT_EQ(read(target), "old");
            EXPECT_EQ(countEntries(target.parent_path()), 1u) << "no partial file is left";
        }
    }

    TEST_F(LocalCopyOperationTests, WhatArrivedIsCountedWithWhatWasRefusedBefore)
    {
        for (const bool move : {false, true})
        {
            const auto from = root_.path() / (move ? "moved" : "copied");
            const auto target = root_.path() / "target" / from.filename();
            for (auto const* const name : {"a", "b", "folder/taken/1", "folder/taken/2"})
                write(from / name, name);
            write(target / "folder" / "taken", "a file");
            LocalCopyOperation operation{options(
                {entry(from / "a", target / "a"),
                    entry(from / "missing", target / "missing"),
                    entry(from / "b", target / "b"),
                    entry(from / "folder", target / "folder", true)},
                move
            )};
            ASSERT_TRUE(workToEnd(operation).has_value());
            EXPECT_EQ(operation.getFailed().size(), 2u);
            // Two files and the folder, but neither the directory in it nor its two files.
            EXPECT_EQ(operation.entryCount().arrived, 3u) << move;
            EXPECT_EQ(operation.entryCount().total, 7u) << move;
        }
    }

    TEST_F(LocalCopyOperationTests, WhatCannotBeRemovedFromItsPlaceDidNotArrive)
    {
        const auto locked = root_.path() / "folder" / "locked";
        write(locked / "file", "content");
        std::filesystem::create_directories(root_.path() / "target" / "folder" / "locked");
        if (!preventRenames(locked))
            GTEST_SKIP() << "Files cannot be kept from being removed here";
        LocalCopyOperation operation{
            options({entry(root_.path() / "folder", root_.path() / "target" / "folder", true)}, true)
        };
        const auto result = workToEnd(operation);
        std::filesystem::permissions(locked, std::filesystem::perms::owner_all);
        ASSERT_TRUE(result.has_value()) << result.error().toString();
        ASSERT_EQ(operation.getFailed().size(), 1u);
        EXPECT_EQ(operation.getFailed().front().second.type, Operation::ErrorType::DeleteFailed);
        EXPECT_EQ(operation.entryCount().arrived, 2u);
        EXPECT_EQ(operation.entryCount().total, 3u);
        EXPECT_EQ(read(root_.path() / "target" / "folder" / "locked" / "file"), "content");
        EXPECT_EQ(read(locked / "file"), "content");
    }

    TEST_F(LocalCopyOperationTests, WhatIsInARenamedDirectoryCountsAsArrived)
    {
        const auto folder = root_.path() / "folder";
        for (auto const* const name : {"1", "2", "3"})
            write(folder / "deep" / name, name);
        write(folder / "blocked", "file");
        std::filesystem::create_directories(root_.path() / "target" / "folder" / "blocked");
        write(root_.path() / "other", "other");
        LocalCopyOperation operation{options(
            {entry(folder, root_.path() / "target" / "folder", true),
                entry(root_.path() / "other", root_.path() / "target" / "other")},
            true
        )};
        ASSERT_TRUE(workToEnd(operation).has_value());
        EXPECT_EQ(operation.getFailed().size(), 1u);
        // The other file, the folder itself, the directory in it and its three files.
        EXPECT_EQ(operation.entryCount().arrived, 6u);
        EXPECT_EQ(operation.entryCount().total, 7u);
    }

    TEST_F(LocalCopyOperationTests, WhatTheCopyMayHaveReplacedUnderAnotherNameStays)
    {
        // As in a pool that has the source on one of its disks: the path of the source leads to the copy then.
        const auto source = root_.path() / "folder" / "big";
        const auto target = root_.path() / "target" / "folder" / "big";
        const std::string content(20 * 1024, 'c');
        write(source, content);
        write(target, "old");
        if (!preventRenames(source.parent_path()))
            GTEST_SKIP() << "Files cannot be kept from being renamed here";
        auto settings = options({entry(root_.path() / "folder", root_.path() / "target" / "folder", true)}, true);
        settings.stepBudget = std::chrono::milliseconds{0};
        settings.progressInterval = std::chrono::milliseconds{0};
        settings.chunkSize = 1024;
        LocalCopyOperation operation{std::move(settings)};
        ASSERT_TRUE(workUntilBytes(operation, 4 * 1024));
        std::filesystem::permissions(source.parent_path(), std::filesystem::perms::owner_all);
        const auto other = root_.path() / "other";
        write(other, content);
        std::filesystem::last_write_time(other, std::filesystem::last_write_time(source));
        std::filesystem::rename(other, source);

        ASSERT_TRUE(workToEnd(operation).has_value());
        ASSERT_EQ(operation.getFailed().size(), 1u);
        EXPECT_EQ(operation.getFailed().front().second.type, Operation::ErrorType::ChangedSinceCompare);
        EXPECT_EQ(read(source), content);
        EXPECT_EQ(read(target), content);
    }

    TEST_F(LocalCopyOperationTests, ACancelDuringTheScanTellsThatTheRestIsLeft)
    {
        const auto target = root_.path() / "target";
        write(root_.path() / "file", "file");
        for (int index = 0; index < 50; ++index)
            write(root_.path() / "folder" / std::to_string(index), "content");
        std::filesystem::create_directories(target / "folder");
        for (const bool isFileFirst : {true, false})
        {
            write(root_.path() / "file", "file");
            std::vector<SharedData::LocalCopyEntry> entries{
                entry(root_.path() / "file", target / "file", true),
                entry(root_.path() / "folder", target / "folder", true),
            };
            if (!isFileFirst)
                std::swap(entries.front(), entries.back());
            auto settings = options(std::move(entries), true);
            settings.stepBudget = std::chrono::milliseconds{0};
            LocalCopyOperation operation{std::move(settings)};
            for (int step = 0; step < 100 && std::filesystem::exists(root_.path() / "file"); ++step)
                std::ignore = operation.work();
            // The scan of the directory has begun or is about to.
            std::ignore = operation.work();
            progress_.clear();
            ASSERT_TRUE(operation.cancel(true).has_value());
            ASSERT_FALSE(progress_.empty());
            EXPECT_EQ(progress_.back().entriesDone, 1u);
            EXPECT_GE(progress_.back().entriesTotal, 2u);
            EXPECT_EQ(countEntries(root_.path() / "folder"), 50u);
        }
    }

    TEST_F(LocalCopyOperationTests, AFileWrittenToWhileItIsCopiedStaysAtTheSource)
    {
        const auto source = root_.path() / "folder" / "big";
        const std::string content(20 * 1024, 'c');
        write(source, content);
        std::filesystem::create_directories(root_.path() / "target" / "folder");
        if (!preventRenames(source.parent_path()))
            GTEST_SKIP() << "Files cannot be kept from being renamed here";
        auto settings = options({entry(root_.path() / "folder", root_.path() / "target" / "folder", true)}, true);
        settings.stepBudget = std::chrono::milliseconds{0};
        settings.progressInterval = std::chrono::milliseconds{0};
        settings.chunkSize = 1024;
        LocalCopyOperation operation{std::move(settings)};
        ASSERT_TRUE(workUntilBytes(operation, 4 * 1024));
        std::filesystem::permissions(source.parent_path(), std::filesystem::perms::owner_all);
        const auto modified = std::filesystem::last_write_time(source);
        const auto changed = "new" + content.substr(3);
        write(source, changed);
        std::filesystem::last_write_time(source, modified + std::chrono::hours{1});
        ASSERT_TRUE(workToEnd(operation).has_value());
        ASSERT_EQ(operation.getFailed().size(), 1u);
        EXPECT_EQ(operation.getFailed().front().second.type, Operation::ErrorType::ChangedSinceCompare);
        // The folder arrived, the file is at both places.
        EXPECT_EQ(operation.entryCount().arrived, 1u);
        EXPECT_EQ(operation.entryCount().total, 2u);
        EXPECT_EQ(read(source), changed);
        EXPECT_EQ(read(root_.path() / "target" / "folder" / "big"), content);
    }

    TEST_F(LocalCopyOperationTests, AMoveOntoAnotherNameOfTheSameFileLosesNoContent)
    {
        const auto source = root_.path() / "folder";
        const auto target = root_.path() / "target" / "folder";
        std::filesystem::create_directories(target);
        write(source / "file", "content");
        write(source / "other", "new");
        write(target / "other", "old");
        std::filesystem::create_hard_link(source / "file", target / "file");
        write(root_.path() / "selected", "selected");
        std::filesystem::create_hard_link(root_.path() / "selected", root_.path() / "target" / "selected");
        LocalCopyOperation operation{options(
            {
                entry(source, target, true),
                entry(root_.path() / "selected", root_.path() / "target" / "selected", true),
            },
            true
        )};
        std::ignore = workToEnd(operation);
        EXPECT_EQ(read(target / "file"), "content");
        EXPECT_EQ(read(target / "other"), "new");
        EXPECT_EQ(read(root_.path() / "target" / "selected"), "selected");
#ifdef _WIN32
        // Windows gives up the old name, elsewhere such a rename does nothing.
        EXPECT_TRUE(operation.getFailed().empty());
        EXPECT_FALSE(std::filesystem::exists(source / "file"));
        EXPECT_FALSE(std::filesystem::exists(root_.path() / "selected"));
#else
        ASSERT_EQ(operation.getFailed().size(), 2u);
        for (auto const& [path, error] : operation.getFailed())
        {
            EXPECT_EQ(error.type, Operation::ErrorType::RenameFailure) << path;
            EXPECT_THAT(error.extraInfo.value_or(""), ::testing::HasSubstr("names of the same file"));
        }
        EXPECT_EQ(read(source / "file"), "content");
        EXPECT_EQ(read(root_.path() / "selected"), "selected");
#endif
    }

    TEST_F(LocalCopyOperationTests, TheSourceStaysWhenItsCopyIsNotComplete)
    {
        const auto source = root_.path() / "folder";
        const auto target = root_.path() / "target" / "folder";
        for (auto const* const name : {"cut", "gone", "good", "other kind"})
            write(source / name, "content");
        std::filesystem::create_directories(target);
        if (!preventRenames(source))
            GTEST_SKIP() << "Files cannot be kept from being renamed here";
        auto settings = options({entry(source, target, true)}, true);
        settings.stepBudget = std::chrono::milliseconds{0};
        LocalCopyOperation operation{std::move(settings)};
        for (int step = 0; step < 1000 && progressedEntries(target) < 4u; ++step)
            ASSERT_TRUE(operation.work().has_value());
        ASSERT_EQ(progressedEntries(target), 4u);
        std::filesystem::permissions(source, std::filesystem::perms::owner_all);
        // As after a drive that lost what it had said was written.
        std::filesystem::resize_file(target / "cut", 3u);
        std::filesystem::remove(target / "gone");
        std::filesystem::remove(target / "other kind");
        std::filesystem::create_directory(target / "other kind");
        std::ignore = workToEnd(operation);
        EXPECT_EQ(operation.getFailed().size(), 3u);
        for (auto const* const name : {"cut", "gone", "other kind"})
            EXPECT_EQ(read(source / name), "content") << name;
        EXPECT_FALSE(std::filesystem::exists(source / "good"));
        EXPECT_EQ(read(target / "good"), "content");
    }

    TEST_F(LocalCopyOperationTests, AMoveIntoADirectoryThatCannotBeListedWorks)
    {
        using std::filesystem::perms;
        const auto source = root_.path() / "folder";
        const auto target = root_.path() / "target" / "folder";
        write(source / "file", "content");
        std::filesystem::create_directories(target);
        if (!preventRenames(source))
            GTEST_SKIP() << "Files cannot be kept from being renamed here";
        auto settings = options({entry(source, target, true)}, true);
        settings.stepBudget = std::chrono::milliseconds{0};
        LocalCopyOperation operation{std::move(settings)};
        std::filesystem::permissions(target, perms::owner_write | perms::owner_exec);
        for (int step = 0; step < 1000 && !std::filesystem::exists(target / "file"); ++step)
            ASSERT_TRUE(operation.work().has_value());
        std::filesystem::permissions(source, perms::owner_all);
        const auto ended = workToEnd(operation);
        std::filesystem::permissions(target, perms::owner_all);
        EXPECT_TRUE(ended.has_value()) << ended.error().toString();
        EXPECT_TRUE(operation.getFailed().empty());
        EXPECT_EQ(read(target / "file"), "content");
        EXPECT_FALSE(std::filesystem::exists(source));
    }

    /**
     * @brief Needs one directory at two places. The environment variable NUI_SFTP_TEST_MOUNTED_TWICE names a directory
     *        whose "from/tree/Sub" and "to/tree/Sub" are the same, as after mount --bind.
     */
    TEST_F(LocalCopyOperationTests, ADirectoryMountedInsideTheDestinationAsWellStays)
    {
        auto const* const variable = std::getenv("NUI_SFTP_TEST_MOUNTED_TWICE");
        if (variable == nullptr)
            GTEST_SKIP() << "NUI_SFTP_TEST_MOUNTED_TWICE is not set";
        const std::filesystem::path base{variable};
        for (const bool move : {false, true})
        {
            write(base / "from" / "tree" / "Sub" / "file", "content");
            write(base / "from" / "tree" / "other", "other");
            LocalCopyOperation operation{options({entry(base / "from" / "tree", base / "to" / "tree", true)}, move)};
            std::ignore = workToEnd(operation);
            ASSERT_EQ(operation.getFailed().size(), 1u);
            EXPECT_EQ(operation.getFailed().front().second.type, Operation::ErrorType::CopyIntoItself);
            EXPECT_EQ(read(base / "from" / "tree" / "Sub" / "file"), "content");
            EXPECT_EQ(read(base / "to" / "tree" / "other"), "other");
        }
    }

#ifndef _WIN32
    TEST_F(LocalCopyOperationTests, AFileWhoseTimeCannotBeReadStaysAtTheSource)
    {
        const auto source = root_.path() / "folder" / "file";
        write(source, "content");
        // Later than the clock of some standard libraries goes.
        constexpr time_t year2286 = 10'000'000'000;
        const std::array<timespec, 2> times{timespec{.tv_sec = year2286}, timespec{.tv_sec = year2286}};
        ASSERT_EQ(::utimensat(AT_FDCWD, source.c_str(), times.data(), 0), 0);
        std::error_code error{};
        std::ignore = std::filesystem::last_write_time(source, error);
        if (!error)
            GTEST_SKIP() << "Such a time can be read here";
        std::filesystem::create_directories(root_.path() / "target" / "folder");
        if (!preventRenames(source.parent_path()))
            GTEST_SKIP() << "Files cannot be kept from being renamed here";
        LocalCopyOperation operation{
            options({entry(root_.path() / "folder", root_.path() / "target" / "folder", true)}, true)
        };
        ASSERT_TRUE(workToEnd(operation).has_value());
        std::filesystem::permissions(source.parent_path(), std::filesystem::perms::owner_all);
        ASSERT_EQ(operation.getFailed().size(), 1u);
        EXPECT_THAT(
            operation.getFailed().front().second.extraInfo.value_or(""), ::testing::HasSubstr("cannot tell whether")
        );
        EXPECT_EQ(read(source), "content");
        EXPECT_EQ(read(root_.path() / "target" / "folder" / "file"), "content");
    }
#endif

    TEST_F(LocalCopyOperationTests, WhatChangedOrCameSinceTheCopyStaysAtTheSource)
    {
#ifdef _WIN32
        GTEST_SKIP() << "Makes a directory read-only so that its files are copied instead of renamed";
#else
        const auto source = root_.path() / "folder" / "sub";
        const auto target = root_.path() / "target" / "folder" / "sub";
        for (auto const* const name : {"size", "time", "same", "deep/same"})
            write(source / name, "content");
        std::filesystem::create_symlink("first", source / "link");
        std::filesystem::create_symlink("first", source / "kept link");
        std::filesystem::create_directories(target);
        if (!preventRenames(source))
            GTEST_SKIP() << "Runs as a user that permissions do not stop";

        auto settings = options({entry(root_.path() / "folder", root_.path() / "target" / "folder", true)}, true);
        settings.stepBudget = std::chrono::milliseconds{0};
        LocalCopyOperation operation{std::move(settings)};
        for (int step = 0; step < 1000 && progressedEntries(target) < 7u; ++step)
            ASSERT_TRUE(operation.work().has_value());
        ASSERT_EQ(progressedEntries(target), 7u);
        std::filesystem::permissions(source, std::filesystem::perms::owner_all);
        const auto modified = std::filesystem::last_write_time(source / "size");
        write(source / "size", "more content");
        std::filesystem::last_write_time(source / "size", modified);
        std::filesystem::last_write_time(source / "time", modified + std::chrono::hours{1});
        std::filesystem::remove(source / "link");
        std::filesystem::create_symlink("second", source / "link");
        write(source / "new", "new");
        write(source / "new directory" / "new", "new");

        ASSERT_TRUE(workToEnd(operation).has_value());
        std::map<std::string, Operation::ErrorType> failures;
        for (auto const& [path, error] : operation.getFailed())
            failures.emplace(std::filesystem::path{path}.filename().string(), error.type);
        using enum Operation::ErrorType;
        EXPECT_EQ(
            failures,
            (std::map<std::string, Operation::ErrorType>{
                {"link", ChangedSinceCompare},
                {"new", ChangedSinceCompare},
                {"new directory", ChangedSinceCompare},
                {"size", ChangedSinceCompare},
                {"time", ChangedSinceCompare},
            })
        );
        // Of nine three are at both places, and two came later.
        EXPECT_EQ(operation.entryCount().arrived, 6u);
        EXPECT_EQ(operation.entryCount().total, 11u);
        EXPECT_EQ(read(source / "size"), "more content");
        EXPECT_EQ(read(source / "new"), "new");
        EXPECT_EQ(read(source / "new directory" / "new"), "new");
        EXPECT_FALSE(std::filesystem::exists(source / "same"));
        EXPECT_FALSE(std::filesystem::exists(source / "deep"));
        EXPECT_FALSE(std::filesystem::is_symlink(source / "kept link"));
        EXPECT_EQ(read(target / "size"), "content");
#endif
    }

    /**
     * @brief Needs a directory that ignores case next to one that does not. The environment variable
     *        NUI_SFTP_TEST_FOLDED_DIRECTORY names one, as on a tmpfs mounted with casefold.
     */
    TEST_F(LocalCopyOperationTests, WhatTheFileSystemTakesForOneNameDoesNotReplaceEachOther)
    {
        auto const* const folded = std::getenv("NUI_SFTP_TEST_FOLDED_DIRECTORY");
        if (folded == nullptr)
            GTEST_SKIP() << "NUI_SFTP_TEST_FOLDED_DIRECTORY is not set";
        const auto source = root_.path() / "folder";
        for (const bool move : {false, true})
        {
            for (const bool isSameFileSystem : {false, true})
            {
                const Utility::TemporaryDirectory foldedRoot{folded, true};
                const auto from = isSameFileSystem ? std::filesystem::path{folded}.parent_path() / "sensitive" : source;
                const auto target = foldedRoot.path() / "folder";
                for (auto const* const name : {"Notes", "Sub/x", "Straße"})
                    write(from / name, "upper");
                for (auto const* const name : {"notes", "sub/x", "STRASSE"})
                    write(from / name, "lower");
                ASSERT_EQ(read(from / "Notes"), "upper");
                std::filesystem::create_symlink("upper", from / "Link");
                std::filesystem::create_symlink("lower", from / "link");
                write(target / "notes", "old");
                ASSERT_TRUE(std::filesystem::exists(target / "NOTES"));

                LocalCopyOperation operation{options({entry(from, target, true)}, move)};
                EXPECT_FALSE(workToEnd(operation).has_value()) << "the only entry did not arrive completely";
                EXPECT_EQ(operation.getFailed().size(), 4u);
                // Which of two comes first is up to the file system.
                for (auto const* const names : {"Notes\nnotes", "Sub/x\nsub/x", "Straße\nSTRASSE"})
                {
                    const auto both = std::string{names};
                    const auto upper = both.substr(0, both.find('\n'));
                    const auto lower = both.substr(both.find('\n') + 1);
                    const auto arrived = read(target / upper);
                    EXPECT_TRUE(arrived == "upper" || arrived == "lower") << upper;
                    EXPECT_EQ(
                        read(from / (arrived == "upper" ? lower : upper)), arrived == "upper" ? "lower" : "upper"
                    );
                }
                std::filesystem::remove_all(from);
            }
        }
    }

    TEST_F(LocalCopyOperationTests, AMergedDirectoryKeepsItsPermissions)
    {
#ifdef _WIN32
        GTEST_SKIP() << "POSIX permissions";
#endif
        using std::filesystem::perms;
        write(root_.path() / "folder" / "a.txt", "a");
        write(root_.path() / "folder" / "sub" / "b.txt", "b");
        write(root_.path() / "target" / "folder" / "c.txt", "c");
        std::filesystem::permissions(root_.path() / "folder", perms::owner_all);
        std::filesystem::permissions(root_.path() / "folder" / "sub", perms::owner_all);
        const auto existing = perms::owner_all | perms::group_read | perms::group_exec;
        std::filesystem::permissions(root_.path() / "target" / "folder", existing);

        LocalCopyOperation operation{
            options({entry(root_.path() / "folder", root_.path() / "target" / "folder", true)}, false)
        };
        const auto result = workToEnd(operation);
        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(std::filesystem::status(root_.path() / "target" / "folder").permissions(), existing);
        EXPECT_EQ(std::filesystem::status(root_.path() / "target" / "folder" / "sub").permissions(), perms::owner_all)
            << "a created directory takes the permissions of its source";
    }

    TEST_F(LocalCopyOperationTests, AnItemReachedByAnotherPathIsTakenForItself)
    {
        write(root_.path() / "real" / "file.txt", "file");
        if (!makeDirectoryLink(root_.path() / "link", root_.path() / "real"))
            GTEST_SKIP() << "cannot create directory links here";

        LocalCopyOperation operation{
            options({entry(root_.path() / "real" / "file.txt", root_.path() / "link" / "file.txt", true)}, false)
        };
        const auto result = workToEnd(operation);
        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_TRUE(operation.getFailed().empty());
        EXPECT_EQ(read(root_.path() / "real" / "file.txt"), "file");
        EXPECT_EQ(read(root_.path() / "real" / "file (copy).txt"), "file") << "a copy onto itself takes a free name";
    }

    TEST_F(LocalCopyOperationTests, AHardLinkElsewhereIsAnotherItem)
    {
        write(root_.path() / "a" / "file.txt", "file");
        std::filesystem::create_directories(root_.path() / "b");
        std::filesystem::create_hard_link(root_.path() / "a" / "file.txt", root_.path() / "b" / "file.txt");

        LocalCopyOperation copy{
            options({entry(root_.path() / "a" / "file.txt", root_.path() / "b" / "file.txt", true)}, false)
        };
        ASSERT_TRUE(workToEnd(copy).has_value());
        EXPECT_EQ(countEntries(root_.path() / "a"), 1u) << "no duplicate next to the source";

        LocalCopyOperation move{
            options({entry(root_.path() / "a" / "file.txt", root_.path() / "b" / "file.txt", true)}, true)
        };
        const auto result = workToEnd(move);
        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_TRUE(move.getFailed().empty());
        EXPECT_FALSE(std::filesystem::exists(root_.path() / "a" / "file.txt"));
        EXPECT_EQ(read(root_.path() / "b" / "file.txt"), "file");
    }

    TEST_F(LocalCopyOperationTests, AMoveOntoItselfDoesNothing)
    {
        write(root_.path() / "file.txt", "file");

        LocalCopyOperation operation{options({entry(root_.path() / "file.txt", root_.path() / "file.txt")}, true)};
        const auto result = workToEnd(operation);
        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_TRUE(operation.getFailed().empty());
        EXPECT_EQ(read(root_.path() / "file.txt"), "file");
        EXPECT_EQ(countEntries(root_.path()), 1u);
    }

    TEST_F(LocalCopyOperationTests, AFileIsCopiedInChunksAcrossSteps)
    {
        const std::string content(10 * 1024 + 7, 'c');
        write(root_.path() / "big.bin", content);

        auto settings = options({entry(root_.path() / "big.bin", root_.path() / "copy.bin")}, false);
        settings.stepBudget = std::chrono::milliseconds{0};
        settings.progressInterval = std::chrono::milliseconds{0};
        settings.chunkSize = 1024;
        LocalCopyOperation operation{std::move(settings)};

        const auto result = workToEnd(operation);
        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(read(root_.path() / "copy.bin"), content);
        const auto midway = std::ranges::find_if(
            progress_,
            [](LocalCopyOperation::Progress const& progress)
            {
                return progress.currentFile.has_value() && progress.fileBytesDone > 0;
            }
        );
        ASSERT_NE(midway, progress_.end()) << "the file shows its own progress while it is copied";
        EXPECT_EQ(midway->fileBytesTotal, content.size());
        EXPECT_EQ(progress_.back().bytesDone, content.size());
        EXPECT_FALSE(progress_.back().currentFile.has_value());
    }

    TEST_F(LocalCopyOperationTests, CancelRemovesThePartialFile)
    {
        write(root_.path() / "big.bin", std::string(64 * 1024, 'c'));
        std::filesystem::create_directories(root_.path() / "target");

        auto settings = options({entry(root_.path() / "big.bin", root_.path() / "target" / "big.bin")}, false);
        settings.stepBudget = std::chrono::milliseconds{0};
        settings.chunkSize = 1024;
        LocalCopyOperation operation{std::move(settings)};

        for (int step = 0; step < 10; ++step)
            ASSERT_EQ(operation.work(), Operation::WorkStatus::MoreWork);
        EXPECT_EQ(countEntries(root_.path() / "target"), 1u) << "the partial file is written";
        ASSERT_TRUE(operation.cancel(true).has_value());
        EXPECT_EQ(countEntries(root_.path() / "target"), 0u);
        EXPECT_EQ(operation.work().error().type, Operation::ErrorType::CannotWorkCanceledOperation);
    }

    TEST_F(LocalCopyOperationTests, ACancelReportsWhatArrivedSinceTheLastProgress)
    {
        const auto source = root_.path() / "folder";
        for (int index = 0; index < 20; ++index)
            write(source / std::to_string(index), "content");
        const auto target = root_.path() / "target";
        auto settings = options({entry(source, target)}, false);
        settings.stepBudget = std::chrono::milliseconds{0};
        settings.progressInterval = std::chrono::hours{1};
        LocalCopyOperation operation{std::move(settings)};
        const auto arrived = [&target]()
        {
            return std::filesystem::exists(target) ? progressedEntries(target) : std::size_t{0};
        };
        for (int step = 0; step < 1000 && arrived() < 7u; ++step)
            ASSERT_EQ(operation.work(), Operation::WorkStatus::MoreWork);
        ASSERT_TRUE(operation.cancel(true).has_value());
        ASSERT_FALSE(progress_.empty());
        EXPECT_EQ(progress_.back().entriesDone, arrived()) << "the directory itself is not done yet";
        EXPECT_EQ(progress_.back().bytesDone, 7u * arrived());
    }

#ifdef _WIN32
    TEST_F(LocalCopyOperationTests, ATreePastMaxPathIsCopiedAndMoved)
    {
        // Without long path support std::filesystem reaches these only in the extended-length form.
        const std::wstring segment(48, L's');
        std::filesystem::path below{};
        for (int level = 0; level < 6; ++level)
            below /= segment;
        below /= "bottom.txt";
        const auto extended = [this](std::filesystem::path const& relative)
        {
            return Utility::extendedLengthPath(root_.path() / relative);
        };
        auto removeTrees = Nui::ScopeExit{[&]() noexcept {
            std::error_code removeError;
            for (auto const* name : {"tree", "copy", "moved"})
                std::filesystem::remove_all(extended(name), removeError);
        }};
        std::filesystem::create_directories(extended(("tree" / below).parent_path()));
        std::ofstream{extended("tree" / below), std::ios::binary} << "bottom";
        ASSERT_GE((root_.path() / "tree" / below).native().size(), std::size_t{MAX_PATH});

        LocalCopyOperation copy{options({entry(root_.path() / "tree", root_.path() / "copy")}, false)};
        const auto copied = workToEnd(copy);
        ASSERT_TRUE(copied.has_value()) << copied.error().toString();
        EXPECT_TRUE(copy.getFailed().empty());
        EXPECT_EQ(read(extended("copy" / below)), "bottom");
        ASSERT_FALSE(progress_.empty());
        EXPECT_FALSE(progress_.back().currentItem.starts_with(R"(\\?\)")) << "progress shows the path as users know it";

        // Into an existing directory a move takes each item on its own.
        std::filesystem::create_directories(extended("moved/tree"));
        LocalCopyOperation move{options({entry(root_.path() / "copy", root_.path() / "moved" / "tree", true)}, true)};
        const auto moved = workToEnd(move);
        ASSERT_TRUE(moved.has_value()) << moved.error().toString();
        EXPECT_TRUE(move.getFailed().empty());
        EXPECT_EQ(read(extended("moved/tree" / below)), "bottom");
        EXPECT_FALSE(std::filesystem::exists(extended("copy")));
    }
#endif
}
