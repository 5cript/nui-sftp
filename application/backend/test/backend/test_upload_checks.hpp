#pragma once

#include <backend/sftp/bulk_upload_operation.hpp>
#include <backend/sftp/compared_state_check.hpp>
#include <backend/sftp/local_scan_operation.hpp>
#include <backend/sftp/upload_operation.hpp>
#include <constants/sftp.hpp>
#include <remote_io/async/processing_thread.hpp>
#include <remote_io/fake_remote_file_system.hpp>
#include <utility/temporary_directory.hpp>
#include "operation_runs.hpp"
#include "real_server_tests.hpp"

#include <fmt/format.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <string>
#include <vector>

extern std::filesystem::path temporaryRoot;

namespace Test
{
    /**
     * @brief The checks of an upload: ProbeEntry where the file system answers it, and nothing but the unsafe fast mode
     *        where it cannot, as on an FTP server without MLST and SIZE.
     */
    class UploadCheckTests : public ::testing::Test
    {
      protected:
        UploadCheckTests()
        {
            processingThread_.start(std::chrono::milliseconds{1});
        }
        ~UploadCheckTests() override
        {
            processingThread_.stop();
        }
        UploadCheckTests(UploadCheckTests const&) = delete;
        UploadCheckTests& operator=(UploadCheckTests const&) = delete;
        UploadCheckTests(UploadCheckTests&&) = delete;
        UploadCheckTests& operator=(UploadCheckTests&&) = delete;

        std::shared_ptr<RemoteIo::Test::FakeRemoteFileSystem>
        makeFake(bool probesEntries, std::optional<std::size_t> writableBytes = std::nullopt)
        {
            auto fake = std::make_shared<RemoteIo::Test::FakeRemoteFileSystem>(
                strand_.get(),
                RemoteIo::Test::FakeRemoteFileSystem::Options{
                    .capabilities = {.setModificationTime = true, .probeEntries = probesEntries},
                    .writableBytes = writableBytes,
                }
            );
            fake->addDirectory(remote("/home/test"));
            return fake;
        }

        /**
         * @brief A fake whose asynchronous writes leave out what follows @p bytes and fail as Truncated.
         */
        std::shared_ptr<RemoteIo::Test::FakeRemoteFileSystem> makeTruncating(std::size_t bytes)
        {
            RemoteIo::Test::FakeRemoteFileSystem::Options options{
                .capabilities = {.setModificationTime = true, .probeEntries = true}
            };
            options.truncatedAsyncWrite = bytes;
            auto fake = std::make_shared<RemoteIo::Test::FakeRemoteFileSystem>(strand_.get(), std::move(options));
            fake->addDirectory(remote("/home/test"));
            return fake;
        }

        /**
         * @brief Returns once every task queued on the strand of @p fake ran, the removal of a part among them.
         */
        static void flushStrand(RemoteIo::Test::FakeRemoteFileSystem& fake)
        {
            fake.performPromise(
                    []()
                    {
                        return true;
                    }
            ).wait();
        }

        Paths::LocalPath writeLocalFile(std::string const& name, std::string const& content) const
        {
            const auto local = localDirectory_.path() / name;
            std::filesystem::create_directories(local.parent_path());
            std::ofstream{local, std::ios::binary} << content;
            return toLocal(local);
        }

        /**
         * @brief An upload of @p content, every option a file upload could ask for set: none of them may apply.
         */
        static UploadOperation::UploadOperationOptions contentUploadOf(std::string const& name, std::string content)
        {
            return {
                .remotePath = remote("/home/test/" + name),
                .content = std::make_shared<std::string const>(std::move(content)),
                .mayOverwrite = true,
                .sourceMayVanish = true,
                .unsafeFastMode = []()
                {
                    return true;
                },
            };
        }

        UploadOperation::UploadOperationOptions
        uploadOf(std::string const& name, std::string const& content, bool unsafeFast) const
        {
            return {
                .remotePath = remote("/home/test/" + name),
                .localPath = writeLocalFile(name, content),
                .unsafeFastMode = [unsafeFast]()
                {
                    return unsafeFast;
                },
            };
        }

        /**
         * @brief ComparedStateCheck::requireUnchangedRemoteInStrand of @p path on the strand of @p fake.
         */
        static std::expected<void, Operation::Error> checkUnchanged(
            RemoteIo::Test::FakeRemoteFileSystem& fake,
            std::string const& path,
            SharedData::ComparedState const& compared
        )
        {
            return fake
                .performPromise(
                    [&fake, &path, &compared]()
                    {
                        return ComparedStateCheck::requireUnchangedRemoteInStrand(fake, remote(path), compared);
                    }
                )
                .get();
        }

