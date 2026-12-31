#pragma once

#include "operation_runs.hpp"
#include "real_server_tests.hpp"

#include <backend/existence_check.hpp>
#include <backend/sftp/remote_copy_operation.hpp>
#include <backend/sftp/written_files.hpp>
#include <remote_io/async/processing_thread.hpp>
#include <remote_io/fake_remote_file_system.hpp>

#include <fmt/format.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace Test
{
    /**
     * @brief Copies on the server, on a file system in memory.
     */
    class RemoteCopyOperationTests : public ::testing::Test
    {
      protected:
        using Fake = RemoteIo::Test::FakeRemoteFileSystem;
        using ErrorType = Operation::ErrorType;
        using perms = std::filesystem::perms;

        RemoteCopyOperationTests()
        {
            thread_.start(std::chrono::milliseconds{1});
            useFileSystem(RemoteIo::RenameSemantics::Replaces);
        }
        ~RemoteCopyOperationTests() override
        {
            thread_.stop();
        }
        RemoteCopyOperationTests(RemoteCopyOperationTests const&) = delete;
        RemoteCopyOperationTests& operator=(RemoteCopyOperationTests const&) = delete;
        RemoteCopyOperationTests(RemoteCopyOperationTests&&) = delete;
        RemoteCopyOperationTests& operator=(RemoteCopyOperationTests&&) = delete;

        void useFileSystem(RemoteIo::RenameSemantics semantics, bool serverSideCopy = true, bool hardLinks = false)
        {
            fake_ = std::make_shared<Fake>(
                strand_.get(),
                Fake::Options{
                    .capabilities =
                        {
                            .symlinks = true,
                            .hardLinks = hardLinks,
                            .canonicalPath = true,
                            .renameSemantics = semantics,
                            .probeEntries = true,
                            .serverSideCopy = serverSideCopy,
                        },
                    .home = remote("/home/test"),
                }
            );
            fake_->addDirectory(remote("/from"));
            fake_->addDirectory(remote("/to"));
        }

        static SharedData::RemoteCopyEntry
        entry(std::string_view source, std::string_view destination, bool mayOverwrite = false)
        {
            return {.source = remote(source), .destination = remote(destination), .mayOverwrite = mayOverwrite};
        }

        std::unique_ptr<RemoteCopyOperation>
        makeOperation(std::vector<SharedData::RemoteCopyEntry> entries, bool move = false)
        {
            auto operation = std::make_unique<RemoteCopyOperation>(
                fake_,
                RemoteCopyOperation::RemoteCopyOperationOptions{
                    .progress =
                        [this](SharedData::BulkProgress const& progress)
                    {
                        progress_.push_back(progress);
                    },
                    .scanProgress =
                        [this](std::uint64_t bytes, std::uint64_t entries)
                    {
                        scanned_ = {bytes, entries};
                    },
                    .entries = std::move(entries),
                    .move = move,
                    .futureTimeout = futureTimeout_,
                    .stepBudget = stepBudget_,
                }
            );
            operation->setWake(
                [wakes = wakes_]()
                {
                    ++*wakes;
                }
            );
            return operation;
        }

        /**
         * @brief Copies @p entries to the end and expects that it completes, failed items or not.
         * @return The failed items by their path.
         */
        std::map<std::string, ErrorType> copy(std::vector<SharedData::RemoteCopyEntry> entries, bool move = false)
        {
            const auto operation = makeOperation(std::move(entries), move);
            const auto result = runToEnd(*operation);
            EXPECT_TRUE(result.has_value()) << result.error().toString();
            expectNoTemporaryFile();
            EXPECT_TRUE(operation->partialFilesAfterLoss().empty());
            return failuresOf(*operation);
        }

        std::map<std::string, ErrorType> move(std::vector<SharedData::RemoteCopyEntry> entries)
        {
            return copy(std::move(entries), true);
        }

        std::vector<std::string> pathsBelow(std::string_view path) const
        {
            return fake_->pathsBelow(remote(path));
        }

        static std::map<std::string, ErrorType> failuresOf(RemoteCopyOperation const& operation)
        {
            std::map<std::string, ErrorType> failures;
            for (auto const& [path, error] : operation.getFailed())
                failures.emplace(path, error.type);
            return failures;
        }

        std::vector<std::string> temporaryFiles() const
        {
            auto paths = fake_->pathsBelow(remote("/"));
            std::erase_if(
                paths,
                [](std::string const& path)
                {
                    return !path.ends_with(".filepart") && !path.ends_with(".old");
                }
            );
            return paths;
        }

        void expectNoTemporaryFile() const
        {
            EXPECT_EQ(temporaryFiles(), std::vector<std::string>{});
        }

        /**
         * @brief Waits until the processing thread went through everything it was given.
         */
        void letTheThreadCatchUp()
        {
            for (int cycle = 0; cycle < 3; ++cycle)
                strand_->pushPromiseTask([]() {}).wait();
        }

        /**
         * @brief Adds the temporary file of every copy that is asked for to @p begun.
         */
        void noteCopiesIn(std::shared_ptr<std::set<Paths::RemotePath>> begun)
        {
            fake_->failWhen<RemoteIo::CopyRemoteFile>(
                [begun = std::move(begun)](RemoteIo::CopyRemoteFile const& copy)
                {
                    begun->insert(copy.destination);
                    return false;
                },
                {}
            );
        }

        static std::pair<std::uint64_t, std::uint64_t> countOf(RemoteCopyOperation const& operation)
        {
            const auto count = operation.entryCount();
            return {count.arrived, count.total};
        }

        static std::set<Paths::RemotePath> unfinishedFilesOf(RemoteCopyOperation const& operation)
        {
            const auto left = operation.partialFilesAfterLoss();
            EXPECT_TRUE(left.local.empty());
            return {left.remote.begin(), left.remote.end()};
        }

        std::string contentOf(std::string_view path) const
        {
            return fake_->contentOf(remote(path)).value_or("(no file)");
        }

        RemoteIo::ProcessingThread thread_{};
        std::unique_ptr<RemoteIo::ProcessingStrand> strand_{thread_.createStrand()};
        std::shared_ptr<Fake> fake_{};
        std::shared_ptr<WrittenFiles> files_{std::make_shared<WrittenFiles>()};
        std::vector<SharedData::BulkProgress> progress_{};
        std::pair<std::uint64_t, std::uint64_t> scanned_{};
        std::shared_ptr<std::atomic_int> wakes_{std::make_shared<std::atomic_int>(0)};
        std::chrono::milliseconds stepBudget_{20};
        std::chrono::milliseconds futureTimeout_{5000};
    };

    TEST_F(RemoteCopyOperationTests, ATreeIsCopiedWithItsContentPermissionsTimesAndLinks)
    {
        fake_->addFile(remote("/from/tree/a.txt"), "a");
        fake_->addFile(remote("/from/tree/deep/er/b.txt"), "bb");
        fake_->addDirectory(remote("/from/tree/empty"));
        fake_->addSymlink(remote("/from/tree/deep/link"), "../a.txt");
        fake_->addSymlink(remote("/from/tree/directoryLink"), "/from");
        fake_->setMode(remote("/from/tree/a.txt"), perms::owner_all | perms::group_read | perms::set_uid);
        fake_->setModificationTime(remote("/from/tree/a.txt"), 1'600'000'000u);
        fake_->setMode(remote("/from/tree/deep"), perms::owner_all | perms::group_all);

        EXPECT_TRUE(copy({entry("/from/tree", "/to/tree")}).empty());

        EXPECT_EQ(
            fake_->pathsBelow(remote("/to")),
            (std::vector<std::string>{
                "/to/tree",
                "/to/tree/a.txt",
                "/to/tree/deep",
                "/to/tree/deep/er",
                "/to/tree/deep/er/b.txt",
                "/to/tree/deep/link",
                "/to/tree/directoryLink",
                "/to/tree/empty",
            })
        );
        EXPECT_EQ(contentOf("/to/tree/a.txt"), "a");
        EXPECT_EQ(contentOf("/to/tree/deep/er/b.txt"), "bb");
        EXPECT_EQ(fake_->linkTargetOf(remote("/to/tree/deep/link")), "../a.txt");
        EXPECT_EQ(fake_->linkTargetOf(remote("/to/tree/directoryLink")), "/from");
        // Not the right to run as the owner, who is another one now.
        EXPECT_EQ(fake_->modeOf(remote("/to/tree/a.txt")), perms::owner_all | perms::group_read);
        EXPECT_EQ(fake_->modificationTimeOf(remote("/to/tree/a.txt")), 1'600'000'000u);
        EXPECT_EQ(fake_->modeOf(remote("/to/tree/deep")), perms::owner_all | perms::group_all);
        EXPECT_EQ(contentOf("/from/tree/a.txt"), "a");
        // The tree itself counts as well.
        EXPECT_EQ(scanned_, (std::pair<std::uint64_t, std::uint64_t>{3u, 8u}));
        ASSERT_FALSE(progress_.empty());
        EXPECT_EQ(progress_.back().fileCurrentIndex, 8u);
        EXPECT_EQ(progress_.back().fileCount, 8u);
        EXPECT_EQ(progress_.back().bytesCurrent, 3u);
        EXPECT_EQ(progress_.back().bytesTotal, 3u);
    }

    TEST_F(RemoteCopyOperationTests, FilesAndLinksAreCopiedOnTheirOwn)
    {
        fake_->addFile(remote("/from/a.txt"), "a");
        fake_->addSymlink(remote("/from/link"), "a.txt");
        EXPECT_TRUE(copy({entry("/from/a.txt", "/to/b.txt"), entry("/from/link", "/to/link")}).empty());
        EXPECT_EQ(contentOf("/to/b.txt"), "a");
        EXPECT_EQ(fake_->linkTargetOf(remote("/to/link")), "a.txt");
    }

    TEST_F(RemoteCopyOperationTests, AnExistingDirectoryIsMergedAndItsFilesReplacedOnceAgreed)
    {
        for (const auto semantics : {RemoteIo::RenameSemantics::Replaces, RemoteIo::RenameSemantics::Refuses})
        {
            useFileSystem(semantics);
            fake_->addFile(remote("/from/tree/same"), "new");
            fake_->addFile(remote("/from/tree/sub/added"), "added");
            fake_->addSymlink(remote("/from/tree/link"), "new");
            fake_->addFile(remote("/to/tree/same"), "old");
            fake_->addFile(remote("/to/tree/other"), "other");
            fake_->addSymlink(remote("/to/tree/link"), "old");
            fake_->setMode(remote("/to/tree"), perms::owner_all | perms::others_all);

            EXPECT_TRUE(copy({entry("/from/tree", "/to/tree", true)}).empty());
            EXPECT_EQ(contentOf("/to/tree/same"), "new");
            EXPECT_EQ(contentOf("/to/tree/other"), "other");
            EXPECT_EQ(contentOf("/to/tree/sub/added"), "added");
            EXPECT_EQ(fake_->linkTargetOf(remote("/to/tree/link")), "new");
            // It was there before, so it keeps its permissions.
            EXPECT_EQ(fake_->modeOf(remote("/to/tree")), perms::owner_all | perms::others_all);
        }
    }

    TEST_F(RemoteCopyOperationTests, WhatExistsStaysAsItIsWithoutAnAgreement)
    {
        fake_->addFile(remote("/from/file"), "new");
        fake_->addSymlink(remote("/from/link"), "new");
        fake_->addFile(remote("/from/tree/inside"), "new");
        fake_->addFile(remote("/from/free"), "new");
        fake_->addFile(remote("/to/file"), "old");
        fake_->addSymlink(remote("/to/link"), "old");
        fake_->addDirectory(remote("/to/tree"));

        const auto failures = copy({
            entry("/from/file", "/to/file"),
            entry("/from/link", "/to/link"),
            entry("/from/tree", "/to/tree"),
            entry("/from/free", "/to/free"),
        });
        EXPECT_EQ(
            failures,
            (std::map<std::string, ErrorType>{
                {"/from/file", ErrorType::FileExists},
                {"/from/link", ErrorType::FileExists},
                {"/from/tree", ErrorType::FileExists},
            })
        );
        EXPECT_EQ(contentOf("/to/file"), "old");
        EXPECT_EQ(fake_->linkTargetOf(remote("/to/link")), "old");
        EXPECT_FALSE(fake_->exists(remote("/to/tree/inside")));
        EXPECT_EQ(contentOf("/to/free"), "new");
    }

    TEST_F(RemoteCopyOperationTests, AFileAndADirectoryDoNotReplaceEachOther)
    {
        for (const auto semantics : {RemoteIo::RenameSemantics::Replaces, RemoteIo::RenameSemantics::Refuses})
        {
            useFileSystem(semantics);
            fake_->addFile(remote("/from/tree/file"), "file");
            fake_->addSymlink(remote("/from/tree/link"), "file");
            fake_->addFile(remote("/from/tree/directory/inside"), "inside");
            fake_->addFile(remote("/from/tree/linkedDirectory/inside"), "inside");
            fake_->addFile(remote("/to/tree/file/kept"), "kept");
            fake_->addDirectory(remote("/to/tree/link"));
            fake_->addFile(remote("/to/tree/directory"), "kept");
            fake_->addSymlink(remote("/to/tree/linkedDirectory"), "/from");
            fake_->addFile(remote("/from/tree/other"), "other");

            const auto failures = copy({entry("/from/tree", "/to/tree", true)});
            EXPECT_EQ(failures.size(), 4u);
            EXPECT_EQ(failures.at("/from/tree/directory"), ErrorType::OperationNotPossibleOnFileType);
            EXPECT_EQ(failures.at("/from/tree/linkedDirectory"), ErrorType::OperationNotPossibleOnFileType);
            EXPECT_TRUE(failures.contains("/from/tree/file"));
            EXPECT_EQ(failures.at("/from/tree/link"), ErrorType::OperationNotPossibleOnFileType);
            EXPECT_EQ(contentOf("/to/tree/file/kept"), "kept");
            EXPECT_EQ(contentOf("/to/tree/directory"), "kept");
            EXPECT_FALSE(fake_->exists(remote("/from/inside")));
        }
    }

    TEST_F(RemoteCopyOperationTests, ACopyOntoItselfGetsAFreeName)
    {
        fake_->addFile(remote("/from/a.txt"), "a");
        fake_->addFile(remote("/from/tree/inside"), "inside");
        fake_->addSymlink(remote("/link"), "/from");

        // Agreeing to replace it must not matter.
        EXPECT_TRUE(copy({entry("/from/a.txt", "/from/a.txt", true), entry("/from/tree", "/from/tree")}).empty());
        EXPECT_EQ(contentOf("/from/a (copy).txt"), "a");
        EXPECT_EQ(contentOf("/from/tree (copy)/inside"), "inside");

        EXPECT_TRUE(copy({entry("/from/a.txt", "/link/a.txt", true)}).empty());
        EXPECT_EQ(contentOf("/from/a (copy 2).txt"), "a");
        EXPECT_EQ(contentOf("/from/a.txt"), "a");
    }

    TEST(RemoteCopyNameTests, ADuplicateKeepsItsExtension)
    {
        EXPECT_EQ(RemoteCopyOperation::duplicateName("a.txt", false, 1), "a (copy).txt");
        EXPECT_EQ(RemoteCopyOperation::duplicateName("a.tar.gz", false, 3), "a.tar (copy 3).gz");
        EXPECT_EQ(RemoteCopyOperation::duplicateName(".bashrc", false, 1), ".bashrc (copy)");
        EXPECT_EQ(RemoteCopyOperation::duplicateName("plain", false, 2), "plain (copy 2)");
        EXPECT_EQ(RemoteCopyOperation::duplicateName("v1.2", true, 1), "v1.2 (copy)");
    }

    TEST_F(RemoteCopyOperationTests, ADirectoryIsNotCopiedIntoItself)
    {
        fake_->addFile(remote("/from/tree/deep/a"), "a");
        fake_->addSymlink(remote("/link"), "/from/tree/deep");
        fake_->addFile(remote("/from/other"), "other");
        const auto before = fake_->pathsBelow(remote("/from"));

        const auto failures = copy({
            entry("/from/tree", "/from/tree/tree", true),
            entry("/from/tree", "/link/tree", true),
            entry("/from/other", "/to/other"),
        });
        EXPECT_EQ(failures, (std::map<std::string, ErrorType>{{"/from/tree", ErrorType::CopyIntoItself}}));
        EXPECT_EQ(fake_->pathsBelow(remote("/from")), before);

        // A name that only starts the same is another place.
        EXPECT_TRUE(copy({entry("/from/tree", "/from/tree2")}).empty());
        EXPECT_EQ(contentOf("/from/tree2/deep/a"), "a");
    }

    TEST_F(RemoteCopyOperationTests, ADirectoryIsNotMergedWithTheOneItLiesIn)
    {
        fake_->addFile(remote("/a/foo/foo/x"), "upper");
        fake_->addFile(remote("/a/foo/foo/foo/x"), "lower");
        fake_->addSymlink(remote("/link"), "/a");
        fake_->addFile(remote("/from/other"), "other");
        const auto before = fake_->pathsBelow(remote("/a"));
        const auto failures = copy({
            entry("/a/foo/foo", "/a/foo", true),
            entry("/a/foo/foo/foo", "/link/foo", true),
            entry("/from/other", "/to/other"),
        });
        EXPECT_EQ(
            failures,
            (std::map<std::string, ErrorType>{
                {"/a/foo/foo", ErrorType::CopyIntoItself},
                {"/a/foo/foo/foo", ErrorType::CopyIntoItself},
            })
        );
        EXPECT_EQ(fake_->pathsBelow(remote("/a")), before);
        EXPECT_EQ(contentOf("/a/foo/foo/x"), "upper");
    }

    TEST_F(RemoteCopyOperationTests, ALinkNeverReplacesTheFileItLeadsTo)
    {
        for (const auto semantics : {RemoteIo::RenameSemantics::Replaces, RemoteIo::RenameSemantics::Refuses})
        {
            useFileSystem(semantics);
            fake_->addFile(remote("/to/report"), "precious");
            fake_->addFile(remote("/to/tree/report"), "precious");
            fake_->addFile(remote("/to/tree/chained"), "precious");
            fake_->addSymlink(remote("/from/report"), "/to/report");
            fake_->addSymlink(remote("/from/tree/report"), "../../to/tree/report");
            fake_->addSymlink(remote("/from/tree/chained"), "/from/next");
            fake_->addSymlink(remote("/from/next"), "/to/tree/chained");
            fake_->addFile(remote("/from/tree/other"), "other");
            const auto failures =
                copy({entry("/from/report", "/to/report", true), entry("/from/tree", "/to/tree", true)});
            EXPECT_EQ(
                failures,
                (std::map<std::string, ErrorType>{
                    {"/from/report", ErrorType::OperationNotPossibleOnFileType},
                    {"/from/tree/chained", ErrorType::OperationNotPossibleOnFileType},
                    {"/from/tree/report", ErrorType::OperationNotPossibleOnFileType},
                })
            );
            for (auto const* const path : {"/to/report", "/to/tree/report", "/to/tree/chained"})
                EXPECT_EQ(contentOf(path), "precious") << path;
        }
    }

    TEST_F(RemoteCopyOperationTests, ALinkNeverReplacesALinkOnItsWay)
    {
        fake_->addFile(remote("/data/file"), "content");
        fake_->addSymlink(remote("/to/file"), "/data/file");
        fake_->addSymlink(remote("/to/directory"), "/data");
        fake_->addSymlink(remote("/from/next"), "../to/file");
        fake_->addSymlink(remote("/from/file"), "next");
        fake_->addSymlink(remote("/from/directory"), "/to/directory/file");
        const auto failures = copy({
            entry("/from/file", "/to/file", true),
            entry("/from/directory", "/to/directory", true),
            entry("/data/file", "/to/other"),
        });
        EXPECT_EQ(
            failures,
            (std::map<std::string, ErrorType>{
                {"/from/directory", ErrorType::OperationNotPossibleOnFileType},
                {"/from/file", ErrorType::OperationNotPossibleOnFileType},
            })
        );
        EXPECT_EQ(fake_->linkTargetOf(remote("/to/file")), "/data/file");
        EXPECT_EQ(fake_->linkTargetOf(remote("/to/directory")), "/data");
    }

    TEST_F(RemoteCopyOperationTests, ALinkNeverReplacesALinkToADirectoryOnItsWay)
    {
        fake_->addFile(remote("/data/sub/file"), "content");
        fake_->addSymlink(remote("/to/link"), "/data");
        fake_->addSymlink(remote("/between/link"), "/to/link/sub");
        fake_->addSymlink(remote("/from/link"), "/between/link/file");
        const auto failures = copy({entry("/from/link", "/to/link", true), entry("/data/sub/file", "/to/other")});
        EXPECT_EQ(
            failures, (std::map<std::string, ErrorType>{{"/from/link", ErrorType::OperationNotPossibleOnFileType}})
        );
        EXPECT_EQ(fake_->linkTargetOf(remote("/to/link")), "/data");
    }

    TEST_F(RemoteCopyOperationTests, ALinkNeverReplacesAFileItLeadsToFromItsNewPlace)
    {
        fake_->addFile(remote("/to/report"), "content");
        fake_->addSymlink(remote("/to/latest"), "report");
        fake_->addFile(remote("/from/latest"), "other");
        fake_->addSymlink(remote("/from/report"), "latest");
        const auto failures = copy({entry("/from/report", "/to/report", true), entry("/from/latest", "/to/other")});
        EXPECT_EQ(
            failures, (std::map<std::string, ErrorType>{{"/from/report", ErrorType::OperationNotPossibleOnFileType}})
        );
        EXPECT_EQ(fake_->contentOf(remote("/to/report")), "content");
    }

    TEST_F(RemoteCopyOperationTests, ARelativeLinkReplacesAFileItLeadsPast)
    {
        fake_->addFile(remote("/to/report"), "old");
        fake_->addFile(remote("/to/latest"), "content");
        fake_->addSymlink(remote("/from/report"), "../from/../to/./latest");
        EXPECT_TRUE(copy({entry("/from/report", "/to/report", true)}).empty());
        EXPECT_EQ(fake_->linkTargetOf(remote("/to/report")), "../from/../to/./latest");
    }

    TEST_F(RemoteCopyOperationTests, LinksThatLeadToEachOtherAreCopied)
    {
        fake_->addSymlink(remote("/from/first"), "second");
        fake_->addSymlink(remote("/from/second"), "first");
        fake_->addFile(remote("/to/first"), "old");
        EXPECT_TRUE(copy({entry("/from/first", "/to/first", true)}).empty());
        EXPECT_EQ(fake_->linkTargetOf(remote("/to/first")), "second");
    }

    TEST_F(RemoteCopyOperationTests, ALinkReplacesAnotherLinkToTheSameFile)
    {
        fake_->addFile(remote("/file"), "content");
        fake_->addSymlink(remote("/from/link"), "/file");
        fake_->addSymlink(remote("/to/link"), "../file");
        EXPECT_TRUE(copy({entry("/from/link", "/to/link", true)}).empty());
        EXPECT_EQ(fake_->linkTargetOf(remote("/to/link")), "/file");
    }

    TEST_F(RemoteCopyOperationTests, TwoCopiesOntoThemselvesAtOnceGetNamesOfTheirOwn)
    {
        fake_->addFile(remote("/from/a.txt"), "a");
        fake_->holdCopies(true);
        const auto isGiven = [this](std::size_t count)
        {
            return [this, count]()
            {
                return fake_->started<RemoteIo::CopyRemoteFile>() == count;
            };
        };
        const auto first = makeOperation({entry("/from/a.txt", "/from/a.txt")});
        first->fileLine({.files = files_, .server = "server"});
        ASSERT_TRUE(workUntil(*first, isGiven(1u)));
        const auto second = makeOperation({entry("/from/a.txt", "/from/a.txt")});
        second->fileLine({.files = files_, .server = "server"});
        ASSERT_TRUE(workUntil(*second, isGiven(2u)));
        fake_->holdCopies(false);
        for (auto* const operation : {first.get(), second.get()})
        {
            ASSERT_TRUE(runToEnd(*operation).has_value());
            EXPECT_TRUE(operation->getFailed().empty());
        }
        EXPECT_EQ(contentOf("/from/a (copy).txt"), "a");
        EXPECT_EQ(contentOf("/from/a (copy 2).txt"), "a");
        expectNoTemporaryFile();
    }

    TEST_F(RemoteCopyOperationTests, ACopyOntoItselfTakesTheNextNameWhenAnotherProgramTookIt)
    {
        fake_->addFile(remote("/from/a.txt"), "a");
        fake_->addFile(remote("/from/tree/inside"), "inside");
        fake_->holdCopies(true);
        const auto file = makeOperation({entry("/from/a.txt", "/from/a.txt")});
        ASSERT_TRUE(workUntil(
            *file,
            [this]()
            {
                return fake_->started<RemoteIo::CopyRemoteFile>() == 1u;
            }
        ));
        fake_->addFile(remote("/from/a (copy).txt"), "of another program");
        const auto directory = makeOperation({entry("/from/tree", "/from/tree")});
        // The name is chosen before the scan.
        ASSERT_TRUE(workUntil(
            *directory,
            [&directory]()
            {
                return !directory->usesStrand();
            }
        ));
        fake_->addFile(remote("/from/tree (copy)/inside"), "of another program");
        fake_->holdCopies(false);
        for (auto* const operation : {file.get(), directory.get()})
        {
            ASSERT_TRUE(runToEnd(*operation).has_value());
            EXPECT_TRUE(operation->getFailed().empty());
        }
        EXPECT_EQ(contentOf("/from/a (copy).txt"), "of another program");
        EXPECT_EQ(contentOf("/from/a (copy 2).txt"), "a");
        EXPECT_EQ(contentOf("/from/tree (copy)/inside"), "of another program");
        EXPECT_EQ(contentOf("/from/tree (copy 2)/inside"), "inside");
        expectNoTemporaryFile();
    }

    TEST_F(RemoteCopyOperationTests, AFileThatHadNoTurnIsGivenToTheServerAgain)
    {
        fake_->addFile(remote("/from/a"), "a");
        fake_->endNextCopies(RemoteCopyOperation::maximumAttempts - 1, false);
        EXPECT_TRUE(copy({entry("/from/a", "/to/a")}).empty());
        EXPECT_EQ(contentOf("/to/a"), "a");

        // Not without an end.
        fake_->addFile(remote("/from/b"), "b");
        fake_->endNextCopies(100u, false);
        const auto operation = makeOperation({entry("/from/b", "/to/b")});
        EXPECT_FALSE(runToEnd(*operation).has_value());
        EXPECT_EQ(operation->getFailed().size(), 1u);
        EXPECT_EQ(
            fake_->started<RemoteIo::CopyRemoteFile>(),
            static_cast<std::size_t>(2 * RemoteCopyOperation::maximumAttempts)
        );
    }

    TEST_F(RemoteCopyOperationTests, WhatAnEndedChannelLeftBehindIsRemoved)
    {
        for (const bool isCanceled : {false, true})
        {
            fake_->addFile(remote("/from/a"), "a");
            fake_->holdCopies(true);
            fake_->endNextCopies(1u, true);
            const auto given = fake_->started<RemoteIo::CopyRemoteFile>();
            const auto operation = makeOperation({entry("/from/a", "/to/a")});
            operation->fileLine({.files = files_, .server = "server"});
            ASSERT_TRUE(workUntil(
                *operation,
                [this, given]()
                {
                    return fake_->started<RemoteIo::CopyRemoteFile>() > given;
                }
            ));
            fake_->holdCopies(false);
            letTheThreadCatchUp();
            if (isCanceled)
                ASSERT_TRUE(operation->cancel(true).has_value());
            else
                EXPECT_FALSE(runToEnd(*operation).has_value());
            letTheThreadCatchUp();
            expectNoTemporaryFile();
            EXPECT_FALSE(fake_->exists(remote("/to/a")));
        }
    }

    TEST_F(RemoteCopyOperationTests, AStepEndsInTimeHoweverManyFilesAreDue)
    {
        // Each takes a question of its own to the server, which is slow.
        useFileSystem(RemoteIo::RenameSemantics::Refuses);
        constexpr std::size_t count = RemoteCopyOperation::maximumCopiesGiven;
        for (std::size_t index = 0u; index < count; ++index)
        {
            fake_->addFile(remote(fmt::format("/from/tree/{}", index)), "new");
            fake_->addFile(remote(fmt::format("/to/tree/{}", index)), "old");
        }
        std::atomic_size_t renames{0u};
        fake_->failWhen<RemoteIo::Rename>(
            [&renames](RemoteIo::Rename const&)
            {
                ++renames;
                std::this_thread::sleep_for(std::chrono::milliseconds{2});
                return false;
            },
            {}
        );
        fake_->holdCopies(true);
        const auto operation = makeOperation({entry("/from/tree", "/to/tree", true)});
        ASSERT_TRUE(workUntil(
            *operation,
            [this]()
            {
                return fake_->started<RemoteIo::CopyRemoteFile>() == count;
            }
        ));
        fake_->holdCopies(false);
        letTheThreadCatchUp();
        ASSERT_TRUE(operation->work().has_value());
        EXPECT_GT(renames.load(), 0u);
        EXPECT_LT(renames.load(), count);
        ASSERT_TRUE(runToEnd(*operation).has_value());
        EXPECT_TRUE(operation->getFailed().empty());
        EXPECT_EQ(contentOf("/to/tree/100"), "new");
    }

    TEST_F(RemoteCopyOperationTests, ANewDirectoryKeepsTheGroupBitTheServerGaveIt)
    {
        const auto shared = perms::owner_all | perms::group_all | perms::set_gid;
        fake_->setMode(remote("/to"), shared);
        fake_->addFile(remote("/from/tree/deep/a"), "a");
        fake_->addFile(remote("/from/merged/new/a"), "a");
        fake_->addDirectory(remote("/to/merged"));
        fake_->setMode(remote("/from/tree"), perms::owner_all);
        fake_->setMode(remote("/from/tree/deep"), perms::owner_all);
        fake_->setMode(remote("/from/merged/new"), perms::owner_all);
        fake_->addFile(remote("/from/group/new/a"), "a");
        fake_->setMode(remote("/from/group/new"), perms::owner_all);
        fake_->addDirectory(remote("/to/group"));
        fake_->setMode(remote("/to/group"), shared);
        EXPECT_TRUE(copy({
                             entry("/from/tree", "/to/tree"),
                             entry("/from/merged", "/to/merged", true),
                             entry("/from/group", "/to/group", true),
                         })
                .empty());
        EXPECT_EQ(fake_->modeOf(remote("/to/group/new")), perms::owner_all | perms::set_gid);
        EXPECT_EQ(fake_->modeOf(remote("/to/tree")), perms::owner_all | perms::set_gid);
        EXPECT_EQ(fake_->modeOf(remote("/to/tree/deep")), perms::owner_all | perms::set_gid);
        // This one had no such bit to hand on.
        EXPECT_EQ(fake_->modeOf(remote("/to/merged/new")), perms::owner_all);
    }

    TEST_F(RemoteCopyOperationTests, AServerThatFoldsCaseIsNotCopiedIntoItself)
    {
        fake_->addFile(remote("/Users/me/Tree/a"), "a");
        fake_->addDirectory(remote("/Users/me/tree"));
        const auto operation = makeOperation({entry("/Users/me/Tree", "/Users/me/tree/Tree")});
        const auto result = runToEnd(*operation);
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(failuresOf(*operation).at("/Users/me/Tree"), ErrorType::CopyIntoItself);
    }

    TEST_F(RemoteCopyOperationTests, WhatFailsIsListedAndTheOthersGoOn)
    {
        using RemoteIo::RemoteError;
        using RemoteIo::RemoteErrorKind;
        fake_->addFile(remote("/from/tree/a"), "a");
        fake_->addFile(remote("/from/tree/refused"), "refused");
        fake_->addFile(remote("/from/tree/pipe"), "");
        fake_->setType(remote("/from/tree/pipe"), SharedData::FileType::Fifo);
        fake_->addFile(remote("/from/tree/secret/b"), "b");
        fake_->addFile(remote("/from/closed/b"), "b");
        fake_->addFile(remote("/from/tree/unavailable/deep/c"), "c");
        fake_->addFile(remote("/from/tree/z"), "z");
        fake_->failWhen<RemoteIo::ListDirectory>(
            [](auto const& operation)
            {
                return operation.path == remote("/from/tree/secret") || operation.path == remote("/from/closed");
            },
            RemoteError{.kind = RemoteErrorKind::PermissionDenied}
        );
        fake_->failWhen<RemoteIo::CreateNewDirectory>(
            [](auto const& operation)
            {
                return operation.path == remote("/to/tree/unavailable");
            },
            RemoteError{.kind = RemoteErrorKind::PermissionDenied}
        );
        fake_->failWhen<RemoteIo::CopyRemoteFile>(
            [](auto const& operation)
            {
                return operation.source == remote("/from/tree/refused");
            },
            RemoteError{.kind = RemoteErrorKind::PermissionDenied}
        );

        auto failures = copy({
            entry("/from/missing", "/to/missing"),
            entry("/from/closed", "/to/closed"),
            entry("/from/tree", "/to/tree"),
            entry("/", "/to/root"),
        });
        EXPECT_EQ(failures.erase("/from/closed"), 1u);
        EXPECT_FALSE(fake_->exists(remote("/to/closed")));
        EXPECT_EQ(
            failures,
            (std::map<std::string, ErrorType>{
                {"/", ErrorType::InvalidPath},
                {"/from/missing", ErrorType::FileNotFound},
                {"/from/tree/pipe", ErrorType::OperationNotPossibleOnFileType},
                {"/from/tree/refused", ErrorType::SftpError},
                {"/from/tree/secret", ErrorType::DirectoryUnreadable},
                {"/from/tree/unavailable", ErrorType::CannotCreateDirectory},
            })
        );
        EXPECT_EQ(contentOf("/to/tree/a"), "a");
        EXPECT_EQ(contentOf("/to/tree/z"), "z");
        EXPECT_FALSE(fake_->exists(remote("/to/tree/pipe")));
    }

    TEST_F(RemoteCopyOperationTests, AFileThatFailsWhileItIsCopiedIsListed)
    {
        fake_->addFile(remote("/from/tree/a"), "a");
        fake_->addFile(remote("/from/tree/vanishing"), "vanishing");
        fake_->holdCopies(true);
        const auto operation = makeOperation({entry("/from/tree", "/to/tree")});
        ASSERT_TRUE(workUntil(
            *operation,
            [this]()
            {
                return fake_->started<RemoteIo::CopyRemoteFile>() == 2u;
            }
        ));
        ASSERT_TRUE(fake_->later(RemoteIo::RemoveFile{.path = remote("/from/tree/vanishing")}).get().has_value());
        fake_->holdCopies(false);

        const auto result = runToEnd(*operation);
        EXPECT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(failuresOf(*operation).size(), 1u);
        EXPECT_TRUE(failuresOf(*operation).contains("/from/tree/vanishing"));
        EXPECT_EQ(contentOf("/to/tree/a"), "a");
        expectNoTemporaryFile();
    }

    TEST_F(RemoteCopyOperationTests, WhatArrivedIsCountedWithWhatWasRefusedBefore)
    {
        fake_->addFile(remote("/from/a"), "a");
        fake_->addFile(remote("/from/b"), "b");
        fake_->addFile(remote("/from/tree/c"), "c");
        fake_->addFile(remote("/from/tree/secret/d"), "d");
        fake_->addFile(remote("/from/taken/e"), "e");
        fake_->addDirectory(remote("/to/taken"));
        fake_->failWhen<RemoteIo::ListDirectory>(
            [](auto const& operation)
            {
                return operation.path == remote("/from/tree/secret");
            },
            RemoteIo::RemoteError{.kind = RemoteIo::RemoteErrorKind::PermissionDenied}
        );
        for (const bool move : {false, true})
        {
            const auto missing = makeOperation(
                {entry("/from/a", "/to/a", true),
                    entry("/from/missing", "/to/missing"),
                    entry("/from/b", "/to/b", true)},
                move
            );
            EXPECT_TRUE(runToEnd(*missing).has_value());
            EXPECT_EQ(countOf(*missing), (std::pair<std::uint64_t, std::uint64_t>{2u, 3u})) << move;
            fake_->addFile(remote("/from/a"), "a");

            const auto refused =
                makeOperation({entry("/from/taken", "/to/taken"), entry("/from/a", "/to/a", true)}, true);
            EXPECT_TRUE(runToEnd(*refused).has_value());
            EXPECT_EQ(countOf(*refused), (std::pair<std::uint64_t, std::uint64_t>{1u, 2u})) << move;
            fake_->addFile(remote("/from/a"), "a");
        }
        // The tree, a file and a directory whose content is unknown, which is one more.
        const auto unreadable = makeOperation({entry("/from/tree", "/to/tree")});
        EXPECT_TRUE(runToEnd(*unreadable).has_value());
        EXPECT_EQ(unreadable->getFailed().size(), 1u);
        EXPECT_EQ(countOf(*unreadable), (std::pair<std::uint64_t, std::uint64_t>{3u, 4u}));
    }

    TEST_F(RemoteCopyOperationTests, TheOperationFailsWhenNothingWasCopied)
    {
        const auto operation = makeOperation({entry("/from/missing", "/to/missing")});
        const auto result = runToEnd(*operation);
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error().type, ErrorType::CopyFailed);
        EXPECT_NE(result.error().toString().find("/from/missing"), std::string::npos);
        EXPECT_EQ(operation->state(), SharedData::OperationState::Failed);
    }

    TEST_F(RemoteCopyOperationTests, TheReasonOfTheItemComesBeforeWhatIsWrongInIt)
    {
        fake_->addFile(remote("/from/tree/pipe"), "");
        fake_->addFile(remote("/from/tree/secret/a"), "a");
        fake_->addDirectory(remote("/to/tree"));
        fake_->failWhen<RemoteIo::ListDirectory>(
            [](auto const& operation)
            {
                return operation.path == remote("/from/tree/secret");
            },
            RemoteIo::RemoteError{.kind = RemoteIo::RemoteErrorKind::PermissionDenied}
        );
        const auto operation = makeOperation({entry("/from/tree", "/to/tree")});
        const auto result = runToEnd(*operation);
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(operation->getFailed().size(), 2u);
        EXPECT_EQ(result.error().extraInfo, "/from/tree: FileExists");
    }

    TEST_F(RemoteCopyOperationTests, AReadOnlyDirectoryIsFilledBeforeItIsReadOnly)
    {
        const auto readOnly = perms::owner_read | perms::owner_exec;
        fake_->addFile(remote("/from/tree/sub/a"), "a");
        fake_->setMode(remote("/from/tree"), readOnly);
        fake_->setMode(remote("/from/tree/sub"), readOnly);
        fake_->holdCopies(true);
        const auto operation = makeOperation({entry("/from/tree", "/to/tree")});
        ASSERT_TRUE(workUntil(
            *operation,
            [this]()
            {
                return fake_->started<RemoteIo::CopyRemoteFile>() == 1u;
            }
        ));
        for (auto const* const path : {"/to/tree", "/to/tree/sub"})
            EXPECT_EQ(fake_->modeOf(remote(path)).value() & perms::owner_all, perms::owner_all) << path;
        fake_->holdCopies(false);
        ASSERT_TRUE(runToEnd(*operation).has_value());
        for (auto const* const path : {"/to/tree", "/to/tree/sub"})
            EXPECT_EQ(fake_->modeOf(remote(path)), readOnly) << path;
    }

    TEST_F(RemoteCopyOperationTests, ManyFilesTakeFewLookupsAndAreGivenToTheServerInPortions)
    {
        constexpr std::size_t count = 2u * RemoteCopyOperation::maximumCopiesGiven + 10u;
        std::vector<SharedData::RemoteCopyEntry> entries;
        for (std::size_t index = 0u; index < count; ++index)
        {
            fake_->addFile(remote(fmt::format("/from/{}", index)), std::to_string(index));
            entries.push_back(entry(fmt::format("/from/{}", index), fmt::format("/to/{}", index)));
        }
        fake_->holdCopies(true);
        const auto operation = makeOperation(entries);
        ASSERT_TRUE(workUntil(
            *operation,
            [this]()
            {
                return fake_->started<RemoteIo::CopyRemoteFile>() >= RemoteCopyOperation::maximumCopiesGiven;
            }
        ));
        for (int cycle = 0; cycle < 5; ++cycle)
            EXPECT_EQ(operation->work(), Operation::WorkStatus::Waiting);
        EXPECT_EQ(fake_->started<RemoteIo::CopyRemoteFile>(), RemoteCopyOperation::maximumCopiesGiven);
        EXPECT_LE(fake_->started<RemoteIo::Lstat>(), remoteListingThreshold);

        fake_->holdCopies(false);
        ASSERT_TRUE(runToEnd(*operation).has_value());
        for (std::size_t index = 0u; index < count; ++index)
            ASSERT_EQ(contentOf(fmt::format("/to/{}", index)), std::to_string(index));
        EXPECT_GE(wakes_->load(), 1);
        expectNoTemporaryFile();
    }

    TEST_F(RemoteCopyOperationTests, APausedCopyGoesOnOnceItIsResumed)
    {
        fake_->addFile(remote("/from/a"), "a");
        fake_->holdCopies(true);
        const auto operation = makeOperation({entry("/from/a", "/to/a")});
        ASSERT_TRUE(workUntil(
            *operation,
            [this]()
            {
                return fake_->started<RemoteIo::CopyRemoteFile>() == 1u;
            }
        ));
        operation->pause(true);
        fake_->holdCopies(false);
        letTheThreadCatchUp();
        EXPECT_FALSE(fake_->exists(remote("/to/a")));

        operation->pause(false);
        fake_->holdCopies(false);
        ASSERT_TRUE(runToEnd(*operation).has_value());
        EXPECT_EQ(contentOf("/to/a"), "a");
    }

    TEST_F(RemoteCopyOperationTests, FilesThatStartInAPausedCopyWaitAsWell)
    {
        fake_->addFile(remote("/from/a"), "a");
        const auto operation = makeOperation({entry("/from/a", "/to/a")});
        operation->pause(true);
        ASSERT_TRUE(workUntil(
            *operation,
            [this]()
            {
                return fake_->started<RemoteIo::CopyRemoteFile>() == 1u;
            }
        ));
        letTheThreadCatchUp();
        EXPECT_FALSE(fake_->exists(remote("/to/a")));
        operation->pause(false);
        ASSERT_TRUE(runToEnd(*operation).has_value());
        EXPECT_EQ(contentOf("/to/a"), "a");
    }

    TEST_F(RemoteCopyOperationTests, ACanceledCopyLeavesNoTemporaryFile)
    {
        for (const auto semantics : {RemoteIo::RenameSemantics::Replaces, RemoteIo::RenameSemantics::Refuses})
        {
            // Before the server copied anything, and when all is copied but the operation has not looked yet.
            for (const bool isCopied : {false, true})
            {
                useFileSystem(semantics);
                fake_->addFile(remote("/from/a"), "new");
                fake_->addFile(remote("/to/a"), "old");
                fake_->holdCopies(true);
                const auto operation = makeOperation({entry("/from/a", "/to/a", true)});
                operation->fileLine({.files = files_, .server = "server"});
                ASSERT_TRUE(workUntil(
                    *operation,
                    [this]()
                    {
                        return fake_->started<RemoteIo::CopyRemoteFile>() == 1u;
                    }
                ));
                // Nobody else may write there while the server still works for the copy.
                auto leftAtTheNextTurn = std::make_shared<std::optional<std::vector<std::string>>>();
                const auto next = files_->queue({
                    .destination = {.server = "server", .path = "/to/a"},
                    .partialFile = "/to/a.filepart",
                    .source = {.path = "/local/next"},
                });
                next->lineUp(
                    [this, leftAtTheNextTurn]()
                    {
                        *leftAtTheNextTurn = temporaryFiles();
                    }
                );
                if (isCopied)
                {
                    fake_->holdCopies(false);
                    letTheThreadCatchUp();
                }
                EXPECT_FALSE(next->hasCome());
                ASSERT_TRUE(operation->cancel(true).has_value());
                EXPECT_EQ(operation->state(), SharedData::OperationState::Canceled);
                if (!isCopied)
                    EXPECT_FALSE(next->hasCome());
                fake_->holdCopies(false);
                letTheThreadCatchUp();
                expectNoTemporaryFile();
                EXPECT_TRUE(next->hasCome());
                EXPECT_EQ(*leftAtTheNextTurn, std::vector<std::string>{});
                const bool arrived = isCopied && semantics == RemoteIo::RenameSemantics::Replaces;
                EXPECT_EQ(contentOf("/to/a"), arrived ? "new" : "old");
                // So the next one may replace what the copy put there.
                EXPECT_EQ(next->arrivedState().has_value(), arrived);
            }
        }
    }

    TEST_F(RemoteCopyOperationTests, ADirectoryOfWhichNothingArrivesFails)
    {
        fake_->addFile(remote("/from/tree/file"), "file");
        fake_->addFile(remote("/to/tree/file/kept"), "kept");
        const auto operation = makeOperation({entry("/from/tree", "/to/tree", true)});
        EXPECT_FALSE(runToEnd(*operation).has_value());
        EXPECT_EQ(operation->getFailed().size(), 1u);
        EXPECT_EQ(contentOf("/to/tree/file/kept"), "kept");
    }

    TEST_F(RemoteCopyOperationTests, ACancelTellsWhatWasRenamedByThen)
    {
        constexpr std::uint64_t directories = 10u;
        std::vector<SharedData::RemoteCopyEntry> entries{};
        fake_->addDirectory(remote("/to"));
        for (std::uint64_t index = 0u; index < directories; ++index)
        {
            fake_->addFile(remote(fmt::format("/from/{}/inside", index)), "content");
            entries.push_back(entry(fmt::format("/from/{}", index), fmt::format("/to/{}", index)));
        }
        stepBudget_ = std::chrono::milliseconds{0};
        const auto operation = makeOperation(std::move(entries), true);
        ASSERT_TRUE(workUntil(
            *operation,
            [this]()
            {
                return fake_->exists(remote("/to/3"));
            }
        ));
        ASSERT_TRUE(operation->cancel(true).has_value());

        ASSERT_FALSE(progress_.empty());
        EXPECT_TRUE(progress_.back().isWhatArrived);
        EXPECT_EQ(progress_.back().fileCurrentIndex, 4u);
        EXPECT_EQ(progress_.back().fileCount, directories);
    }

    TEST_F(RemoteCopyOperationTests, ACancelCountsWhatIsInARenamedDirectory)
    {
        for (auto const* const directory : {"a", "b", "c"})
        {
            for (int index = 0; index < 3; ++index)
                fake_->addFile(remote(fmt::format("/from/tree/{}/{}", directory, index)), "content");
        }
        fake_->addDirectory(remote("/to/tree"));
        stepBudget_ = std::chrono::milliseconds{0};
        const auto operation = makeOperation({entry("/from/tree", "/to/tree", true)}, true);
        ASSERT_TRUE(workUntil(
            *operation,
            [this]()
            {
                return fake_->exists(remote("/to/tree/a"));
            }
        ));
        ASSERT_TRUE(operation->cancel(true).has_value());
        ASSERT_FALSE(progress_.empty());
        EXPECT_TRUE(progress_.back().isWhatArrived);
        // What the server has there by now, and the merged directory itself.
        EXPECT_EQ(progress_.back().fileCurrentIndex, pathsBelow("/to/tree").size() + 1u);
    }

    TEST_F(RemoteCopyOperationTests, ACancelThatIsNotCarriedOutInTimeIsLeftToTheProcessingThread)
    {
        const auto reports = [this]()
        {
            return std::ranges::count(progress_, true, &SharedData::BulkProgress::isWhatArrived);
        };
        futureTimeout_ = std::chrono::milliseconds{20};
        for (int index = 0; index < 5; ++index)
            fake_->addFile(remote(fmt::format("/from/tree/{}", index)), "content");
        fake_->holdCopies(true);
        auto operation = makeOperation({entry("/from/tree", "/to/tree")});
        ASSERT_TRUE(workUntil(
            *operation,
            [this]()
            {
                return fake_->started<RemoteIo::CopyRemoteFile>() == 5u;
            }
        ));
        std::promise<void> gate;
        auto isBlocked = strand_->pushPromiseTask(
            [opened = gate.get_future().share()]()
            {
                opened.wait();
            }
        );
        ASSERT_TRUE(operation->cancel(true).has_value());
        EXPECT_EQ(operation->state(), SharedData::OperationState::Canceled);
        EXPECT_EQ(reports(), 0) << "the processing thread may still work on the copies";
        gate.set_value();
        operation.reset();
        isBlocked.wait();
        fake_->holdCopies(false);
        letTheThreadCatchUp();
        EXPECT_GE(reports(), 1);
        EXPECT_LE(progress_.back().fileCurrentIndex, progress_.back().fileCount);
        expectNoTemporaryFile();
    }

    TEST_F(RemoteCopyOperationTests, ACancelDuringTheScanCopiesNothing)
    {
        fake_->addFile(remote("/from/tree/deep/a"), "a");
        const auto operation = makeOperation({entry("/from/tree", "/to/tree")});
        ASSERT_TRUE(workUntil(
            *operation,
            [&operation]()
            {
                return !operation->usesStrand();
            }
        ));
        EXPECT_TRUE(operation->isBarrier());
        ASSERT_TRUE(operation->cancel(true).has_value());
        EXPECT_FALSE(operation->work().has_value());
        EXPECT_TRUE(fake_->pathsBelow(remote("/to")).empty());
    }

    TEST_F(RemoteCopyOperationTests, ALostConnectionFailsTheOperation)
    {
        for (int index = 0; index < 20; ++index)
            fake_->addFile(remote(fmt::format("/from/tree/{}", index)), "content");
        fake_->holdCopies(true);
        const auto operation = makeOperation({entry("/from/tree", "/to/tree")});
        ASSERT_TRUE(workUntil(
            *operation,
            [this]()
            {
                return fake_->started<RemoteIo::CopyRemoteFile>() == 20u;
            }
        ));
        const auto underWay = unfinishedFilesOf(*operation);
        EXPECT_EQ(underWay.size(), 20u);
        for (auto const& path : underWay)
        {
            EXPECT_EQ(path.parent(), remote("/to/tree"));
            EXPECT_TRUE(path.value().ends_with(".filepart")) << path.value();
        }
        fake_->close();
        const auto result = runToEnd(*operation);
        ASSERT_FALSE(result.has_value());
        ASSERT_TRUE(result.error().remoteError.has_value());
        EXPECT_EQ(result.error().remoteError->kind, RemoteIo::RemoteErrorKind::ConnectionLost);
        // Also that of the file that told of the loss and is not under way any more.
        EXPECT_EQ(unfinishedFilesOf(*operation), underWay);
        // It is no fault of the files.
        EXPECT_TRUE(operation->getFailed().empty());
    }

    TEST_F(RemoteCopyOperationTests, TheUnfinishedFilesAreKnownWhenTheOperationItselfMeetsTheLoss)
    {
        const auto begun = std::make_shared<std::set<Paths::RemotePath>>();
        noteCopiesIn(begun);
        for (auto const* const name : {"a", "b", "c"})
            fake_->addFile(remote(fmt::format("/from/tree/{}", name)), "content");
        fake_->addDirectory(remote("/from/tree/z"));
        fake_->failWhen<RemoteIo::CreateNewDirectory>(
            [](RemoteIo::CreateNewDirectory const& create)
            {
                return create.path == remote("/to/tree/z");
            },
            RemoteIo::RemoteError{.kind = RemoteIo::RemoteErrorKind::ConnectionLost, .message = "lost"}
        );
        fake_->holdCopies(true);
        const auto operation = makeOperation({entry("/from/tree", "/to/tree")});
        EXPECT_FALSE(runToEnd(*operation).has_value());
        EXPECT_EQ(begun->size(), 3u);
        EXPECT_EQ(unfinishedFilesOf(*operation), *begun);
    }

    TEST_F(RemoteCopyOperationTests, ACompleteCopyThatIsNotAtItsPlaceYetIsKnownAfterTheLoss)
    {
        useFileSystem(RemoteIo::RenameSemantics::Refuses);
        const auto begun = std::make_shared<std::set<Paths::RemotePath>>();
        noteCopiesIn(begun);
        for (auto const* const name : {"a", "b", "c"})
        {
            fake_->addFile(remote(fmt::format("/from/tree/{}", name)), "new");
            fake_->addFile(remote(fmt::format("/to/tree/{}", name)), "old");
        }
        fake_->failWhen<RemoteIo::Rename>(
            [](RemoteIo::Rename const&)
            {
                return true;
            },
            RemoteIo::RemoteError{.kind = RemoteIo::RemoteErrorKind::ConnectionLost, .message = "lost"}
        );
        fake_->holdCopies(true);
        // The first that is moved into place tells of the loss, the others are complete as well then.
        stepBudget_ = std::chrono::milliseconds{0};
        const auto operation = makeOperation({entry("/from/tree", "/to/tree", true)});
        ASSERT_TRUE(workUntil(
            *operation,
            [this]()
            {
                return fake_->started<RemoteIo::CopyRemoteFile>() == 3u;
            }
        ));
        fake_->holdCopies(false);
        letTheThreadCatchUp();
        EXPECT_FALSE(runToEnd(*operation).has_value());
        EXPECT_EQ(unfinishedFilesOf(*operation), *begun);
        for (auto const* const name : {"a", "b", "c"})
            EXPECT_EQ(contentOf(fmt::format("/from/tree/{}", name)), "new");
    }

    TEST_F(RemoteCopyOperationTests, AServerThatCannotCopyRefusesTheOperation)
    {
        useFileSystem(RemoteIo::RenameSemantics::Replaces, false);
        fake_->addDirectory(remote("/from/tree"));
        const auto operation = makeOperation({entry("/from/tree", "/to/tree")});
        const auto result = runToEnd(*operation);
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error().remoteError->kind, RemoteIo::RemoteErrorKind::Unsupported);
        EXPECT_FALSE(fake_->exists(remote("/to/tree")));
    }

    TEST_F(RemoteCopyOperationTests, OnlyTheFileThatAnotherTransferWritesWaits)
    {
        fake_->addFile(remote("/from/tree/taken"), "ours");
        fake_->addFile(remote("/from/tree/free"), "free");
        auto other = files_->queue({
            .destination = {.server = "server", .path = "/to/tree/taken"},
            .partialFile = "/to/tree/taken.filepart",
            .source = {.path = "/local/other"},
        });
        other->lineUp({});

        const auto operation = makeOperation({entry("/from/tree", "/to/tree")});
        operation->fileLine({.files = files_, .server = "server"});
        ASSERT_TRUE(workUntil(
            *operation,
            [&operation]()
            {
                return operation->waitsForFile();
            }
        ));
        EXPECT_EQ(contentOf("/to/tree/free"), "free");
        EXPECT_FALSE(fake_->exists(remote("/to/tree/taken")));
        EXPECT_EQ(operation->awaitedSource(), "/local/other");
        EXPECT_EQ(operation->work(), Operation::WorkStatus::Waiting);

        const auto wakesBefore = wakes_->load();
        other.reset();
        EXPECT_GT(wakes_->load(), wakesBefore);
        EXPECT_FALSE(operation->waitsForFile());
        ASSERT_TRUE(runToEnd(*operation).has_value());
        EXPECT_EQ(contentOf("/to/tree/taken"), "ours");
    }

    TEST_F(RemoteCopyOperationTests, ATransferThatWaitedForACopyHearsWhatArrived)
    {
        fake_->addFile(remote("/from/a"), "copied");
        fake_->holdCopies(true);
        const auto operation = makeOperation({entry("/from/a", "/to/a")});
        operation->fileLine({.files = files_, .server = "server"});
        ASSERT_TRUE(workUntil(
            *operation,
            [this]()
            {
                return fake_->started<RemoteIo::CopyRemoteFile>() == 1u;
            }
        ));
        const auto other = files_->queue({
            .destination = {.server = "server", .path = "/to/a"},
            .partialFile = "/to/a.filepart",
            .source = {.path = "/local/other"},
        });
        other->lineUp({});
        EXPECT_TRUE(other->waits());
        EXPECT_EQ(other->currentSource(), "/from/a");

        fake_->holdCopies(false);
        ASSERT_TRUE(runToEnd(*operation).has_value());
        EXPECT_TRUE(other->hasCome());
        ASSERT_TRUE(other->arrivedState().has_value());
        EXPECT_EQ(other->arrivedState()->size, 6u);
        // It can go on with what it has, the copy never touched it.
        EXPECT_FALSE(other->othersWrote());
    }

    TEST_F(RemoteCopyOperationTests, AMoveRenamesWithoutReadingWhatIsInside)
    {
        // A server that cannot copy moves as well.
        for (const bool serverSideCopy : {true, false})
        {
            useFileSystem(RemoteIo::RenameSemantics::Replaces, serverSideCopy);
            fake_->addFile(remote("/from/tree/deep/a"), "a");
            fake_->addFile(remote("/from/file"), "file");
            fake_->addSymlink(remote("/from/link"), "file");
            fake_->addFile(remote("/from/pipe"), "");
            fake_->setType(remote("/from/pipe"), SharedData::FileType::Fifo);
            const auto entries = std::vector{
                entry("/from/tree", "/to/tree"),
                entry("/from/file", "/to/renamed"),
                entry("/from/link", "/to/link"),
                entry("/from/pipe", "/to/pipe"),
            };
            EXPECT_EQ(makeOperation(entries, true)->type(), SharedData::OperationType::RemoteMove);
            EXPECT_TRUE(move(entries).empty());
            EXPECT_EQ(pathsBelow("/from"), std::vector<std::string>{});
            EXPECT_EQ(contentOf("/to/tree/deep/a"), "a");
            EXPECT_EQ(contentOf("/to/renamed"), "file");
            EXPECT_EQ(fake_->linkTargetOf(remote("/to/link")), "file");
            EXPECT_TRUE(fake_->exists(remote("/to/pipe")));
            EXPECT_EQ(fake_->started<RemoteIo::ListDirectory>(), 0u);
            EXPECT_EQ(fake_->started<RemoteIo::CopyRemoteFile>(), 0u);
            EXPECT_EQ(progress_.back().fileCurrentIndex, 4u);
            EXPECT_EQ(progress_.back().fileCount, 4u);
        }
    }

    TEST_F(RemoteCopyOperationTests, AMoveMergesByRenaming)
    {
        for (const auto semantics : {RemoteIo::RenameSemantics::Replaces, RemoteIo::RenameSemantics::Refuses})
        {
            useFileSystem(semantics, false);
            fake_->addFile(remote("/from/tree/same"), "new");
            fake_->addFile(remote("/from/tree/sub/same"), "new");
            fake_->addFile(remote("/from/tree/sub/added/deep"), "added");
            fake_->addDirectory(remote("/from/tree/empty"));
            fake_->addSymlink(remote("/from/tree/link"), "new");
            fake_->addFile(remote("/to/tree/same"), "old");
            fake_->addFile(remote("/to/tree/other"), "other");
            fake_->addFile(remote("/to/tree/sub/same"), "old");
            fake_->addDirectory(remote("/to/tree/empty"));
            fake_->addSymlink(remote("/to/tree/link"), "old");

            EXPECT_TRUE(move({entry("/from/tree", "/to/tree", true)}).empty());
            EXPECT_EQ(pathsBelow("/from"), std::vector<std::string>{});
            EXPECT_EQ(contentOf("/to/tree/same"), "new");
            EXPECT_EQ(contentOf("/to/tree/other"), "other");
            EXPECT_EQ(contentOf("/to/tree/sub/same"), "new");
            EXPECT_EQ(contentOf("/to/tree/sub/added/deep"), "added");
            EXPECT_EQ(fake_->linkTargetOf(remote("/to/tree/link")), "new");
            EXPECT_EQ(progress_.back().fileCurrentIndex, progress_.back().fileCount);
            EXPECT_EQ(progress_.back().bytesCurrent, progress_.back().bytesTotal);
        }
    }

    TEST_F(RemoteCopyOperationTests, WhatCannotBeMovedStaysWithTheDirectoriesAboveIt)
    {
        for (const auto semantics : {RemoteIo::RenameSemantics::Replaces, RemoteIo::RenameSemantics::Refuses})
        {
            useFileSystem(semantics);
            fake_->addFile(remote("/from/tree/blocked/file"), "file");
            fake_->addFile(remote("/from/tree/blocked/fine"), "fine");
            fake_->addFile(remote("/from/tree/blocked/directory/inside"), "inside");
            fake_->addFile(remote("/from/tree/emptied/a"), "a");
            fake_->addFile(remote("/from/taken"), "ours");
            fake_->addFile(remote("/from/denied"), "denied");
            fake_->addFile(remote("/to/tree/blocked/file/kept"), "kept");
            fake_->addFile(remote("/to/tree/blocked/directory"), "kept");
            fake_->addDirectory(remote("/to/tree/emptied"));
            fake_->addFile(remote("/to/taken"), "theirs");
            fake_->failWhen<RemoteIo::Rename>(
                [](RemoteIo::Rename const& rename)
                {
                    return rename.source.value() == "/from/denied";
                },
                RemoteIo::RemoteError{.kind = RemoteIo::RemoteErrorKind::PermissionDenied, .message = "denied"}
            );
            const auto failures = move({
                entry("/from/tree", "/to/tree", true),
                entry("/from/taken", "/to/taken"),
                entry("/from/denied", "/to/denied"),
                entry("/from/missing", "/to/missing"),
            });
            EXPECT_EQ(
                failures,
                (std::map<std::string, ErrorType>{
                    {"/from/denied", ErrorType::RenameFailure},
                    {"/from/missing", ErrorType::FileNotFound},
                    {"/from/taken", ErrorType::FileExists},
                    {"/from/tree/blocked/directory", ErrorType::OperationNotPossibleOnFileType},
                    {"/from/tree/blocked/file", ErrorType::OperationNotPossibleOnFileType},
                })
            );
            EXPECT_EQ(
                pathsBelow("/from"),
                (std::vector<std::string>{
                    "/from/denied",
                    "/from/taken",
                    "/from/tree",
                    "/from/tree/blocked",
                    "/from/tree/blocked/directory",
                    "/from/tree/blocked/directory/inside",
                    "/from/tree/blocked/file",
                })
            );
            EXPECT_EQ(contentOf("/to/tree/blocked/fine"), "fine");
            EXPECT_EQ(contentOf("/to/tree/blocked/file/kept"), "kept");
            EXPECT_EQ(contentOf("/to/tree/blocked/directory"), "kept");
            EXPECT_EQ(contentOf("/to/taken"), "theirs");
        }
    }

    TEST_F(RemoteCopyOperationTests, ALossWhileTheEmptiedDirectoriesAreRemovedFailsTheMove)
    {
        fake_->addFile(remote("/from/tree/blocked"), "file");
        fake_->addFile(remote("/from/tree/emptied/a"), "a");
        fake_->addDirectory(remote("/to/tree/blocked"));
        fake_->addDirectory(remote("/to/tree/emptied"));
        fake_->failWhen<RemoteIo::RemoveEmptyDirectory>(
            [](RemoteIo::RemoveEmptyDirectory const&)
            {
                return true;
            },
            RemoteIo::RemoteError{.kind = RemoteIo::RemoteErrorKind::ConnectionLost, .message = "lost"}
        );
        const auto operation = makeOperation({entry("/from/tree", "/to/tree", true)}, true);
        const auto result = runToEnd(*operation);
        ASSERT_FALSE(result.has_value());
        ASSERT_TRUE(result.error().remoteError.has_value());
        EXPECT_EQ(result.error().remoteError->kind, RemoteIo::RemoteErrorKind::ConnectionLost);
    }

    TEST_F(RemoteCopyOperationTests, TheHomeDirectoryAndWhatItLiesInAreNotMoved)
    {
        fake_->addFile(remote("/home/test/file"), "file");
        fake_->addDirectory(remote("/home/other"));
        fake_->addSymlink(remote("/link"), "/home");
        fake_->addDirectory(remote("/link/test"));
        fake_->addSymlink(remote("/homeLink"), "/home");
        const auto failures = move({
            entry("/home/test", "/to/test"),
            entry("/home", "/to/home"),
            entry("/link/test", "/to/test"),
            entry("/", "/to/root"),
            entry("/home/other", "/to/other"),
            entry("/home/test/file", "/to/file"),
            // Only the link leaves its place.
            entry("/homeLink", "/to/link"),
        });
        EXPECT_EQ(
            failures,
            (std::map<std::string, ErrorType>{
                {"/", ErrorType::InvalidPath},
                {"/home", ErrorType::InvalidPath},
                {"/home/test", ErrorType::InvalidPath},
                {"/link/test", ErrorType::InvalidPath},
            })
        );
        EXPECT_EQ(pathsBelow("/home"), std::vector<std::string>{"/home/test"});
        EXPECT_EQ(pathsBelow("/to"), (std::vector<std::string>{"/to/file", "/to/link", "/to/other"}));
    }

    TEST_F(RemoteCopyOperationTests, NothingIsMovedWhileTheHomeDirectoryIsNotTold)
    {
        fake_->addFile(remote("/from/a"), "a");
        fake_->failWhen<RemoteIo::CanonicalHomeDirectory>(
            [](RemoteIo::CanonicalHomeDirectory const&)
            {
                return true;
            },
            RemoteIo::RemoteError{.kind = RemoteIo::RemoteErrorKind::TimedOut, .message = "no answer"}
        );
        const auto operation = makeOperation({entry("/from/a", "/to/a")}, true);
        EXPECT_FALSE(runToEnd(*operation).has_value());
        EXPECT_EQ(contentOf("/from/a"), "a");
        EXPECT_EQ(fake_->started<RemoteIo::Rename>(), 0u);
    }

    TEST_F(RemoteCopyOperationTests, WhatMayBeTheSameInAnotherCaseIsNotMoved)
    {
        fake_->addFile(remote("/Users/tim/Report"), "report");
        fake_->addFile(remote("/Users/tim/Tree/a"), "a");
        fake_->addFile(remote("/from/other"), "other");
        const auto before = pathsBelow("/Users");
        EXPECT_EQ(
            move({
                entry("/Users/tim/Report", "/Users/tim/report", true),
                entry("/Users/tim/Tree", "/Users/tim/tree", true),
                entry("/from/other", "/to/other"),
            }),
            (std::map<std::string, ErrorType>{
                {"/Users/tim/Report", ErrorType::CopyIntoItself},
                {"/Users/tim/Tree", ErrorType::CopyIntoItself},
            })
        );
        EXPECT_EQ(pathsBelow("/Users"), before);
    }

    TEST_F(RemoteCopyOperationTests, AMoveOntoItselfLeavesEverythingAsItIs)
    {
        fake_->addFile(remote("/from/tree/a"), "a");
        fake_->addFile(remote("/from/file"), "file");
        fake_->addSymlink(remote("/link"), "/from");
        const auto before = pathsBelow("/from");
        EXPECT_TRUE(move({
                             entry("/from/tree", "/from/tree", true),
                             entry("/from/file", "/link/file", true),
                         })
                .empty());
        EXPECT_EQ(pathsBelow("/from"), before);
        EXPECT_EQ(contentOf("/from/file"), "file");
    }

    TEST_F(RemoteCopyOperationTests, ADirectoryIsMovedUpUnlessItHoldsItsOwnPlace)
    {
        fake_->addFile(remote("/a/foo/foo/x"), "x");
        EXPECT_TRUE(move({entry("/a/foo/foo", "/a/foo", true)}).empty());
        EXPECT_EQ(pathsBelow("/a"), (std::vector<std::string>{"/a/foo", "/a/foo/x"}));

        fake_->addFile(remote("/b/foo/foo/foo/x"), "x");
        fake_->addFile(remote("/c/foo/foo"), "file");
        fake_->addDirectory(remote("/d/foo/bar"));
        fake_->addFile(remote("/from/other"), "other");
        const auto failures = move({
            entry("/b/foo/foo", "/b/foo", true),
            entry("/c/foo/foo", "/c/foo", true),
            entry("/d/foo", "/d/foo/bar/foo", true),
            entry("/from/other", "/to/other"),
        });
        EXPECT_EQ(
            failures,
            (std::map<std::string, ErrorType>{
                {"/b/foo/foo", ErrorType::CopyIntoItself},
                {"/c/foo/foo", ErrorType::CopyIntoItself},
                {"/d/foo", ErrorType::CopyIntoItself},
            })
        );
        EXPECT_EQ(contentOf("/b/foo/foo/foo/x"), "x");
        EXPECT_EQ(contentOf("/c/foo/foo"), "file");
        EXPECT_TRUE(fake_->exists(remote("/d/foo/bar")));
    }

    TEST_F(RemoteCopyOperationTests, AMovedLinkNeverReplacesTheFileItLeadsTo)
    {
        for (const auto semantics : {RemoteIo::RenameSemantics::Replaces, RemoteIo::RenameSemantics::Refuses})
        {
            useFileSystem(semantics);
            fake_->addFile(remote("/to/report"), "precious");
            fake_->addSymlink(remote("/from/report"), "/to/report");
            fake_->addFile(remote("/to/tree/report"), "precious");
            fake_->addSymlink(remote("/from/tree/report"), "../../to/tree/report");
            fake_->addFile(remote("/from/tree/other"), "other");
            EXPECT_EQ(
                move({entry("/from/report", "/to/report", true), entry("/from/tree", "/to/tree", true)}),
                (std::map<std::string, ErrorType>{
                    {"/from/report", ErrorType::OperationNotPossibleOnFileType},
                    {"/from/tree/report", ErrorType::OperationNotPossibleOnFileType},
                })
            );
            EXPECT_EQ(contentOf("/to/report"), "precious");
            EXPECT_EQ(contentOf("/to/tree/report"), "precious");
            EXPECT_TRUE(fake_->isSymlink(remote("/from/report")));
            EXPECT_TRUE(fake_->isSymlink(remote("/from/tree/report")));
        }
    }

    TEST_F(RemoteCopyOperationTests, WhatAppearsInADirectoryDuringTheMoveStays)
    {
        fake_->addFile(remote("/from/tree/a"), "a");
        fake_->addFile(remote("/to/tree/other"), "other");
        const auto operation = makeOperation({entry("/from/tree", "/to/tree", true)}, true);
        ASSERT_TRUE(workUntil(
            *operation,
            [this]()
            {
                return scanned_.second != 0u;
            }
        ));
        fake_->addFile(remote("/from/tree/late"), "late");
        ASSERT_TRUE(runToEnd(*operation).has_value());
        EXPECT_EQ(failuresOf(*operation), (std::map<std::string, ErrorType>{{"/from/tree", ErrorType::DeleteFailed}}));
        EXPECT_EQ(contentOf("/from/tree/late"), "late");
        EXPECT_EQ(contentOf("/to/tree/a"), "a");
    }

    TEST_F(RemoteCopyOperationTests, AnUnreadableDirectoryIsRenamedAsAWhole)
    {
        fake_->addFile(remote("/from/tree/locked/a"), "a");
        fake_->addFile(remote("/from/tree/merged/a"), "a");
        fake_->addDirectory(remote("/to/tree/merged"));
        fake_->failWhen<RemoteIo::ListDirectory>(
            [](RemoteIo::ListDirectory const& list)
            {
                return list.path.value() != "/from/tree";
            },
            RemoteIo::RemoteError{.kind = RemoteIo::RemoteErrorKind::PermissionDenied, .message = "denied"}
        );
        // What is in the one that is merged cannot be seen, so it stays.
        const auto operation = makeOperation({entry("/from/tree", "/to/tree", true)}, true);
        ASSERT_TRUE(runToEnd(*operation).has_value());
        ASSERT_EQ(operation->getFailed().size(), 1u);
        EXPECT_EQ(operation->getFailed().front().first, "/from/tree/merged");
        EXPECT_EQ(contentOf("/to/tree/locked/a"), "a");
        EXPECT_EQ(contentOf("/from/tree/merged/a"), "a");
    }

    TEST_F(RemoteCopyOperationTests, AMoveWaitsForAnotherTransferToItsDestination)
    {
        fake_->addFile(remote("/from/tree/taken"), "ours");
        fake_->addFile(remote("/from/tree/free"), "free");
        fake_->addDirectory(remote("/to/tree"));
        auto other = files_->queue({
            .destination = {.server = "server", .path = "/to/tree/taken"},
            .partialFile = "/to/tree/taken.filepart",
            .source = {.path = "/local/other"},
        });
        other->lineUp({});
        const auto operation = makeOperation({entry("/from/tree", "/to/tree", true)}, true);
        operation->fileLine({.files = files_, .server = "server"});
        ASSERT_TRUE(workUntil(
            *operation,
            [&operation]()
            {
                return operation->waitsForFile();
            }
        ));
        EXPECT_EQ(contentOf("/to/tree/free"), "free");
        EXPECT_EQ(contentOf("/from/tree/taken"), "ours");
        other.reset();
        ASSERT_TRUE(runToEnd(*operation).has_value());
        EXPECT_EQ(contentOf("/to/tree/taken"), "ours");
        EXPECT_EQ(pathsBelow("/from"), std::vector<std::string>{});
    }

    TEST_F(RemoteCopyOperationTests, WhatTheServerTakesForOneNameDoesNotReplaceEachOther)
    {
        for (int variant = 0; variant < 16; ++variant)
        {
            const bool isMove = (variant & 1) != 0;
            const bool isElsewhere = (variant & 2) != 0;
            const bool isMerged = (variant & 4) != 0;
            useFileSystem(
                (variant & 8) != 0 ? RemoteIo::RenameSemantics::Replaces : RemoteIo::RenameSemantics::Refuses
            );
            if (isElsewhere)
                fake_->mount(remote("/to"));
            fake_->foldCaseBelow(remote("/to"));
            fake_->addFile(remote("/from/tree/Notes"), "upper");
            fake_->addFile(remote("/from/tree/notes"), "lower");
            fake_->addFile(remote("/from/tree/Sub/x"), "upper");
            fake_->addFile(remote("/from/tree/sub/x"), "lower");
            fake_->addSymlink(remote("/from/tree/Link"), "upper");
            fake_->addSymlink(remote("/from/tree/link"), "lower");
            if (isMerged)
            {
                fake_->addFile(remote("/to/tree/notes"), "old");
                fake_->addDirectory(remote("/to/tree/SUB"));
            }
            const auto failures = copy({entry("/from/tree", "/to/tree", isMerged)}, isMove);
            // The new name of a renamed directory changes nothing in it.
            if (isMove && !isElsewhere && !isMerged)
            {
                EXPECT_TRUE(failures.empty());
                continue;
            }
            EXPECT_EQ(
                failures,
                (std::map<std::string, ErrorType>{
                    {"/from/tree/link", ErrorType::FileExists},
                    {"/from/tree/notes", ErrorType::FileExists},
                    {"/from/tree/sub", ErrorType::FileExists},
                })
            ) << variant;
            EXPECT_EQ(contentOf("/from/tree/notes"), "lower") << variant;
            EXPECT_EQ(contentOf("/from/tree/sub/x"), "lower") << variant;
            EXPECT_EQ(fake_->linkTargetOf(remote("/from/tree/link")), "lower") << variant;
            // A server that cannot replace in one step takes the new spelling.
            const auto place = fake_->exists(remote("/to/tree/Notes")) ? "/to/tree/Notes" : "/to/tree/notes";
            EXPECT_EQ(contentOf(place), "upper") << variant;
            EXPECT_EQ(contentOf(isMerged ? "/to/tree/SUB/x" : "/to/tree/Sub/x"), "upper") << variant;
        }
    }

    TEST_F(RemoteCopyOperationTests, NamesThatDifferInCaseAreTwoWhereTheServerSaysSo)
    {
        for (const bool isElsewhere : {false, true})
        {
            useFileSystem(RemoteIo::RenameSemantics::Replaces);
            if (isElsewhere)
                fake_->mount(remote("/to"));
            for (auto const* const name : {"Notes", "notes", "Sub/x", "sub/x"})
            {
                fake_->addFile(remote(std::string{"/from/tree/"} + name), std::string{"new "} + name);
                fake_->addFile(remote(std::string{"/to/tree/"} + name), "old");
            }
            EXPECT_TRUE(move({entry("/from/tree", "/to/tree", true)}).empty());
            EXPECT_EQ(pathsBelow("/from"), std::vector<std::string>{});
            for (auto const* const name : {"Notes", "notes", "Sub/x", "sub/x"})
                EXPECT_EQ(contentOf(std::string{"/to/tree/"} + name), std::string{"new "} + name);
        }
    }

    TEST_F(RemoteCopyOperationTests, AllSpellingsTheServerTakesForOneAreKeptApart)
    {
        for (int variant = 0; variant < 4; ++variant)
        {
            useFileSystem(RemoteIo::RenameSemantics::Replaces);
            if ((variant & 2) != 0)
                fake_->mount(remote("/to"));
            fake_->foldCaseBelow(
                remote("/to"),
                [](std::string const& path)
                {
                    auto folded = path;
                    if (const auto letter = folded.find("ß"); letter != std::string::npos)
                        folded.replace(letter, std::string_view{"ß"}.size(), "ss");
                    folded.erase(folded.find_last_not_of('.') + 1u);
                    return Utility::Algorithm::toLowerCase(folded);
                }
            );
            fake_->addDirectory(remote("/to/tree"));
            for (auto const* const name : {"STRASSE", "Strasse.", "Straße"})
                fake_->addFile(remote(std::string{"/from/tree/"} + name), name);
            EXPECT_EQ(
                copy({entry("/from/tree", "/to/tree", true)}, (variant & 1) != 0),
                (std::map<std::string, ErrorType>{
                    {"/from/tree/Strasse.", ErrorType::FileExists},
                    {"/from/tree/Straße", ErrorType::FileExists},
                })
            ) << variant;
            EXPECT_EQ(contentOf("/to/tree/STRASSE"), "STRASSE") << variant;
            EXPECT_EQ(contentOf("/from/tree/Strasse."), "Strasse.") << variant;
            EXPECT_EQ(contentOf("/from/tree/Straße"), "Straße") << variant;
        }
    }

    TEST_F(RemoteCopyOperationTests, SimilarNamesAreMergedWhereNothingNewCanBeCreated)
    {
        useFileSystem(RemoteIo::RenameSemantics::Replaces);
        const auto isMarker = [](RemoteIo::CreateNewDirectory const& directory)
        {
            return directory.path.view().starts_with("/to/tree/.nui-sftp-copy-");
        };
        const RemoteIo::RemoteError denied{
            .kind = RemoteIo::RemoteErrorKind::PermissionDenied,
            .protocol = RemoteIo::Protocol::Sftp,
            .message = "Permission denied",
        };
        fake_->failWhen<RemoteIo::CreateNewDirectory>(isMarker, denied);
        fake_->failWhen<RemoteIo::Rename>(
            [](RemoteIo::Rename const& rename)
            {
                return rename.destination.view() == "/to/tree/New";
            },
            denied
        );
        for (auto const* const name : {"New", "new", "Sub", "sub"})
            fake_->addFile(remote(fmt::format("/from/tree/{}/x", name)), name);
        for (auto const* const name : {"Sub", "sub", "new"})
            fake_->addDirectory(remote(fmt::format("/to/tree/{}", name)));
        EXPECT_EQ(
            move({entry("/from/tree", "/to/tree", true)}),
            (std::map<std::string, ErrorType>{
                {"/from/tree/New", ErrorType::RenameFailure},
                {"/from/tree/new", ErrorType::CannotCreateDirectory},
            })
        );
        EXPECT_EQ(contentOf("/to/tree/Sub/x"), "Sub");
        EXPECT_EQ(contentOf("/to/tree/sub/x"), "sub");
        EXPECT_EQ(contentOf("/from/tree/new/x"), "new");
    }

    TEST_F(RemoteCopyOperationTests, SimilarNamesStayWhenTheServerDoesNotTellWhetherTheyAreOne)
    {
        useFileSystem(RemoteIo::RenameSemantics::Replaces);
        fake_->failWhen<RemoteIo::Lstat>(
            [](RemoteIo::Lstat const& lstat)
            {
                return lstat.path.view().starts_with("/to/tree/.nui-sftp-copy-");
            },
            RemoteIo::RemoteError{
                .kind = RemoteIo::RemoteErrorKind::Failure,
                .protocol = RemoteIo::Protocol::Sftp,
                .message = "Failure",
            }
        );
        fake_->addDirectory(remote("/to/tree"));
        fake_->addFile(remote("/from/tree/Notes"), "upper");
        fake_->addFile(remote("/from/tree/notes"), "lower");
        EXPECT_EQ(
            move({entry("/from/tree", "/to/tree", true)}),
            (std::map<std::string, ErrorType>{{"/from/tree/notes", ErrorType::FileStatFailed}})
        );
        EXPECT_EQ(contentOf("/from/tree/notes"), "lower");
    }

    TEST_F(RemoteCopyOperationTests, EntriesOfOneRequestDoNotReplaceEachOther)
    {
        for (int variant = 0; variant < 4; ++variant)
        {
            const bool isMove = (variant & 1) != 0;
            useFileSystem(RemoteIo::RenameSemantics::Replaces);
            if ((variant & 2) != 0)
                fake_->mount(remote("/to"));
            fake_->foldCaseBelow(remote("/to"));
            fake_->addFile(remote("/from/Notes"), "upper");
            fake_->addFile(remote("/from/notes"), "lower");
            fake_->addFile(remote("/from/other"), "other");
            fake_->addFile(remote("/to/notes"), "old");
            EXPECT_EQ(
                copy(
                    {
                        entry("/from/Notes", "/to/Notes", true),
                        entry("/from/notes", "/to/notes", true),
                        entry("/from/other", "/to/Notes", true),
                    },
                    isMove
                ),
                (std::map<std::string, ErrorType>{
                    {"/from/notes", ErrorType::FileExists},
                    {"/from/other", ErrorType::FileExists},
                })
            );
            EXPECT_EQ(contentOf("/to/notes"), "upper");
            EXPECT_EQ(contentOf("/from/notes"), "lower");
            EXPECT_EQ(contentOf("/from/other"), "other");
        }
    }

    TEST_F(RemoteCopyOperationTests, ASourceThatChangesWhileTheOthersAreRemovedStays)
    {
        stepBudget_ = std::chrono::milliseconds{0};
        fake_->mount(remote("/other"));
        for (int index = 0; index < 40; ++index)
            fake_->addFile(remote(fmt::format("/from/tree/{:02}", index)), "content");
        const auto operation = makeOperation({entry("/from/tree", "/other/tree")}, true);
        ASSERT_TRUE(workUntil(
            *operation,
            [this]()
            {
                return fake_->started<RemoteIo::RemoveFile>() >= 25u;
            }
        ));
        fake_->addFile(remote("/from/tree/03"), "changed since");
        ASSERT_TRUE(runToEnd(*operation).has_value());
        EXPECT_EQ(
            failuresOf(*operation),
            (std::map<std::string, ErrorType>{{"/from/tree/03", ErrorType::ChangedSinceCompare}})
        );
        EXPECT_EQ(contentOf("/from/tree/03"), "changed since");
        EXPECT_EQ(pathsBelow("/from/tree"), std::vector<std::string>{"/from/tree/03"});
    }

    TEST_F(RemoteCopyOperationTests, AFileThatMayNotReplaceAnythingIsNotRenamed)
    {
        useFileSystem(RemoteIo::RenameSemantics::Replaces, true, true);
        fake_->mount(remote("/other"));
        fake_->addFile(remote("/from/a"), "a");
        fake_->addFile(remote("/from/b"), "b");
        fake_->addFile(remote("/to/b"), "theirs");
        EXPECT_EQ(
            move({entry("/from/a", "/to/a"), entry("/from/b", "/to/b")}),
            (std::map<std::string, ErrorType>{{"/from/b", ErrorType::FileExists}})
        );
        // A rename would replace what another program puts there at the same time.
        EXPECT_EQ(fake_->started<RemoteIo::Rename>(), 0u);
        EXPECT_EQ(contentOf("/to/a"), "a");
        EXPECT_EQ(contentOf("/to/b"), "theirs");
    }

    TEST_F(RemoteCopyOperationTests, OnlyABrokenAnswerEndsTheOperationNotARefusedName)
    {
        constexpr int badMessage = 5;
        for (const bool isRefusedName : {true, false})
        {
            useFileSystem(RemoteIo::RenameSemantics::Replaces);
            fake_->mount(remote("/other"));
            fake_->addFile(remote("/from/a:b"), "a");
            fake_->addFile(remote("/from/c"), "c");
            fake_->failWhen<RemoteIo::CopyRemoteFile>(
                [](RemoteIo::CopyRemoteFile const& copy)
                {
                    return copy.source.value() == "/from/a:b";
                },
                RemoteIo::RemoteError{
                    .kind = RemoteIo::RemoteErrorKind::ProtocolViolation,
                    .protocol = RemoteIo::Protocol::Sftp,
                    .protocolCode = isRefusedName ? badMessage : 0,
                    .message = "Bad message",
                }
            );
            const auto operation =
                makeOperation({entry("/from/a:b", "/other/a:b"), entry("/from/c", "/other/c")}, true);
            EXPECT_EQ(runToEnd(*operation).has_value(), isRefusedName);
            EXPECT_EQ(operation->getFailed().size(), isRefusedName ? 1u : 0u);
            EXPECT_EQ(contentOf("/from/a:b"), "a");
            if (isRefusedName)
                EXPECT_EQ(contentOf("/other/c"), "c");
        }
    }

    TEST_F(RemoteCopyOperationTests, ACopyIsNotTakenForWhatItReplacedInADirectoryListedBefore)
    {
        fake_->mount(remote("/other"));
        fake_->addFile(remote("/from/taken"), "old one");
        fake_->addFile(remote("/other/taken"), "new");
        std::vector<SharedData::RemoteCopyEntry> entries;
        for (int index = 0; index < 20; ++index)
        {
            fake_->addFile(remote(fmt::format("/from/{:02}", index)), "content");
            entries.push_back(entry(fmt::format("/from/{:02}", index), fmt::format("/other/{:02}", index)));
        }
        entries.push_back(entry("/other/taken", "/from/taken", true));
        EXPECT_TRUE(move(entries).empty());
        EXPECT_EQ(pathsBelow("/from"), std::vector<std::string>{"/from/taken"});
        EXPECT_EQ(contentOf("/from/taken"), "new");
        EXPECT_FALSE(fake_->exists(remote("/other/taken")));
    }

    TEST_F(RemoteCopyOperationTests, ASourceStaysWhenItsCopyWasReplaced)
    {
        fake_->mount(remote("/other"));
        for (auto const* const name : {"size", "type", "last"})
            fake_->addFile(remote(std::string{"/from/"} + name), "content");
        auto last = files_->queue({
            .destination = {.server = "server", .path = "/other/last"},
            .partialFile = "/other/last.filepart",
            .source = {.path = "/local/other"},
        });
        last->lineUp({});
        const auto operation = makeOperation(
            {
                entry("/from/size", "/other/size"),
                entry("/from/type", "/other/type"),
                entry("/from/last", "/other/last"),
            },
            true
        );
        operation->fileLine({.files = files_, .server = "server"});
        ASSERT_TRUE(workUntil(
            *operation,
            [&operation]()
            {
                return operation->waitsForFile();
            }
        ));
        fake_->addFile(remote("/other/size"), "");
        fake_->setType(remote("/other/type"), SharedData::FileType::Fifo);
        last.reset();
        ASSERT_TRUE(runToEnd(*operation).has_value());
        EXPECT_EQ(
            failuresOf(*operation),
            (std::map<std::string, ErrorType>{
                {"/from/size", ErrorType::ChangedSinceCompare},
                {"/from/type", ErrorType::ChangedSinceCompare},
            })
        );
        EXPECT_EQ(pathsBelow("/from"), (std::vector<std::string>{"/from/size", "/from/type"}));
    }

    TEST_F(RemoteCopyOperationTests, ADirectoryThatMayNotBeMergedIsRefusedUnread)
    {
        fake_->addFile(remote("/from/tree/deep/a"), "a");
        fake_->addFile(remote("/from/other/deep/a"), "a");
        fake_->addDirectory(remote("/from/fine"));
        fake_->addDirectory(remote("/to/tree"));
        fake_->addFile(remote("/to/other"), "file");
        EXPECT_EQ(
            move({
                entry("/from/tree", "/to/tree"),
                entry("/from/other", "/to/other", true),
                entry("/from/fine", "/to/fine"),
            }),
            (std::map<std::string, ErrorType>{
                {"/from/other", ErrorType::OperationNotPossibleOnFileType},
                {"/from/tree", ErrorType::FileExists},
            })
        );
        EXPECT_EQ(fake_->started<RemoteIo::ListDirectory>(), 0u);
    }

    TEST_F(RemoteCopyOperationTests, AMoveClaimsItsSourceAlone)
    {
        const auto uses = makeOperation({entry("/from/a", "/to/a")}, true)->uses();
        ASSERT_EQ(uses.size(), 2u);
        EXPECT_EQ(uses.front().purpose, PathClaims::Purpose::Move);
        EXPECT_EQ(uses.back().purpose, PathClaims::Purpose::Write);
    }

    TEST_F(RemoteCopyOperationTests, AMoveToAnotherFileSystemCopiesAndRemoves)
    {
        for (const auto semantics : {RemoteIo::RenameSemantics::Replaces, RemoteIo::RenameSemantics::Refuses})
        {
            useFileSystem(semantics);
            fake_->mount(remote("/other"));
            fake_->addFile(remote("/from/tree/a"), "a");
            fake_->addFile(remote("/from/tree/deep/er/b"), "bb");
            fake_->addDirectory(remote("/from/tree/empty"));
            fake_->addSymlink(remote("/from/tree/link"), "a");
            fake_->setModificationTime(remote("/from/tree/a"), 1'600'000'000u);
            fake_->setOwner(remote("/from/tree/a"), 33u, 34u);
            fake_->setOwner(remote("/from/tree/deep"), 33u, 34u);
            fake_->setOwner(remote("/from/tree/link"), 33u, 34u);
            fake_->addFile(remote("/from/file"), "file");

            EXPECT_TRUE(move({entry("/from/tree", "/other/tree"), entry("/from/file", "/other/file")}).empty());
            EXPECT_EQ(pathsBelow("/from"), std::vector<std::string>{});
            EXPECT_EQ(
                pathsBelow("/other"),
                (std::vector<std::string>{
                    "/other/file",
                    "/other/tree",
                    "/other/tree/a",
                    "/other/tree/deep",
                    "/other/tree/deep/er",
                    "/other/tree/deep/er/b",
                    "/other/tree/empty",
                    "/other/tree/link",
                })
            );
            EXPECT_EQ(contentOf("/other/tree/a"), "a");
            EXPECT_EQ(contentOf("/other/tree/deep/er/b"), "bb");
            EXPECT_EQ(fake_->linkTargetOf(remote("/other/tree/link")), "a");
            EXPECT_EQ(fake_->modificationTimeOf(remote("/other/tree/a")), 1'600'000'000u);
            EXPECT_EQ(fake_->ownerOf(remote("/other/tree/a")), (std::pair{33u, 34u}));
            EXPECT_EQ(fake_->ownerOf(remote("/other/tree/deep")), (std::pair{33u, 34u}));
            // Setting the owner of a link sets the one of the file it leads to.
            EXPECT_EQ(fake_->started<RemoteIo::CopyOwner>(), 2u);
            // Only the two items, nothing in a new directory.
            EXPECT_EQ(fake_->started<RemoteIo::Rename>(), 2u);
        }
    }

    TEST_F(RemoteCopyOperationTests, AMoveToAnotherFileSystemFailsOnAServerThatCannotCopy)
    {
        useFileSystem(RemoteIo::RenameSemantics::Replaces, false);
        fake_->mount(remote("/other"));
        fake_->addFile(remote("/from/tree/a"), "a");
        fake_->addFile(remote("/from/merged/a"), "a");
        fake_->addFile(remote("/from/merged/deep/b"), "b");
        fake_->addFile(remote("/from/file"), "file");
        fake_->addFile(remote("/from/fine"), "fine");
        fake_->addDirectory(remote("/other/merged"));
        const auto before = pathsBelow("/from/merged");

        const auto operation = makeOperation(
            {
                entry("/from/tree", "/other/tree"),
                entry("/from/merged", "/other/merged", true),
                entry("/from/file", "/other/file"),
                entry("/from/fine", "/to/fine"),
            },
            true
        );
        ASSERT_TRUE(runToEnd(*operation).has_value());
        EXPECT_EQ(
            failuresOf(*operation),
            (std::map<std::string, ErrorType>{
                {"/from/file", ErrorType::CannotMoveWithoutCopy},
                {"/from/merged/a", ErrorType::CannotMoveWithoutCopy},
                {"/from/merged/deep", ErrorType::CannotMoveWithoutCopy},
                {"/from/tree", ErrorType::CannotMoveWithoutCopy},
            })
        );
        for (auto const& [path, error] : operation->getFailed())
            EXPECT_TRUE(error.extraInfo.value_or("").contains("another file system")) << path;
        EXPECT_EQ(pathsBelow("/from/merged"), before);
        EXPECT_EQ(contentOf("/from/tree/a"), "a");
        EXPECT_EQ(contentOf("/from/file"), "file");
        EXPECT_EQ(pathsBelow("/other"), std::vector<std::string>{"/other/merged"});
    }

    TEST_F(RemoteCopyOperationTests, NothingIsRemovedWhenSomethingBelowFailed)
    {
        fake_->mount(remote("/other"));
        const auto fill = [this](std::string const& tree)
        {
            fake_->addFile(remote(tree + "/a"), "a");
            fake_->addFile(remote(tree + "/deep/b"), "b");
            fake_->addDirectory(remote(tree + "/empty"));
        };
        for (
            auto const* const tree :
            {"/from/copy", "/from/pipe", "/from/list", "/from/taken", "/from/blocked", "/from/fine"}
        )
            fill(tree);
        fake_->addFile(remote("/from/pipe/deep/pipe"), "");
        fake_->setType(remote("/from/pipe/deep/pipe"), SharedData::FileType::Fifo);
        fake_->addDirectory(remote("/other/taken/a"));
        fake_->addFile(remote("/other/blocked/deep"), "theirs");
        // The server would wait for someone to write into the pipe.
        const auto opensPipe = std::make_shared<std::atomic_bool>(false);
        fake_->failWhen<RemoteIo::CopyRemoteFile>(
            [opensPipe](RemoteIo::CopyRemoteFile const& copy)
            {
                if (copy.source.value() == "/from/pipe/deep/pipe")
                    *opensPipe = true;
                return copy.source.value() == "/from/copy/deep/b";
            },
            RemoteIo::RemoteError{.kind = RemoteIo::RemoteErrorKind::PermissionDenied, .message = "denied"}
        );
        fake_->failWhen<RemoteIo::ListDirectory>(
            [](RemoteIo::ListDirectory const& list)
            {
                return list.path.value() == "/from/list/deep";
            },
            RemoteIo::RemoteError{.kind = RemoteIo::RemoteErrorKind::PermissionDenied, .message = "denied"}
        );
        auto before = pathsBelow("/from");
        std::erase_if(
            before,
            [](std::string const& path)
            {
                return path.starts_with("/from/fine");
            }
        );

        const auto failures = move({
            entry("/from/copy", "/other/copy"),
            entry("/from/pipe", "/other/pipe"),
            entry("/from/list", "/other/list"),
            entry("/from/taken", "/other/taken", true),
            entry("/from/blocked", "/other/blocked", true),
            entry("/from/fine", "/other/fine"),
        });
        EXPECT_EQ(failures.size(), 5u);
        for (
            auto const* const path :
            {"/from/copy/deep/b", "/from/pipe/deep/pipe", "/from/list/deep", "/from/taken/a", "/from/blocked/deep"}
        )
            EXPECT_TRUE(failures.contains(path)) << path;
        EXPECT_FALSE(*opensPipe);
        EXPECT_EQ(pathsBelow("/from"), before);
        EXPECT_EQ(contentOf("/other/fine/deep/b"), "b");
    }

    TEST_F(RemoteCopyOperationTests, AMergeWithADirectoryOfAnotherFileSystemInItRenamesTheRest)
    {
        fake_->addFile(remote("/from/tree/a"), "new");
        fake_->mount(remote("/from/tree/disk"));
        fake_->addFile(remote("/from/tree/disk/b"), "new");
        fake_->addFile(remote("/from/tree/z/c"), "new");
        fake_->addFile(remote("/to/tree/a"), "old");
        fake_->mount(remote("/to/tree/z"));
        for (int index = 0; index < 50; ++index)
        {
            fake_->addFile(remote(fmt::format("/from/tree/z/{}", index)), "new");
            fake_->addFile(remote(fmt::format("/to/tree/z/{}", index)), "old");
        }
        EXPECT_TRUE(move({entry("/from/tree", "/to/tree", true)}).empty());
        for (auto const* const path : {"/to/tree/a", "/to/tree/disk/b", "/to/tree/z/c", "/to/tree/z/49"})
            EXPECT_EQ(contentOf(path), "new") << path;
        EXPECT_EQ(pathsBelow("/from"), std::vector<std::string>{});
        // One is enough to know that the others cannot be renamed either: a, disk, z, one file in z.
        EXPECT_LE(fake_->started<RemoteIo::Rename>(), 4u);
        EXPECT_EQ(fake_->started<RemoteIo::CopyRemoteFile>(), 52u);
        // Nor is every file checked for being its own destination.
        EXPECT_LE(fake_->started<RemoteIo::CreateNewDirectory>(), 5u);
    }

    TEST_F(RemoteCopyOperationTests, ACanceledMoveKeepsEverySourceItCopied)
    {
        fake_->mount(remote("/other"));
        fake_->addFile(remote("/from/first"), "first");
        for (int index = 0; index < 20; ++index)
            fake_->addFile(remote(fmt::format("/from/tree/{:02}", index)), "content");
        const auto before = pathsBelow("/from");
        const auto operation =
            makeOperation({entry("/from/first", "/other/first"), entry("/from/tree", "/other/tree")}, true);
        auto last = files_->queue({
            .destination = {.server = "server", .path = "/other/tree/19"},
            .partialFile = "/other/tree/19.filepart",
            .source = {.path = "/local/other"},
        });
        last->lineUp({});
        operation->fileLine({.files = files_, .server = "server"});
        ASSERT_TRUE(workUntil(
            *operation,
            [&operation]()
            {
                return operation->waitsForFile();
            }
        ));
        EXPECT_EQ(contentOf("/other/tree/18"), "content");
        ASSERT_TRUE(operation->cancel(true).has_value());
        letTheThreadCatchUp();
        EXPECT_EQ(pathsBelow("/from"), before);
    }

    /**
     * @brief Moves a tree with files to replace, new ones, links and directories, and stops the move at one point after
     *        the other until it completes.
     */
    class InterruptedRemoteMoveTests : public RemoteCopyOperationTests
    {
      protected:
        InterruptedRemoteMoveTests()
        {
            // One thing at a time.
            stepBudget_ = std::chrono::milliseconds{0};
        }

        /**
         * @return How many points there were.
         */
        int interruptEverywhere(
            bool isOtherFileSystem,
            RemoteIo::RenameSemantics semantics,
            std::function<bool(RemoteCopyOperation&, int point)> const& completes
        )
        {
            constexpr int maximumPoints = 2000;
            for (int point = 0; point < maximumPoints; ++point)
            {
                useFileSystem(semantics);
                if (isOtherFileSystem)
                    fake_->mount(remote("/to"));
                for (auto const& name : names_)
                    fake_->addFile(remote("/from/tree/" + name), "new " + name);
                fake_->addSymlink(remote("/from/tree/link"), "elsewhere");
                fake_->addDirectory(remote("/from/tree/empty"));
                for (auto const* const name : {"/to/tree/a", "/to/tree/deep/c", "/to/tree/kept"})
                    fake_->addFile(remote(name), "old");
                const auto operation = makeOperation({entry("/from/tree", "/to/tree", true)}, true);
                const bool completed = completes(*operation, point);
                letTheThreadCatchUp();
                for (auto const& name : names_)
                {
                    const auto source = contentOf("/from/tree/" + name);
                    EXPECT_TRUE(source == "new " + name || contentOf("/to/tree/" + name) == "new " + name)
                        << name << " is lost at " << point;
                }
                EXPECT_TRUE(fake_->isSymlink(remote("/from/tree/link")) || fake_->isSymlink(remote("/to/tree/link")))
                    << "The link is lost at " << point;
                EXPECT_EQ(contentOf("/to/tree/kept"), "old");
                if (completed)
                {
                    EXPECT_EQ(pathsBelow("/from"), std::vector<std::string>{});
                    expectNoTemporaryFile();
                    return point;
                }
                if (HasFailure())
                    break;
            }
            return maximumPoints;
        }

        std::vector<std::string> names_{"a", "b", "deep/c", "deep/d", "new/e", "new/f/g"};
    };

    TEST_F(InterruptedRemoteMoveTests, NothingIsLostWhenTheConnectionIs)
    {
        for (const bool isOtherFileSystem : {false, true})
        {
            for (const auto semantics : {RemoteIo::RenameSemantics::Replaces, RemoteIo::RenameSemantics::Refuses})
            {
                const auto points = interruptEverywhere(
                    isOtherFileSystem,
                    semantics,
                    [this](RemoteCopyOperation& operation, int point)
                    {
                        fake_->loseConnectionAfter(static_cast<std::size_t>(point));
                        const auto result = runToEnd(operation);
                        return result.has_value() && operation.getFailed().empty();
                    }
                );
                EXPECT_GT(points, 10);
                EXPECT_LT(points, 2000);
            }
        }
    }

    TEST_F(InterruptedRemoteMoveTests, NothingIsLostWhenItIsCanceled)
    {
        for (const bool isOtherFileSystem : {false, true})
        {
            const auto points = interruptEverywhere(
                isOtherFileSystem,
                RemoteIo::RenameSemantics::Replaces,
                [](RemoteCopyOperation& operation, int point)
                {
                    for (int step = 0; step < point; ++step)
                    {
                        const auto result = operation.work();
                        EXPECT_TRUE(result.has_value());
                        if (!result || *result == Operation::WorkStatus::Complete)
                            return true;
                    }
                    EXPECT_TRUE(operation.cancel(true).has_value());
                    return false;
                }
            );
            EXPECT_GT(points, 10);
            EXPECT_LT(points, 2000);
        }
    }

    TEST_F(RemoteCopyOperationTests, ASourceThatChangedStaysAndSoDoesOneWhoseCopyIsGone)
    {
        fake_->mount(remote("/other"));
        for (auto const* const tree : {"/from/size", "/from/time", "/from/gone", "/from/late"})
            fake_->addFile(remote(std::string{tree} + "/a"), "a");
        fake_->failWhen<RemoteIo::Lstat>(
            [](RemoteIo::Lstat const& lstat)
            {
                return lstat.path.value() == "/other/gone/a";
            },
            RemoteIo::RemoteError{.kind = RemoteIo::RemoteErrorKind::NoSuchFile, .message = "gone"}
        );
        const auto operation = makeOperation(
            {
                entry("/from/size", "/other/size"),
                entry("/from/time", "/other/time"),
                entry("/from/gone", "/other/gone"),
                entry("/from/late", "/other/late"),
            },
            true
        );
        ASSERT_TRUE(workUntil(
            *operation,
            [this]()
            {
                return scanned_.second != 0u;
            }
        ));
        fake_->addFile(remote("/from/size/a"), "changed");
        fake_->setModificationTime(remote("/from/time/a"), 7u);
        fake_->addFile(remote("/from/late/b"), "b");
        ASSERT_TRUE(runToEnd(*operation).has_value());
        EXPECT_EQ(
            failuresOf(*operation),
            (std::map<std::string, ErrorType>{
                {"/from/gone/a", ErrorType::FileStatFailed},
                {"/from/late", ErrorType::DeleteFailed},
                {"/from/size/a", ErrorType::ChangedSinceCompare},
                {"/from/time/a", ErrorType::ChangedSinceCompare},
            })
        );
        EXPECT_EQ(contentOf("/from/size/a"), "changed");
        EXPECT_EQ(contentOf("/from/time/a"), "a");
        EXPECT_EQ(contentOf("/from/gone/a"), "a");
        EXPECT_EQ(pathsBelow("/from/late"), std::vector<std::string>{"/from/late/b"});
    }

    TEST_F(RemoteCopyOperationTests, WhatHappensToASourceAfterItsCopyIsNoticed)
    {
        fake_->mount(remote("/other"));
        // So many that they were looked up with a listing before.
        std::vector<SharedData::RemoteCopyEntry> entries;
        for (int index = 0; index < 20; ++index)
        {
            const auto name = fmt::format("{:02}", index);
            fake_->addFile(remote("/from/" + name), "content");
            entries.push_back(entry("/from/" + name, "/other/" + name));
        }
        auto last = files_->queue({
            .destination = {.server = "server", .path = "/other/19"},
            .partialFile = "/other/19.filepart",
            .source = {.path = "/local/other"},
        });
        last->lineUp({});
        const auto operation = makeOperation(std::move(entries), true);
        operation->fileLine({.files = files_, .server = "server"});
        ASSERT_TRUE(workUntil(
            *operation,
            [&operation]()
            {
                return operation->waitsForFile();
            }
        ));
        fake_->addFile(remote("/from/00"), "changed since");
        fake_->setType(remote("/from/01"), SharedData::FileType::Fifo);
        ASSERT_TRUE(fake_->later(RemoteIo::RemoveFile{.path = remote("/from/02")}).get().has_value());
        last.reset();
        ASSERT_TRUE(runToEnd(*operation).has_value());
        EXPECT_EQ(
            failuresOf(*operation),
            (std::map<std::string, ErrorType>{
                {"/from/00", ErrorType::ChangedSinceCompare},
                {"/from/01", ErrorType::ChangedSinceCompare},
            })
        );
        EXPECT_EQ(pathsBelow("/from"), (std::vector<std::string>{"/from/00", "/from/01"}));
        EXPECT_EQ(contentOf("/from/00"), "changed since");
        EXPECT_EQ(pathsBelow("/other").size(), 20u);
    }

    TEST_F(RemoteCopyOperationTests, WhatIsMountedTwiceIsNotLostWhenItIsMovedOntoItself)
    {
        fake_->addFile(remote("/first/file"), "file");
        fake_->addFile(remote("/first/tree/a"), "a");
        fake_->addFile(remote("/first/tree/deep/b"), "b");
        fake_->addDirectory(remote("/first/tree/empty"));
        fake_->mountTwice(remote("/first"), remote("/second"));
        ASSERT_EQ(contentOf("/second/tree/deep/b"), "b");
        fake_->addFile(remote("/from/other"), "other");
        const auto before = pathsBelow("/first");

        const auto failures = move({
            entry("/first/tree", "/second/tree", true),
            entry("/first/file", "/second/file", true),
            entry("/from/other", "/to/other"),
        });
        EXPECT_EQ(
            failures,
            (std::map<std::string, ErrorType>{
                {"/first/file", ErrorType::CopyIntoItself},
                {"/first/tree/a", ErrorType::CopyIntoItself},
                {"/first/tree/deep/b", ErrorType::CopyIntoItself},
                {"/first/tree/empty", ErrorType::CopyIntoItself},
            })
        );
        EXPECT_EQ(pathsBelow("/first"), before);
        EXPECT_EQ(contentOf("/first/file"), "file");
        EXPECT_EQ(contentOf("/first/tree/deep/b"), "b");
    }

    TEST_F(RemoteCopyOperationTests, AnOwnerTheServerRefusesIsNotTriedForEveryFile)
    {
        fake_->mount(remote("/other"));
        for (int index = 0; index < 30; ++index)
        {
            const auto path = remote(fmt::format("/from/tree/{}", index));
            fake_->addFile(path, "content");
            fake_->setOwner(path, 0u, 34u);
        }
        fake_->failWhen<RemoteIo::CopyOwner>(
            [](RemoteIo::CopyOwner const&)
            {
                return true;
            },
            RemoteIo::RemoteError{.kind = RemoteIo::RemoteErrorKind::PermissionDenied, .message = "denied"}
        );
        EXPECT_TRUE(move({entry("/from/tree", "/other/tree")}).empty());
        EXPECT_EQ(pathsBelow("/from"), std::vector<std::string>{});
        EXPECT_EQ(fake_->started<RemoteIo::CopyOwner>(), 1u);
    }

    TEST_F(RemoteCopyOperationTests, ASourceThatCannotBeRemovedIsListed)
    {
        fake_->mount(remote("/other"));
        fake_->addFile(remote("/from/tree/deep/a"), "a");
        fake_->addFile(remote("/from/tree/deep/b"), "b");
        fake_->failWhen<RemoteIo::RemoveFile>(
            [](RemoteIo::RemoveFile const& remove)
            {
                return remove.path.value() == "/from/tree/deep/a";
            },
            RemoteIo::RemoteError{.kind = RemoteIo::RemoteErrorKind::PermissionDenied, .message = "denied"}
        );
        const auto operation = makeOperation({entry("/from/tree", "/other/tree")}, true);
        EXPECT_TRUE(runToEnd(*operation).has_value());
        EXPECT_EQ(
            failuresOf(*operation), (std::map<std::string, ErrorType>{{"/from/tree/deep/a", ErrorType::DeleteFailed}})
        );
        EXPECT_EQ(countOf(*operation), (std::pair<std::uint64_t, std::uint64_t>{3u, 4u}));
        EXPECT_EQ(contentOf("/from/tree/deep/a"), "a");
        EXPECT_FALSE(fake_->exists(remote("/from/tree/deep/b")));
        EXPECT_EQ(contentOf("/other/tree/deep/a"), "a");
    }

    /**
     * @brief Copies through the channel of a server that speaks SFTP.
     */
    class RemoteCopyOnServerTests : public RealServerTests
    {
      protected:
        static RemoteCopyOperation
        treeCopy(std::shared_ptr<SecureShell::SftpSession> const& sftp, bool mayOverwrite, bool move = false)
        {
            return RemoteCopyOperation{
                sftp,
                RemoteCopyOperation::RemoteCopyOperationOptions{
                    .entries = {{
                        .source = remote("/home/test/tree"),
                        .destination = remote("/home/test/copy"),
                        .mayOverwrite = mayOverwrite,
                    }},
                    .move = move,
                }
            };
        }

        static void createTree(SecureShell::Test::NodeProcessResult& server)
        {
            for (auto const* const directory : {"/home/test/tree", "/home/test/tree/sub"})
                ASSERT_TRUE(server.command("createDirectory", {{"path", directory}, {"mode", 0750}}));
            for (int index = 0; index < 200; ++index)
                ASSERT_TRUE(server.command(
                    "createFile",
                    {{"path", fmt::format("/home/test/tree/sub/{}", index)},
                        {"content", fmt::format("content {}", index)}}
                ));
            ASSERT_TRUE(
                server.command("createSymlink", {{"path", "/home/test/tree/link"}, {"target", "/home/test/tree/sub/1"}})
            );
        }

        static std::vector<std::string> namesIn(SecureShell::SftpSession& sftp, std::string_view directory)
        {
            const auto listed =
                sftp.later(RemoteIo::ListDirectory{.path = remote(directory), .resolveLinks = false}).get();
            std::vector<std::string> names;
            for (auto const& entry : listed.value())
                names.push_back(entry.name);
            return names;
        }

        static std::string contentOf(SecureShell::SftpSession& sftp, std::string_view path)
        {
            return sftp.later(RemoteIo::ReadFile{.path = remote(path)}).get().value_or("(no file)");
        }
    };

    TEST_F(RemoteCopyOnServerTests, ATreeIsCopiedAndMergedWithAndWithoutAReplacingRename)
    {
        for (const bool replaces : {true, false})
        {
            CREATE_SERVER_AND_JOINER(sftpServer);
            ASSERT_TRUE(serverStartResult->command("advertise", {{"name", "copy-data"}}));
            if (replaces)
                ASSERT_TRUE(serverStartResult->command("advertise", {{"name", "posix-rename@openssh.com"}}));
            auto [_, sftp] = createSftpSession(serverStartResult->port);
            createTree(*serverStartResult);

            auto first = treeCopy(sftp, false);
            auto result = runToEnd(first);
            ASSERT_TRUE(result.has_value()) << result.error().toString();
            EXPECT_TRUE(first.getFailed().empty());
            EXPECT_EQ(namesIn(*sftp, "/home/test/copy/sub").size(), namesIn(*sftp, "/home/test/tree/sub").size());
            EXPECT_EQ(contentOf(*sftp, "/home/test/copy/sub/199"), "content 199");
            EXPECT_EQ(
                sftp->later(RemoteIo::ReadLink{.path = remote("/home/test/copy/link")}).get().value_or("(no link)"),
                "/home/test/tree/sub/1"
            );
            EXPECT_EQ(serverStartResult->query("modeAndTimeOf", {{"path", "/home/test/copy/sub"}})->at("mode"), 0750);

            ASSERT_TRUE(
                serverStartResult->command("createFile", {{"path", "/home/test/tree/sub/7"}, {"content", "changed"}})
            );
            auto second = treeCopy(sftp, true);
            result = runToEnd(second);
            ASSERT_TRUE(result.has_value()) << result.error().toString();
            EXPECT_TRUE(second.getFailed().empty());
            EXPECT_EQ(contentOf(*sftp, "/home/test/copy/sub/7"), "changed");
            EXPECT_EQ(namesIn(*sftp, "/home/test/copy/sub").size(), namesIn(*sftp, "/home/test/tree/sub").size());
        }
    }

    TEST_F(RemoteCopyOnServerTests, ATreeIsMovedByRenamingAndByCopying)
    {
        enum class Way
        {
            Renamed,
            Copied,
            Impossible,
        };
        for (const auto way : {Way::Renamed, Way::Copied, Way::Impossible})
        {
            CREATE_SERVER_AND_JOINER(sftpServer);
            if (way != Way::Impossible)
                ASSERT_TRUE(serverStartResult->command("advertise", {{"name", "copy-data"}}));
            ASSERT_TRUE(serverStartResult->command("advertise", {{"name", "posix-rename@openssh.com"}}));
            auto [_, sftp] = createSftpSession(serverStartResult->port);
            createTree(*serverStartResult);
            const auto names = namesIn(*sftp, "/home/test/tree/sub").size();
            // How a server answers a rename to another file system.
            if (way != Way::Renamed)
                ASSERT_TRUE(serverStartResult->command("failRenames", {{"after", 0}, {"count", 1}}));

            auto operation = treeCopy(sftp, false, true);
            const auto result = runToEnd(operation);
            const bool isMoved = way != Way::Impossible;
            EXPECT_EQ(result.has_value(), isMoved);
            EXPECT_EQ(operation.getFailed().empty(), isMoved);
            const auto isThere = [&sftp](std::string_view path)
            {
                return sftp->later(RemoteIo::Lstat{.path = remote(path)}).get().has_value();
            };
            EXPECT_EQ(isThere("/home/test/tree"), !isMoved);
            EXPECT_EQ(isThere("/home/test/copy"), isMoved);
            const std::string place = isMoved ? "/home/test/copy" : "/home/test/tree";
            EXPECT_EQ(namesIn(*sftp, place + "/sub").size(), names);
            EXPECT_EQ(contentOf(*sftp, place + "/sub/199"), "content 199");
            EXPECT_EQ(
                sftp->later(RemoteIo::ReadLink{.path = remote(place + "/link")}).get().value_or("(no link)"),
                "/home/test/tree/sub/1"
            );
        }
    }

    TEST_F(RemoteCopyOnServerTests, AFileThatCannotLeaveItsPlaceIsListed)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        ASSERT_TRUE(serverStartResult->command("advertise", {{"name", "posix-rename@openssh.com"}}));
        ASSERT_TRUE(serverStartResult->command("advertise", {{"name", "hardlink@openssh.com"}}));
        auto [_, sftp] = createSftpSession(serverStartResult->port);
        ASSERT_TRUE(serverStartResult->command("createFile", {{"path", "/home/test/source"}, {"content", "content"}}));
        ASSERT_TRUE(serverStartResult->command("failRemoves", nlohmann::json::object()));
        RemoteCopyOperation operation{
            sftp,
            RemoteCopyOperation::RemoteCopyOperationOptions{
                .entries = {{.source = remote("/home/test/source"), .destination = remote("/home/test/moved")}},
                .move = true,
            }
        };
        EXPECT_FALSE(runToEnd(operation).has_value());
        ASSERT_EQ(operation.getFailed().size(), 1u);
        EXPECT_EQ(operation.getFailed().front().second.type, Operation::ErrorType::DeleteFailed);
        EXPECT_EQ(contentOf(*sftp, "/home/test/source"), "content");
    }

    TEST_F(RemoteCopyOnServerTests, ACanceledCopyLeavesNoTemporaryFileOnTheServer)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        ASSERT_TRUE(serverStartResult->command("advertise", {{"name", "copy-data"}}));
        auto [_, sftp] = createSftpSession(serverStartResult->port);
        createTree(*serverStartResult);
        ASSERT_TRUE(serverStartResult->command("holdRequests", {{"name", "copy-data"}}));

        const auto files = std::make_shared<WrittenFiles>();
        auto operation = treeCopy(sftp, false);
        operation.fileLine({.files = files, .server = "server"});
        ASSERT_TRUE(workUntil(
            operation,
            [&serverStartResult]()
            {
                return serverStartResult->query("waitForHeldRequests", {{"count", 1}, {"timeoutMs", 1}}) == 1;
            }
        ));
        ASSERT_TRUE(operation.cancel(true).has_value());
        ASSERT_TRUE(serverStartResult->command("holdRequests", nlohmann::json::object()));
        ASSERT_TRUE(serverStartResult->command("releaseRequests", nlohmann::json::object()));

        // The files are free once the server removed what it had begun.
        const auto deadline = std::chrono::steady_clock::now() + 10s;
        while (!files->partialFiles("server").empty() && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(2ms);
        EXPECT_TRUE(files->partialFiles("server").empty());
        for (auto const& name : namesIn(*sftp, "/home/test/copy/sub"))
            EXPECT_FALSE(name.ends_with(".filepart")) << name;
    }

    TEST_F(RemoteCopyOnServerTests, ATransferHearsOfACopyThatArrivedAlthoughItWasCanceled)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        ASSERT_TRUE(serverStartResult->command("advertise", {{"name", "copy-data"}}));
        auto [_, sftp] = createSftpSession(serverStartResult->port);
        ASSERT_TRUE(serverStartResult->command("createFile", {{"path", "/home/test/source"}, {"content", "copied"}}));
        ASSERT_TRUE(serverStartResult->command("holdRequests", {{"name", "RENAME"}}));

        const auto files = std::make_shared<WrittenFiles>();
        // Shared, the operation may be gone when the server is done.
        const auto lastCount = std::make_shared<std::atomic_uint64_t>(0u);
        RemoteCopyOperation operation{
            sftp,
            RemoteCopyOperation::RemoteCopyOperationOptions{
                .progress =
                    [lastCount](SharedData::BulkProgress const& progress)
                {
                    lastCount->store(progress.fileCurrentIndex);
                },
                .entries = {{.source = remote("/home/test/source"), .destination = remote("/home/test/copy")}},
            }
        };
        operation.fileLine({.files = files, .server = "server"});
        ASSERT_TRUE(workUntil(
            operation,
            [&serverStartResult]()
            {
                return serverStartResult->query("waitForHeldRequests", {{"count", 1}, {"timeoutMs", 1}}) == 1;
            }
        ));
        std::promise<void> hasCome;
        const auto next = files->queue({
            .destination = {.server = "server", .path = "/home/test/copy"},
            .partialFile = "/home/test/copy.filepart",
            .source = {.path = "/local/next"},
        });
        next->lineUp(
            [&hasCome]()
            {
                hasCome.set_value();
            }
        );
        ASSERT_TRUE(operation.cancel(true).has_value());
        EXPECT_FALSE(next->hasCome());
        ASSERT_TRUE(serverStartResult->command("holdRequests", nlohmann::json::object()));
        ASSERT_TRUE(serverStartResult->command("releaseRequests", nlohmann::json::object()));

        ASSERT_EQ(hasCome.get_future().wait_for(10s), std::future_status::ready);
        EXPECT_EQ(lastCount->load(), 1u) << "the canceled operation counts it";
        ASSERT_TRUE(next->arrivedState().has_value());
        EXPECT_EQ(next->arrivedState()->size, 6u);
        EXPECT_EQ(contentOf(*sftp, "/home/test/copy"), "copied");
    }

    TEST_F(RemoteCopyOnServerTests, ACopyGoesOnInAnotherChannelWhenTheServerEndsIt)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        ASSERT_TRUE(serverStartResult->command("advertise", {{"name", "copy-data"}}));
        auto [_, sftp] = createSftpSession(serverStartResult->port);
        createTree(*serverStartResult);
        ASSERT_TRUE(serverStartResult->command("endChannelAfterCloses", {{"count", 10}}));
        auto operation = treeCopy(sftp, false);
        const auto result = runToEnd(operation);
        ASSERT_TRUE(result.has_value()) << result.error().toString();
        // Only what the server worked on when it ended the channel.
        EXPECT_LE(operation.getFailed().size(), 64u);
        const auto deadline = std::chrono::steady_clock::now() + 10s;
        const auto countLeft = [&]()
        {
            return std::ranges::count_if(
                namesIn(*sftp, "/home/test/copy/sub"),
                [](std::string const& name)
                {
                    return name.ends_with(".filepart");
                }
            );
        };
        while (countLeft() != 0 && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(2ms);
        EXPECT_EQ(countLeft(), 0);
        // One that was on its way when the channel ended may be there although it counts as failed.
        EXPECT_GE(
            namesIn(*sftp, "/home/test/copy/sub").size() + operation.getFailed().size(),
            namesIn(*sftp, "/home/test/tree/sub").size()
        );
    }

    TEST_F(RemoteCopyOnServerTests, ANameThatLeadsElsewhereIsListedAndNotFollowed)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        ASSERT_TRUE(serverStartResult->command("advertise", {{"name", "copy-data"}}));
        auto [_, sftp] = createSftpSession(serverStartResult->port);
        createTree(*serverStartResult);
        ASSERT_TRUE(serverStartResult->command("rawName", {{"directory", "/home/test/tree"}, {"name", "x/.."}}));

        auto operation = treeCopy(sftp, false);
        ASSERT_TRUE(runToEnd(operation).has_value());
        ASSERT_EQ(operation.getFailed().size(), 1u);
        EXPECT_EQ(operation.getFailed().front().first, "/home/test/tree/x/..");
        EXPECT_EQ(operation.getFailed().front().second.type, Operation::ErrorType::InvalidName);
        EXPECT_EQ(contentOf(*sftp, "/home/test/copy/sub/199"), "content 199");
    }

    TEST_F(RemoteCopyOnServerTests, ARefusedSecondChannelFailsTheOperationOnce)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        ASSERT_TRUE(serverStartResult->command("advertise", {{"name", "copy-data"}}));
        auto [_, sftp] = createSftpSession(serverStartResult->port);
        createTree(*serverStartResult);
        ASSERT_TRUE(serverStartResult->command("refuseSessionsAfter", {{"count", 0}}));

        auto operation = treeCopy(sftp, false);
        const auto result = runToEnd(operation);
        ASSERT_FALSE(result.has_value());
        ASSERT_TRUE(result.error().remoteError.has_value());
        EXPECT_EQ(result.error().remoteError->kind, RemoteIo::RemoteErrorKind::ConnectionLimit);
        EXPECT_TRUE(operation.getFailed().empty());
    }
}