        /**
         * @brief What a sync compare saw of a 3 byte file whose time a listing showed to the minute.
         */
        static SharedData::ComparedState listedByMinute(std::uint64_t mtime)
        {
            return SharedData::ComparedState{
                .exists = true,
                .type = SharedData::FileType::Regular,
                .size = 3u,
                .mtime = mtime - mtime % 60u,
                .mtimePrecision = SharedData::TimePrecision::Minute,
            };
        }

        /**
         * @brief Records the ProbeEntry operations @p fake starts from now on.
         */
        static std::shared_ptr<std::vector<RemoteIo::ProbeEntry>>
        recordProbes(RemoteIo::Test::FakeRemoteFileSystem& fake)
        {
            auto probes = std::make_shared<std::vector<RemoteIo::ProbeEntry>>();
            fake.failWhen<RemoteIo::ProbeEntry>(
                [probes](RemoteIo::ProbeEntry const& probe)
                {
                    probes->push_back(probe);
                    return false;
                },
                {}
            );
            return probes;
        }

        static bool probedAnyEntryAt(std::vector<RemoteIo::ProbeEntry> const& probes, std::string const& path)
        {
            return std::ranges::any_of(
                probes,
                [&path](RemoteIo::ProbeEntry const& probe)
                {
                    return probe.path == remote(path) && probe.lookingFor == RemoteIo::ProbeFor::AnyEntry;
                }
            );
        }

        /** @brief 2023-11-14 22:13:57 UTC. */
        static constexpr std::uint64_t fileTime{1700000037u};

        Utility::TemporaryDirectory localDirectory_{temporaryRoot, true};
        RemoteIo::ProcessingThread processingThread_{};
        std::unique_ptr<RemoteIo::ProcessingStrand> strand_{processingThread_.createStrand()};
    };

    TEST_F(UploadCheckTests, ASafeUploadChecksWithProbesAndListsNothing)
    {
        const auto fake = makeFake(true);
        UploadOperation operation{fake, uploadOf("safe.txt", "safe content", false)};

        const auto result = runToEnd(operation);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(fake->contentOf(remote("/home/test/safe.txt")), "safe content");
        EXPECT_GT(fake->started<RemoteIo::ProbeEntry>(), 0u);
        EXPECT_EQ(fake->started<RemoteIo::Lstat>(), 0u);
    }

    TEST_F(UploadCheckTests, ATruncatedUploadKeepsTheDestinationAndLeavesNoPartToContinue)
    {
        for (const bool unsafeFast : {false, true})
        {
            const auto name = fmt::format("cut-{}.txt", unsafeFast);
            const auto fake = makeTruncating(6u);
            if (!unsafeFast)
                fake->addFile(remote("/home/test/" + name), "old content");
            auto options = uploadOf(name, "new content", unsafeFast);
            options.mayOverwrite = true;
            options.bigFileOptimized = true;
            UploadOperation operation{fake, std::move(options)};

            const auto result = runToEnd(operation);
            flushStrand(*fake);

            ASSERT_FALSE(result.has_value()) << name << " completed";
            ASSERT_TRUE(result.error().remoteError.has_value()) << result.error().toString();
            EXPECT_EQ(result.error().remoteError->kind, RemoteIo::RemoteErrorKind::Truncated);
            EXPECT_EQ(operation.state(), SharedData::OperationState::Failed);
            EXPECT_EQ(fake->started<RemoteIo::Rename>(), 0u) << name;
            EXPECT_FALSE(fake->exists(remote("/home/test/" + name + ".filepart"))) << name;
            if (unsafeFast)
                EXPECT_FALSE(fake->exists(remote("/home/test/" + name)));
            else
                EXPECT_EQ(fake->contentOf(remote("/home/test/" + name)), "old content");
        }
    }

    TEST_F(UploadCheckTests, ATruncatedUploadThatContinuedAPartRemovesIt)
    {
        const auto fake = makeTruncating(2u);
        fake->addFile(remote("/home/test/cut.txt.filepart"), "new ");
        auto options = uploadOf("cut.txt", "new content", false);
        options.tryContinue = true;
        options.bigFileOptimized = true;
        UploadOperation operation{fake, std::move(options)};

        const auto result = runToEnd(operation);
        flushStrand(*fake);

        ASSERT_FALSE(result.has_value());
        EXPECT_FALSE(fake->exists(remote("/home/test/cut.txt.filepart")));
        EXPECT_FALSE(fake->exists(remote("/home/test/cut.txt")));
    }

    TEST_F(UploadCheckTests, AnAsynchronousUploadThatFailsOtherwiseKeepsItsPart)
    {
        const auto fake = makeFake(true, 6u);
        auto options = uploadOf("full.txt", "new content", false);
        options.tryContinue = true;
        options.bigFileOptimized = true;
        fake->addFile(remote("/home/test/full.txt.filepart"), "new ");
        UploadOperation operation{fake, std::move(options)};

        const auto result = runToEnd(operation);
        flushStrand(*fake);

        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(fake->contentOf(remote("/home/test/full.txt.filepart")), "new ");
    }

    TEST_F(UploadCheckTests, AnAsynchronousUploadCompletesNewEmptyAndContinued)
    {
        struct Case
        {
            std::string name;
            std::string content;
            std::string part;
        };
        const std::vector<Case> cases{
            {"new.txt", "new content", ""},
            {"empty.txt", "", ""},
            {"continued.txt", "new content", "new "},
        };
        for (auto const& [name, content, part] : cases)
        {
            const auto fake = makeFake(true);
            if (!part.empty())
                fake->addFile(remote("/home/test/" + name + ".filepart"), part);
            auto options = uploadOf(name, content, false);
            options.tryContinue = true;
            options.bigFileOptimized = true;
            UploadOperation operation{fake, std::move(options)};

            const auto result = runToEnd(operation);

            ASSERT_TRUE(result.has_value()) << name << ": " << result.error().toString();
            EXPECT_EQ(fake->contentOf(remote("/home/test/" + name)), content) << name;
            EXPECT_FALSE(fake->exists(remote("/home/test/" + name + ".filepart"))) << name;
        }
    }

    TEST_F(UploadCheckTests, WithoutProbesASafeUploadIsRefusedBeforeItTouchesTheServer)
    {
        const auto fake = makeFake(false);
        UploadOperation operation{fake, uploadOf("safe.txt", "safe content", false)};

        const auto result = runToEnd(operation);

        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error().type, Operation::ErrorType::CannotCheckDestination);
        EXPECT_TRUE(result.error().extraInfo.has_value());
        EXPECT_EQ(fake->started<RemoteIo::OpenFile>(), 0u);
        EXPECT_EQ(fake->started<RemoteIo::Lstat>(), 0u);
        EXPECT_FALSE(fake->exists(remote("/home/test/safe.txt")));
    }

    TEST_F(UploadCheckTests, WithoutProbesAnUnsafeFastUploadReplacesAnExistingFile)
    {
        const auto fake = makeFake(false);
        fake->addFile(remote("/home/test/kept.txt"), "old content");
        UploadOperation operation{fake, uploadOf("kept.txt", "new content", true)};

        const auto result = runToEnd(operation);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(fake->contentOf(remote("/home/test/kept.txt")), "new content");
        EXPECT_EQ(fake->started<RemoteIo::Lstat>(), 0u);
        EXPECT_EQ(fake->started<RemoteIo::ProbeEntry>(), 0u);
    }

    TEST_F(UploadCheckTests, WithoutProbesAnUnsafeFastUploadOfAnySizeGoesStraightToItsDestination)
    {
        const auto fake = makeFake(false);
        const std::string content(Constants::unsafeFastSizeLimit, 'x');
        UploadOperation operation{fake, uploadOf("big.bin", content, true)};

        const auto result = runToEnd(operation);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(fake->contentOf(remote("/home/test/big.bin")), content);
        EXPECT_FALSE(fake->exists(remote("/home/test/big.bin.filepart")));
        EXPECT_EQ(fake->started<RemoteIo::Rename>(), 0u);
    }

    TEST_F(UploadCheckTests, WithoutProbesAFolderUploadIsRefusedOnceAndCreatesNothing)
    {
        const auto fake = makeFake(false);
        for (auto const* name : {"tree/a.txt", "tree/b.txt", "tree/sub/c.txt"})
            writeLocalFile(name, name);
        const auto local = toLocal(localDirectory_.path() / "tree");
        BulkUploadOperation operation{
            fake,
            {
                .remotePath = remote("/home/test/tree"),
                .localPath = local,
                .individualOptions = {
                    .unsafeFastMode = []()
                    {
                        return false;
                    }
                },
            }
        };
        operation.scanFirst(
            std::make_unique<LocalScanOperation>(LocalScanOperation::ScanOperationOptions{.localPath = local})
        );

        const auto result = runToEnd(operation);

        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error().type, Operation::ErrorType::CannotCheckDestination);
        EXPECT_FALSE(fake->exists(remote("/home/test/tree")));
        EXPECT_EQ(fake->started<RemoteIo::OpenFile>(), 0u);
    }

    TEST_F(UploadCheckTests, ASyncedFileIsCheckedWithTheProbeAtThePrecisionOfItsListing)
    {
        const auto fake = makeFake(true);
        fake->addFile(remote("/home/test/synced.txt"), "old");
        fake->setModificationTime(remote("/home/test/synced.txt"), fileTime);
        auto options = uploadOf("synced.txt", "new content", false);
        options.mayOverwrite = true;
        options.comparedDestination = listedByMinute(fileTime);
        UploadOperation operation{fake, std::move(options)};

        const auto result = runToEnd(operation);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(fake->contentOf(remote("/home/test/synced.txt")), "new content");
        EXPECT_EQ(fake->started<RemoteIo::Lstat>(), 0u);
    }

    TEST_F(UploadCheckTests, AProbedTimeOnAnotherClockIsCheckedAgainstTheListing)
    {
        RemoteIo::Test::FakeRemoteFileSystem::Options options{.capabilities = {.probeEntries = true}};
        options.probeTimeShift = 2u * 60u * 60u;
        const auto fake = std::make_shared<RemoteIo::Test::FakeRemoteFileSystem>(strand_.get(), options);
        fake->addFile(remote("/home/test/synced.txt"), "old");
        fake->setModificationTime(remote("/home/test/synced.txt"), fileTime);

        const auto checked = checkUnchanged(*fake, "/home/test/synced.txt", listedByMinute(fileTime));

        EXPECT_TRUE(checked.has_value()) << checked.error().toString();
        EXPECT_EQ(fake->started<RemoteIo::ProbeEntry>(), 1u);
        EXPECT_EQ(fake->started<RemoteIo::Lstat>(), 1u);
    }

    TEST_F(UploadCheckTests, AChangeTheProbeCannotHaveMadeIsChangedWithoutTheListing)
    {
        const auto fake = makeFake(true);
        fake->addFile(remote("/home/test/synced.txt"), "four");
        fake->setModificationTime(remote("/home/test/synced.txt"), fileTime);
        auto exact = listedByMinute(fileTime);
        exact.size = 4u;
        exact.mtimePrecision = SharedData::TimePrecision::Second;

        const auto otherSize = checkUnchanged(*fake, "/home/test/synced.txt", listedByMinute(fileTime));
        const auto otherTime = checkUnchanged(*fake, "/home/test/synced.txt", exact);

        ASSERT_FALSE(otherSize.has_value());
        EXPECT_EQ(otherSize.error().type, Operation::ErrorType::ChangedSinceCompare);
        ASSERT_FALSE(otherTime.has_value());
        EXPECT_EQ(otherTime.error().type, Operation::ErrorType::ChangedSinceCompare);
        EXPECT_EQ(fake->started<RemoteIo::Lstat>(), 0u);
    }

    TEST_F(UploadCheckTests, OnlyADifferenceTheProbeMayHaveMadeAsksTheListing)
    {
        using SharedData::ComparedState;
        using SharedData::FileType;
        using SharedData::TimePrecision;
        const ComparedState exactFile{.exists = true, .type = FileType::Regular, .size = 3u, .mtime = fileTime};
        auto laterFile = exactFile;
        laterFile.mtime += 60u;
        auto listedFile = exactFile;
        listedFile.mtimePrecision = TimePrecision::Minute;
        auto untimedFile = exactFile;
        untimedFile.mtime = 0u;
        const ComparedState link{.exists = true, .type = FileType::Symlink, .linkTarget = "a"};

        EXPECT_FALSE(ComparedStateCheck::probeMayMislead(exactFile, laterFile)) << "both times are exact";
        EXPECT_TRUE(ComparedStateCheck::probeMayMislead(listedFile, laterFile)) << "a listing may read another clock";
        EXPECT_TRUE(ComparedStateCheck::probeMayMislead(exactFile, untimedFile)) << "the probe told no time";
        EXPECT_TRUE(ComparedStateCheck::probeMayMislead(link, exactFile)) << "the probe may follow the link";
        EXPECT_FALSE(ComparedStateCheck::probeMayMislead(ComparedState{}, exactFile)) << "something appeared";
        auto biggerFile = laterFile;
        biggerFile.size = 4u;
        EXPECT_FALSE(ComparedStateCheck::probeMayMislead(listedFile, biggerFile)) << "the size is exact";
    }

    TEST_F(UploadCheckTests, ASmallFileIsCheckedForFilesOnlyAndOnlyBeforeTheRename)
    {
        const auto fake = makeFake(true);
        const auto probes = recordProbes(*fake);
        UploadOperation operation{fake, uploadOf("small.txt", std::string(4u * 1024u, 's'), false)};

        const auto result = runToEnd(operation);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        ASSERT_EQ(probes->size(), 2u);
        EXPECT_EQ(probes->at(0).path, remote("/home/test/small.txt.filepart"));
        EXPECT_EQ(probes->at(0).lookingFor, RemoteIo::ProbeFor::File);
        EXPECT_EQ(probes->at(1).path, remote("/home/test/small.txt"));
        EXPECT_EQ(probes->at(1).lookingFor, RemoteIo::ProbeFor::File);
    }

    TEST_F(UploadCheckTests, ALargerFileOrTheOptionOffChecksTheDestinationFirst)
    {
        const auto fake = makeFake(true);
        const auto probes = recordProbes(*fake);
        UploadOperation larger{fake, uploadOf("larger.txt", std::string(4u * 1024u + 1u, 'l'), false)};
        auto options = uploadOf("checked.txt", "small", false);
        options.uncheckedUpToBytes = std::nullopt;
        UploadOperation checked{fake, std::move(options)};

        ASSERT_TRUE(runToEnd(larger).has_value());
        ASSERT_TRUE(runToEnd(checked).has_value());

        EXPECT_TRUE(probedAnyEntryAt(*probes, "/home/test/larger.txt"));
        EXPECT_TRUE(probedAnyEntryAt(*probes, "/home/test/checked.txt"));
    }

    TEST_F(UploadCheckTests, AnUploadThatMayOverwriteChecksNothingBeforeItSends)
    {
        const auto fake = makeFake(true);
        fake->addFile(remote("/home/test/replaced.txt"), "old content");
        auto options = uploadOf("replaced.txt", std::string(64u * 1024u, 'r'), false);
        options.mayOverwrite = true;
        UploadOperation operation{fake, std::move(options)};
        const auto probes = recordProbes(*fake);
        ASSERT_TRUE(operation.prepare().has_value());

        EXPECT_FALSE(probedAnyEntryAt(*probes, "/home/test/replaced.txt"));
        EXPECT_EQ(fake->contentOf(remote("/home/test/replaced.txt")), "old content");
    }

    TEST_F(UploadCheckTests, ASmallFileOntoAnExistingOneIsRefusedAtTheRenameAndLeavesNoPart)
    {
        const auto fake = makeFake(true);
        fake->addFile(remote("/home/test/kept.txt"), "kept content");
        UploadOperation operation{fake, uploadOf("kept.txt", "new content", false)};

        const auto result = runToEnd(operation);

        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error().type, Operation::ErrorType::FileExists);
        EXPECT_EQ(fake->contentOf(remote("/home/test/kept.txt")), "kept content");
        EXPECT_FALSE(fake->exists(remote("/home/test/kept.txt.filepart")));
    }

    TEST_F(UploadCheckTests, ContentIsSentThoughItsOptionsSaySkipAVanishedSourceAndWriteUnsafely)
    {
        const auto fake = makeFake(true);
        fake->addFile(remote("/home/test/notes.txt"), "old content");
        UploadOperation operation{fake, contentUploadOf("notes.txt", "new content")};

        const auto result = runToEnd(operation);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(operation.state(), SharedData::OperationState::Completed);
        EXPECT_EQ(fake->contentOf(remote("/home/test/notes.txt")), "new content");
        // Through a part that replaced the file, not written onto it.
        EXPECT_GT(fake->started<RemoteIo::Rename>(), 0u);
        EXPECT_FALSE(fake->exists(remote("/home/test/notes.txt.save.filepart")));
        // The server's time of the write stays.
        EXPECT_EQ(fake->started<RemoteIo::SetModificationTime>(), 0u);
    }

    TEST_F(UploadCheckTests, ContentThatFailsWhileItIsWrittenLeavesNoPart)
    {
        const auto fake = makeFake(true, 4096u);
        UploadOperation operation{fake, contentUploadOf("big.bin", std::string(64u * 1024u, 'c'))};

        const auto result = runToEnd(operation);
        // The removal of the part is queued on the strand.
        ASSERT_EQ(
            fake->performPromise(
                    []()
                    {
                        return true;
                    }
            ).wait_for(std::chrono::seconds{5}),
            std::future_status::ready
        );

        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(operation.state(), SharedData::OperationState::Failed);
        EXPECT_FALSE(fake->exists(remote("/home/test/big.bin.save.filepart")));
        EXPECT_FALSE(fake->exists(remote("/home/test/big.bin")));
    }

    TEST_F(UploadCheckTests, ContentToAServerThatCannotCheckItsDestinationReplacesItUnchecked)
    {
        // An FTP server without MLST and SIZE: the save goes, though nothing tells whether others changed the file.
        const auto fake = makeFake(false);
        fake->addFile(remote("/home/test/notes.txt"), "theirs");
        auto options = contentUploadOf("notes.txt", "mine");
        options.comparedDestination = SharedData::ComparedState{.exists = true, .size = 99u, .mtime = 1u};
        UploadOperation operation{fake, std::move(options)};

        const auto result = runToEnd(operation);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(fake->contentOf(remote("/home/test/notes.txt")), "mine");
        EXPECT_FALSE(fake->exists(remote("/home/test/notes.txt.save.filepart")));
    }

    TEST_F(UploadCheckTests, ContentWhoseDestinationCannotBeLookedUpIsNotSent)
    {
        const auto fake = makeFake(true);
        fake->addFile(remote("/home/test/notes.txt"), "old");
        fake->failWhen<RemoteIo::Lstat>(
            [](RemoteIo::Lstat const& lstat)
            {
                return lstat.path == remote("/home/test/notes.txt");
            },
            RemoteIo::RemoteError{.kind = RemoteIo::RemoteErrorKind::PermissionDenied, .message = "denied"}
        );
        UploadOperation operation{fake, contentUploadOf("notes.txt", "new")};

        const auto result = runToEnd(operation);

        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(fake->started<RemoteIo::OpenFile>(), 0u);
        EXPECT_EQ(fake->contentOf(remote("/home/test/notes.txt")), "old");
    }

    TEST_F(UploadCheckTests, ContentToAFileWhoseModeTheServerDoesNotTellGetsTheDefaultMode)
    {
        using std::filesystem::perms;
        const auto fake = makeFake(true);
        fake->addFile(remote("/home/test/notes.txt"), "old");
        fake->setMode(remote("/home/test/notes.txt"), perms::unknown);
        auto options = contentUploadOf("notes.txt", "new");
        options.filePermissions = perms::owner_read | perms::owner_write | perms::group_read;
        UploadOperation operation{fake, std::move(options)};

        const auto result = runToEnd(operation);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(
            fake->modeOf(remote("/home/test/notes.txt")), perms::owner_read | perms::owner_write | perms::group_read
        );
    }

    TEST_F(UploadCheckTests, ContentToADirectoryIsRefusedBeforeAnythingIsWritten)
    {
        const auto fake = makeFake(true);
        fake->addDirectory(remote("/home/test/notes.txt"));
        UploadOperation operation{fake, contentUploadOf("notes.txt", std::string(64u * 1024u, 'c'))};

        const auto result = runToEnd(operation);

        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error().type, Operation::ErrorType::NotAFile);
        EXPECT_EQ(fake->started<RemoteIo::OpenFile>(), 0u);
    }

    TEST_F(UploadCheckTests, ThePartOfContentHasTheModeOfTheFileFromItsOpen)
    {
        using std::filesystem::perms;
        const auto fake = makeFake(true);
        fake->addFile(remote("/home/test/.env"), "SECRET=1\n");
        fake->setMode(remote("/home/test/.env"), perms::owner_read | perms::owner_write);
        std::vector<perms> opened{};
        fake->failWhen<RemoteIo::OpenFile>(
            [&opened](RemoteIo::OpenFile const& open)
            {
                opened.push_back(open.permissions);
                return false;
            },
            {}
        );
        auto options = contentUploadOf(".env", "SECRET=2\n");
        options.filePermissions = perms::owner_read | perms::owner_write | perms::group_read | perms::others_read;
        UploadOperation operation{fake, std::move(options)};

        const auto result = runToEnd(operation);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(opened, std::vector{perms::owner_read | perms::owner_write});
        EXPECT_EQ(fake->modeOf(remote("/home/test/.env")), perms::owner_read | perms::owner_write);
    }

    TEST_F(UploadCheckTests, ContentWhosePartWouldBeOpenToMoreUsersIsNotSaved)
    {
        // An FTP server creates every file rw-r--r-- and refuses SITE CHMOD.
        using std::filesystem::perms;
        const auto fake = std::make_shared<RemoteIo::Test::FakeRemoteFileSystem>(
            strand_.get(),
            RemoteIo::Test::FakeRemoteFileSystem::Options{
                .capabilities = {.probeEntries = true},
                .createdMode = perms::owner_read | perms::owner_write | perms::group_read | perms::others_read,
            }
        );
        fake->addFile(remote("/home/test/.env"), "SECRET=1\n");
        fake->setMode(remote("/home/test/.env"), perms::owner_read | perms::owner_write);
        fake->failWhen<RemoteIo::SetPermissions>(
            [](RemoteIo::SetPermissions const&)
            {
                return true;
            },
            RemoteIo::RemoteError{.kind = RemoteIo::RemoteErrorKind::Unsupported, .message = "no SITE CHMOD"}
        );
        UploadOperation operation{fake, contentUploadOf(".env", "SECRET=2\n")};

        const auto result = runToEnd(operation);

        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error().type, Operation::ErrorType::CannotSetFilePermissions);
        EXPECT_EQ(fake->contentOf(remote("/home/test/.env")), "SECRET=1\n");
        EXPECT_EQ(fake->modeOf(remote("/home/test/.env")), perms::owner_read | perms::owner_write);
        EXPECT_FALSE(fake->exists(remote("/home/test/.env.save.filepart")));
    }

    TEST_F(UploadCheckTests, ANewFileWhoseModeCannotBeSetIsStillSaved)
    {
        using std::filesystem::perms;
        const auto fake = makeFake(true);
        fake->failWhen<RemoteIo::SetPermissions>(
            [](RemoteIo::SetPermissions const&)
            {
                return true;
            },
            RemoteIo::RemoteError{.kind = RemoteIo::RemoteErrorKind::Unsupported, .message = "no SITE CHMOD"}
        );
        UploadOperation operation{fake, contentUploadOf("new.txt", "new\n")};

        const auto result = runToEnd(operation);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(fake->contentOf(remote("/home/test/new.txt")), "new\n");
    }

    TEST_F(UploadCheckTests, ContentKeepsTheOwnerAndGroupOfTheFileItReplaces)
    {
        const auto fake = makeFake(true);
        fake->addFile(remote("/home/test/config.yml"), "old");
        fake->setOwner(remote("/home/test/config.yml"), 0u, 50u);
        UploadOperation operation{fake, contentUploadOf("config.yml", "new")};

        const auto result = runToEnd(operation);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(fake->ownerOf(remote("/home/test/config.yml")), std::pair(0u, 50u));
    }

    TEST_F(UploadCheckTests, ContentWhoseOwnerCannotBeKeptIsStillSavedWhileItsGroupIs)
    {
        const auto fake = makeFake(true);
        fake->addFile(remote("/home/test/config.yml"), "old");
        // Owned by another user, in the user's group: only the owner changes.
        fake->setOwner(remote("/home/test/config.yml"), 0u, 1000u);
        fake->failWhen<RemoteIo::CopyOwner>(
            [](RemoteIo::CopyOwner const&)
            {
                return true;
            },
            RemoteIo::RemoteError{.kind = RemoteIo::RemoteErrorKind::PermissionDenied, .message = "not yours"}
        );
        UploadOperation operation{fake, contentUploadOf("config.yml", "new")};

        const auto result = runToEnd(operation);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(fake->contentOf(remote("/home/test/config.yml")), "new");
    }

    TEST_F(UploadCheckTests, ContentTellsWhatItsPartIsRightBeforeItReplacesTheFile)
    {
        const auto fake = makeFake(true);
        fake->addFile(remote("/home/test/notes.txt"), "old");
        std::vector<RemoteIo::FileInformation> told{};
        auto options = contentUploadOf("notes.txt", "twelve bytes");
        options.onReplacing = [&told, &fake](RemoteIo::FileInformation const& written)
        {
            // The file still has the old content then.
            EXPECT_EQ(fake->contentOf(remote("/home/test/notes.txt")), "old");
            told.push_back(written);
        };
        UploadOperation operation{fake, std::move(options)};

        const auto result = runToEnd(operation);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        ASSERT_EQ(told.size(), 1u);
        EXPECT_EQ(told.front().size, 12u);
        EXPECT_EQ(fake->contentOf(remote("/home/test/notes.txt")), "twelve bytes");
    }

    TEST_F(UploadCheckTests, ContentNeverTouchesAPartAFileUploadKeptForContinue)
    {
        const auto fake = makeFake(true);
        fake->addFile(remote("/home/test/notes.txt"), "old");
        fake->addFile(remote("/home/test/notes.txt.filepart"), "kept half");
        UploadOperation operation{fake, contentUploadOf("notes.txt", "new")};

        const auto result = runToEnd(operation);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(fake->contentOf(remote("/home/test/notes.txt.filepart")), "kept half");
        EXPECT_EQ(fake->contentOf(remote("/home/test/notes.txt")), "new");
    }

    TEST_F(UploadCheckTests, ContentToAFileWhoseGroupCannotBeKeptIsNotSaved)
    {
        // config.php is tim:www-data 0640, tim is not in www-data: the part would hand it to tim's own group.
        const auto fake = makeFake(true);
        fake->addFile(remote("/home/test/config.php"), "old");
        fake->setOwner(remote("/home/test/config.php"), 1000u, 33u);
        fake->failWhen<RemoteIo::CopyOwner>(
            [](RemoteIo::CopyOwner const&)
            {
                return true;
            },
            RemoteIo::RemoteError{.kind = RemoteIo::RemoteErrorKind::PermissionDenied, .message = "not in the group"}
        );
        UploadOperation operation{fake, contentUploadOf("config.php", "new")};

        const auto result = runToEnd(operation);

        ASSERT_FALSE(result.has_value());
        // It failed right after the open, the finish never came.
        EXPECT_EQ(fake->started<RemoteIo::SetPermissions>(), 0u);
        EXPECT_EQ(result.error().type, Operation::ErrorType::CannotSetFilePermissions);
        EXPECT_EQ(fake->contentOf(remote("/home/test/config.php")), "old");
        EXPECT_FALSE(fake->exists(remote("/home/test/config.php.save.filepart")));
    }

    TEST_F(UploadCheckTests, ContentToAFileWhoseGroupAServerCannotSetDiffersIsNotSaved)
    {
        // As over FTP: no command for owners, the part has the user's group.
        const auto fake = makeFake(true);
        fake->addFile(remote("/home/test/config.php"), "old");
        fake->setOwner(remote("/home/test/config.php"), 1000u, 33u);
        fake->failWhen<RemoteIo::CopyOwner>(
            [](RemoteIo::CopyOwner const&)
            {
                return true;
            },
            RemoteIo::RemoteError{.kind = RemoteIo::RemoteErrorKind::Unsupported, .message = "no command"}
        );
        UploadOperation operation{fake, contentUploadOf("config.php", "new")};

        const auto result = runToEnd(operation);

        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error().type, Operation::ErrorType::CannotSetFilePermissions);
        EXPECT_EQ(fake->contentOf(remote("/home/test/config.php")), "old");
        EXPECT_FALSE(fake->exists(remote("/home/test/config.php.save.filepart")));
    }

    TEST_F(UploadCheckTests, AFileWithoutAToldModeIsSavedWhereTheServerCannotSetModes)
    {
        // FileZilla Server or IIS: no Unix modes in the listing, no SITE CHMOD.
        using std::filesystem::perms;
        const auto fake = std::make_shared<RemoteIo::Test::FakeRemoteFileSystem>(
            strand_.get(),
            RemoteIo::Test::FakeRemoteFileSystem::Options{
                .capabilities = {.probeEntries = true},
                .createdMode = perms::unknown,
            }
        );
        fake->addFile(remote("/home/test/notes.txt"), "old");
        fake->setMode(remote("/home/test/notes.txt"), perms::unknown);
        fake->failWhen<RemoteIo::SetPermissions>(
            [](RemoteIo::SetPermissions const&)
            {
                return true;
            },
            RemoteIo::RemoteError{.kind = RemoteIo::RemoteErrorKind::Unsupported, .message = "no SITE CHMOD"}
        );
        UploadOperation operation{fake, contentUploadOf("notes.txt", "new")};

        const auto result = runToEnd(operation);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(fake->contentOf(remote("/home/test/notes.txt")), "new");
    }

    TEST_F(UploadCheckTests, TheOwnerIsCopiedBeforeTheModeIsSet)
    {
        // A chown clears setuid and setgid, the mode set after it keeps them.
        const auto fake = makeFake(true);
        fake->addFile(remote("/home/test/tool"), "old");
        std::vector<std::string> order{};
        fake->failWhen<RemoteIo::CopyOwner>(
            [&order](RemoteIo::CopyOwner const&)
            {
                order.emplace_back("owner");
                return false;
            },
            {}
        );
        fake->failWhen<RemoteIo::SetPermissions>(
            [&order](RemoteIo::SetPermissions const&)
            {
                order.emplace_back("mode");
                return false;
            },
            {}
        );
        UploadOperation operation{fake, contentUploadOf("tool", "new")};

        const auto result = runToEnd(operation);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(order, (std::vector<std::string>{"owner", "mode"}));
    }

    TEST_F(UploadCheckTests, ANameTooLongForItsPartIsRefusedBeforeAnythingIsWritten)
    {
        const auto fake = makeFake(true);
        UploadOperation operation{fake, contentUploadOf(std::string(250u, 'n'), "new")};

        const auto result = runToEnd(operation);

        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error().type, Operation::ErrorType::InvalidPath);
        EXPECT_EQ(fake->started<RemoteIo::OpenFile>(), 0u);
    }
}
