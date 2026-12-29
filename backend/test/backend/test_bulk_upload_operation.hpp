#pragma once

#include <backend/sftp/bulk_upload_operation.hpp>
#include <backend/sftp/local_scan_operation.hpp>
#include "real_server_tests.hpp"

#include <nui/utility/scope_exit.hpp>
#include <utility/temporary_directory.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

extern std::filesystem::path temporaryRoot;

namespace Test
{
    class BulkUploadOperationTests : public RealServerTests
    {
      public:
        void SetUp() override
        {
            RealServerTests::SetUp();

            writeFile(uploadSrc_.path() / "file1.txt", "Bulk upload file one");
            writeFile(uploadSrc_.path() / "file2.txt", "Bulk upload file two");
        }

      protected:
        static void writeFile(std::filesystem::path const& path, std::string_view contents)
        {
            std::ofstream stream{path, std::ios::binary};
            stream << contents;
        }

        struct ScanBundle
        {
            std::vector<SharedData::DirectoryEntry> entries;
            std::uint64_t totalBytes;
        };

        ScanBundle runLocalScan(std::filesystem::path const& localPath, bool recursive = true)
        {
            LocalScanOperation scan{{.localPath = toLocal(localPath), .recursive = recursive}};
            for (int iteration = 0; iteration < 500; ++iteration)
            {
                auto workResult = scan.work();
                EXPECT_TRUE(workResult.has_value()) << "LocalScanOperation::work() failed during test setup";
                if (!workResult.has_value())
                    break;
                if (workResult.value() == LocalScanOperation::WorkStatus::Complete)
                    break;
            }
            const auto bytes = scan.totalBytes();
            return ScanBundle{.entries = scan.ejectEntries(), .totalBytes = bytes};
        }

        static BulkUploadOperation::WorkStatus
        runBulkToCompletion(BulkUploadOperation& operation, int maxIterations = 2000)
        {
            BulkUploadOperation::WorkStatus last{};
            for (int iteration = 0; iteration < maxIterations; ++iteration)
            {
                auto workResult = operation.work();
                EXPECT_TRUE(workResult.has_value()) << "work() failed unexpectedly";
                if (!workResult.has_value())
                    return last;
                last = workResult.value();
                if (last == BulkUploadOperation::WorkStatus::Complete)
                    return last;
            }
            return last;
        }

        static bool remoteHasEntry(
            SecureShell::SftpSession& sftp,
            std::filesystem::path const& remoteDir,
            std::string const& filename
        )
        {
            auto fut = sftp.listDirectory(remote(remoteDir.generic_string()));
            if (fut.wait_for(5s) != std::future_status::ready)
                return false;
            auto result = fut.get();
            if (!result.has_value())
                return false;
            return std::any_of(
                result.value().begin(),
                result.value().end(),
                [&](auto const& entry)
                {
                    return entry.name == filename;
                }
            );
        }

      protected:
        Utility::TemporaryDirectory uploadSrc_{temporaryRoot, true};
    };

    TEST_F(BulkUploadOperationTests, CanCreateBulkUploadOperation)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        auto [_, sftp] = createSftpSession(serverStartResult->port);
        BulkUploadOperation operation{sftp, {}};
    }

    TEST_F(BulkUploadOperationTests, BulkUploadOperationTypeIsBulkUpload)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        auto [_, sftp] = createSftpSession(serverStartResult->port);
        BulkUploadOperation operation{sftp, {}};
        EXPECT_EQ(operation.type(), SharedData::OperationType::BulkUpload);
    }

    TEST_F(BulkUploadOperationTests, BulkUploadOperationIsNotBarrier)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        auto [_, sftp] = createSftpSession(serverStartResult->port);
        BulkUploadOperation operation{sftp, {}};
        EXPECT_FALSE(operation.isBarrier());
    }

    TEST_F(BulkUploadOperationTests, EmptyScanResultFails)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        BulkUploadOperation operation{
            sftp, {.remotePath = remote("/home/test/empty_bulk"), .localPath = toLocal(uploadSrc_.path())}
        };
        // A scanned tree always holds its root, an empty one means the scan never delivered.
        operation.setScanResult({}, 0);

        auto workResult = operation.work();
        ASSERT_FALSE(workResult.has_value());
        EXPECT_EQ(workResult.error().type, SharedData::OperationErrorType::ScanIncomplete);
    }

    TEST_F(BulkUploadOperationTests, StartWithoutEntriesFails)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        BulkUploadOperation operation{sftp, {}};
        auto workResult = operation.work();
        ASSERT_FALSE(workResult.has_value());
        EXPECT_EQ(workResult.error().type, SharedData::OperationErrorType::ImplementationError);
    }

    TEST_F(BulkUploadOperationTests, FirstEntryMustBeDirectory)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        BulkUploadOperation operation{
            sftp, {.remotePath = remote("/home/test/bad_bulk"), .localPath = toLocal(uploadSrc_.path())}
        };

        std::vector<SharedData::DirectoryEntry> entries;
        entries.push_back(
            SharedData::DirectoryEntry{
                .name = "file1.txt",
                .type = SharedData::FileType::Regular,
            }
        );
        operation.setScanResult(std::move(entries), 0);

        auto workResult = operation.work();
        ASSERT_FALSE(workResult.has_value());
        EXPECT_EQ(workResult.error().type, BulkUploadOperation::ErrorType::ImplementationError);
    }

    TEST_F(BulkUploadOperationTests, UploadsFlatDirectory)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        auto scan = runLocalScan(uploadSrc_.path());
        ASSERT_FALSE(scan.entries.empty());

        const auto remoteRoot = std::filesystem::path{"/home/test/bulk_uploaded"};

        BulkUploadOperation operation{
            sftp, {.remotePath = remote(remoteRoot.generic_string()), .localPath = toLocal(uploadSrc_.path())}
        };
        operation.setScanResult(std::move(scan.entries), scan.totalBytes);

        ASSERT_EQ(runBulkToCompletion(operation), BulkUploadOperation::WorkStatus::Complete);

        EXPECT_TRUE(remoteHasEntry(*sftp, remoteRoot, "file1.txt"));
        EXPECT_TRUE(remoteHasEntry(*sftp, remoteRoot, "file2.txt"));
        EXPECT_TRUE(operation.getFailed().empty());
    }

    TEST_F(BulkUploadOperationTests, CreatesNestedRemoteDirectories)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        const auto remoteRoot = std::filesystem::path{"/home/test/nested_bulk"};

        std::vector<SharedData::DirectoryEntry> entries;
        entries.push_back(
            SharedData::DirectoryEntry{
                .type = SharedData::FileType::Directory,
            }
        );
        entries.push_back(
            SharedData::DirectoryEntry{
                .name = "subdir",
                .type = SharedData::FileType::Directory,
                .parent = 0,
            }
        );
        entries.push_back(
            SharedData::DirectoryEntry{
                .name = "file1.txt",
                .type = SharedData::FileType::Regular,
                .size = std::string{"Bulk upload file one"}.size(),
                .parent = 1,
            }
        );

        // Required local file at <localPath>/subdir/file1.txt
        std::filesystem::create_directory(uploadSrc_.path() / "subdir");
        writeFile(uploadSrc_.path() / "subdir" / "file1.txt", "Bulk upload file one");

        BulkUploadOperation operation{
            sftp, {.remotePath = remote(remoteRoot.generic_string()), .localPath = toLocal(uploadSrc_.path())}
        };
        operation.setScanResult(std::move(entries), std::string{"Bulk upload file one"}.size());

        ASSERT_EQ(runBulkToCompletion(operation), BulkUploadOperation::WorkStatus::Complete);

        EXPECT_TRUE(remoteHasEntry(*sftp, remoteRoot, "subdir"));
        EXPECT_TRUE(remoteHasEntry(*sftp, remoteRoot / "subdir", "file1.txt"));
    }

    TEST_F(BulkUploadOperationTests, FailingLocalFileIsCollectedAndRestContinue)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        const auto remoteRoot = std::filesystem::path{"/home/test/partial_bulk"};

        std::vector<SharedData::DirectoryEntry> entries;
        entries.push_back(
            SharedData::DirectoryEntry{
                .type = SharedData::FileType::Directory,
            }
        );
        entries.push_back(
            SharedData::DirectoryEntry{
                .name = "does_not_exist_locally.txt",
                .type = SharedData::FileType::Regular,
                .size = 10,
                .parent = 0,
            }
        );
        entries.push_back(
            SharedData::DirectoryEntry{
                .name = "file1.txt",
                .type = SharedData::FileType::Regular,
                .size = std::string{"Bulk upload file one"}.size(),
                .parent = 0,
            }
        );

        BulkUploadOperation operation{
            sftp,
            {.remotePath = remote(remoteRoot.generic_string()),
                .localPath = toLocal(uploadSrc_.path()),
                .failFast = false}
        };
        operation.setScanResult(std::move(entries), 0);

        ASSERT_EQ(runBulkToCompletion(operation), BulkUploadOperation::WorkStatus::Complete);

        EXPECT_TRUE(remoteHasEntry(*sftp, remoteRoot, "file1.txt"));
        EXPECT_FALSE(remoteHasEntry(*sftp, remoteRoot, "does_not_exist_locally.txt"));

        const auto failed = operation.getFailed();
        ASSERT_EQ(failed.size(), 1u);
        EXPECT_TRUE(failed.front().first.ends_with("/does_not_exist_locally.txt")) << failed.front().first;
    }

    TEST_F(BulkUploadOperationTests, FailFastAbortsWholeOperationOnRecoverableError)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        const auto remoteRoot = std::filesystem::path{"/home/test/failfast_bulk"};

        std::vector<SharedData::DirectoryEntry> entries;
        entries.push_back(
            SharedData::DirectoryEntry{
                .type = SharedData::FileType::Directory,
            }
        );
        entries.push_back(
            SharedData::DirectoryEntry{
                .name = "does_not_exist_locally.txt",
                .type = SharedData::FileType::Regular,
                .size = 10,
                .parent = 0,
            }
        );
        entries.push_back(
            SharedData::DirectoryEntry{
                .name = "file1.txt",
                .type = SharedData::FileType::Regular,
                .size = std::string{"Bulk upload file one"}.size(),
                .parent = 0,
            }
        );

        BulkUploadOperation operation{
            sftp,
            {.remotePath = remote(remoteRoot.generic_string()),
                .localPath = toLocal(uploadSrc_.path()),
                .failFast = true}
        };
        operation.setScanResult(std::move(entries), 0);

        std::expected<BulkUploadOperation::WorkStatus, BulkUploadOperation::Error> workResult{
            BulkUploadOperation::WorkStatus::MoreWork
        };
        for (int iteration = 0; iteration < 500; ++iteration)
        {
            workResult = operation.work();
            if (!workResult.has_value())
                break;
            if (workResult.value() == BulkUploadOperation::WorkStatus::Complete)
                break;
        }

        ASSERT_FALSE(workResult.has_value()) << "failFast must propagate the error out of work()";
        EXPECT_FALSE(remoteHasEntry(*sftp, remoteRoot, "file1.txt"));
    }

    TEST_F(BulkUploadOperationTests, UnsupportedEntryTypesAreListedAndTheRestIsTransferred)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        const auto remoteRoot = std::filesystem::path{"/home/test/skip_unsupported_bulk"};

        std::vector<SharedData::DirectoryEntry> entries;
        entries.push_back(
            SharedData::DirectoryEntry{
                .type = SharedData::FileType::Directory,
            }
        );
        entries.push_back(
            SharedData::DirectoryEntry{
                .name = "weird",
                .type = SharedData::FileType::Fifo,
                .parent = 0,
            }
        );
        entries.push_back(
            SharedData::DirectoryEntry{
                .name = "file1.txt",
                .type = SharedData::FileType::Regular,
                .size = std::string{"Bulk upload file one"}.size(),
                .parent = 0,
            }
        );

        BulkUploadOperation operation{
            sftp, {.remotePath = remote(remoteRoot.generic_string()), .localPath = toLocal(uploadSrc_.path())}
        };
        operation.setScanResult(std::move(entries), 0);

        ASSERT_EQ(runBulkToCompletion(operation), BulkUploadOperation::WorkStatus::Complete);
        EXPECT_TRUE(remoteHasEntry(*sftp, remoteRoot, "file1.txt"));
        EXPECT_FALSE(remoteHasEntry(*sftp, remoteRoot, "weird"));
        EXPECT_EQ(operation.entryCount().arrived, 1u);
        EXPECT_EQ(operation.entryCount().total, 2u);
        ASSERT_EQ(operation.getFailed().size(), 1u);
        EXPECT_EQ(operation.getFailed().front().second.type, Operation::ErrorType::OperationNotPossibleOnFileType);
    }

    TEST_F(BulkUploadOperationTests, SymlinkEntriesAreUploadedAsRemoteSymlinks)
    {
        // Build a local symlink and confirm bulk upload recreates it as a remote symlink
        // rather than uploading the target's bytes.
        const auto targetFile = uploadSrc_.path() / "sym_target.txt";
        writeFile(targetFile, "irrelevant payload");
        const auto linkPath = uploadSrc_.path() / "the_link";
        std::error_code ec;
        std::filesystem::remove(linkPath, ec);
        std::filesystem::create_symlink(targetFile, linkPath);

        CREATE_SERVER_AND_JOINER(sftpServer);
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        const auto remoteRoot = std::filesystem::path{"/home/test/symlink_bulk"};

        std::vector<SharedData::DirectoryEntry> entries;
        entries.push_back(
            SharedData::DirectoryEntry{
                .type = SharedData::FileType::Directory,
            }
        );
        entries.push_back(
            SharedData::DirectoryEntry{
                .name = "the_link",
                .type = SharedData::FileType::Symlink,
                .linkTarget = targetFile.generic_string(),
                .parent = 0,
            }
        );

        BulkUploadOperation operation{
            sftp, {.remotePath = remote(remoteRoot.generic_string()), .localPath = toLocal(uploadSrc_.path())}
        };
        operation.setScanResult(std::move(entries), 0);

        ASSERT_EQ(runBulkToCompletion(operation), BulkUploadOperation::WorkStatus::Complete);

        auto lstatFut = sftp->lstat(remote((remoteRoot / "the_link").generic_string()));
        ASSERT_EQ(lstatFut.wait_for(5s), std::future_status::ready);
        auto entry = lstatFut.get();
        ASSERT_TRUE(entry.has_value());
        EXPECT_TRUE(entry->isSymlink());
    }

    TEST_F(BulkUploadOperationTests, ProgressCallbackInvokedDuringBulkUpload)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        auto scan = runLocalScan(uploadSrc_.path());

        int callbackInvocations = 0;
        BulkUploadOperation operation{
            sftp,
            {
                .overallProgressCallback =
                    [&callbackInvocations](SharedData::BulkProgress const&)
                {
                    ++callbackInvocations;
                },
                .remotePath = remote("/home/test/progress_bulk"),
                .localPath = toLocal(uploadSrc_.path()),
            }
        };
        operation.setScanResult(std::move(scan.entries), scan.totalBytes);

        ASSERT_EQ(runBulkToCompletion(operation), BulkUploadOperation::WorkStatus::Complete);
        EXPECT_GT(callbackInvocations, 0);
    }

    TEST_F(BulkUploadOperationTests, WorkOnCompletedOperationReturnsError)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        auto scan = runLocalScan(uploadSrc_.path());

        BulkUploadOperation operation{
            sftp, {.remotePath = remote("/home/test/completed_bulk"), .localPath = toLocal(uploadSrc_.path())}
        };
        operation.setScanResult(std::move(scan.entries), scan.totalBytes);

        ASSERT_EQ(runBulkToCompletion(operation), BulkUploadOperation::WorkStatus::Complete);

        auto secondCallResult = operation.work();
        ASSERT_FALSE(secondCallResult.has_value());
        EXPECT_EQ(secondCallResult.error().type, BulkUploadOperation::ErrorType::CannotWorkCompletedOperation);
    }

    TEST_F(BulkUploadOperationTests, WorkOnFailedOperationReturnsError)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        BulkUploadOperation operation{
            sftp, {.remotePath = remote("/home/test/failed_bulk"), .localPath = toLocal(uploadSrc_.path())}
        };

        std::vector<SharedData::DirectoryEntry> entries;
        entries.push_back(
            SharedData::DirectoryEntry{
                .name = "file1.txt",
                .type = SharedData::FileType::Regular,
            }
        );
        operation.setScanResult(std::move(entries), 0);

        auto firstResult = operation.work();
        ASSERT_FALSE(firstResult.has_value());

        auto secondResult = operation.work();
        ASSERT_FALSE(secondResult.has_value());
        EXPECT_EQ(secondResult.error().type, BulkUploadOperation::ErrorType::CannotWorkFailedOperation);
    }

    TEST_F(BulkUploadOperationTests, CancelledOperationCannotBeWorkedFurther)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        auto scan = runLocalScan(uploadSrc_.path());

        BulkUploadOperation operation{
            sftp, {.remotePath = remote("/home/test/cancel_bulk"), .localPath = toLocal(uploadSrc_.path())}
        };
        operation.setScanResult(std::move(scan.entries), scan.totalBytes);

        auto firstWork = operation.work();
        ASSERT_TRUE(firstWork.has_value());

        ASSERT_TRUE(operation.cancel(true).has_value());

        auto afterCancel = operation.work();
        ASSERT_FALSE(afterCancel.has_value());
        EXPECT_EQ(afterCancel.error().type, BulkUploadOperation::ErrorType::CannotWorkCanceledOperation);
    }

    TEST_F(BulkUploadOperationTests, ConcurrentPrescannedUploadsAllFiles)
    {
        // Six small files with three slots: everything must arrive and the bulk must drain.
        CREATE_SERVER_AND_JOINER(sftpServer);
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        // Above the big-file cutoff so each upload takes the async path and spans several work
        // steps, otherwise a file starts and finishes within one step and never shows up as in
        // flight.
        constexpr std::size_t fileSize = 256u * 1024u;
        std::vector<BulkUploadOperation::PrescannedFile> files;
        for (int index = 0; index < 6; ++index)
        {
            const auto name = fmt::format("concurrent_{}.txt", index);
            const std::string content(fileSize, static_cast<char>('a' + index));
            writeFile(uploadSrc_.path() / name, content);
            files.push_back({
                .source = toLocal(uploadSrc_.path() / name),
                .destination = remote("/home/test/" + name),
                .sizeBytes = content.size(),
            });
        }

        std::size_t maxInFlight = 0;
        BulkUploadOperation operation{
            sftp,
            {
                .overallProgressCallback =
                    [&maxInFlight](SharedData::BulkProgress const& update)
                {
                    maxInFlight = std::max(maxInFlight, update.inFlight.size());
                },
                .remotePath = remote("/home/test"),
                .localPath = toLocal(uploadSrc_.path()),
                .concurrency = 3,
                .progressEmitInterval = std::chrono::milliseconds{0},
            }
        };
        operation.setPrescannedFileList(std::move(files));

        ASSERT_EQ(runBulkToCompletion(operation), BulkUploadOperation::WorkStatus::Complete);

        for (int index = 0; index < 6; ++index)
            EXPECT_TRUE(remoteHasEntry(*sftp, "/home/test", fmt::format("concurrent_{}.txt", index)));
        EXPECT_TRUE(operation.getFailed().empty());
        EXPECT_EQ(operation.completedCount(), 6u);
        EXPECT_EQ(operation.inFlightCount(), 0u);
        EXPECT_EQ(maxInFlight, 3u);
    }

    TEST_F(BulkUploadOperationTests, AResumedBulkCountsWhatAnEarlierConnectionFinished)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        writeFile(uploadSrc_.path() / "rest.txt", "rest");
        std::vector<SharedData::BulkProgress> updates;
        BulkUploadOperation operation{
            sftp,
            {
                .overallProgressCallback =
                    [&updates](SharedData::BulkProgress const& update)
                {
                    updates.push_back(update);
                },
                .remotePath = remote("/home/test"),
                .localPath = toLocal(uploadSrc_.path()),
                .progressEmitInterval = std::chrono::milliseconds{0},
            }
        };
        operation.setPrescannedFileList({{
            .source = toLocal(uploadSrc_.path() / "rest.txt"),
            .destination = remote("/home/test/rest.txt"),
            .sizeBytes = 4,
        }});
        operation.countEarlierProgress(
            {.entries = 2, .bytes = 10, .arrived = 1, .leftOut = {{"pipe", {}}, {"link", {}}}}
        );

        ASSERT_EQ(runBulkToCompletion(operation), BulkUploadOperation::WorkStatus::Complete);
        ASSERT_FALSE(updates.empty());
        EXPECT_EQ(updates.front().fileCount, 3u);
        EXPECT_EQ(updates.front().fileCurrentIndex, 2u);
        EXPECT_EQ(updates.front().bytesCurrent, 10u);
        EXPECT_EQ(updates.front().bytesTotal, 14u);
        EXPECT_EQ(updates.back().fileCurrentIndex, 3u);
        EXPECT_EQ(updates.back().bytesCurrent, 14u);
        const auto finished = operation.finishedProgress();
        EXPECT_EQ(finished.entries, 3u);
        EXPECT_EQ(finished.bytes, 14u);
        EXPECT_EQ(finished.arrived, 2u);
        EXPECT_EQ(operation.entryCount().arrived, 2u);
        // The pipe is one of the earlier entries, the link was never one.
        EXPECT_EQ(operation.entryCount().total, 4u);
    }

    TEST_F(BulkUploadOperationTests, DirectoriesAreCreatedBeforeTheirFilesWithConcurrency)
    {
        // Two-level local tree scanned for real, uploaded with more files than slots.
        CREATE_SERVER_AND_JOINER(sftpServer);
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        const auto nested = uploadSrc_.path() / "nested";
        const auto deeper = nested / "deeper";
        std::filesystem::create_directories(deeper);
        writeFile(nested / "n1.txt", "nested one");
        writeFile(nested / "n2.txt", "nested two");
        writeFile(deeper / "d1.txt", "deeper one");
        writeFile(deeper / "d2.txt", "deeper two");

        auto scan = runLocalScan(uploadSrc_.path());
        ASSERT_FALSE(scan.entries.empty());

        const std::filesystem::path remoteRoot = "/home/test/tree_concurrent";
        BulkUploadOperation operation{
            sftp,
            {.remotePath = remote(remoteRoot.generic_string()),
                .localPath = toLocal(uploadSrc_.path()),
                .concurrency = 3}
        };
        operation.setScanResult(std::move(scan.entries), scan.totalBytes);

        ASSERT_EQ(runBulkToCompletion(operation), BulkUploadOperation::WorkStatus::Complete);

        EXPECT_TRUE(remoteHasEntry(*sftp, remoteRoot, "file1.txt"));
        EXPECT_TRUE(remoteHasEntry(*sftp, remoteRoot, "file2.txt"));
        EXPECT_TRUE(remoteHasEntry(*sftp, remoteRoot, "nested"));
        EXPECT_TRUE(remoteHasEntry(*sftp, remoteRoot / "nested", "n1.txt"));
        EXPECT_TRUE(remoteHasEntry(*sftp, remoteRoot / "nested", "n2.txt"));
        EXPECT_TRUE(remoteHasEntry(*sftp, remoteRoot / "nested" / "deeper", "d1.txt"));
        EXPECT_TRUE(remoteHasEntry(*sftp, remoteRoot / "nested" / "deeper", "d2.txt"));
        EXPECT_TRUE(operation.getFailed().empty());
    }

    TEST_F(BulkUploadOperationTests, FailingEntryIsCollectedAndRestContinueWithConcurrency)
    {
        // A local source that does not exist fails its child; the sibling in flight must
        // still complete and the failure must be recorded.
        CREATE_SERVER_AND_JOINER(sftpServer);
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        std::vector<BulkUploadOperation::PrescannedFile> files;
        files.push_back({
            .source = toLocal(uploadSrc_.path() / "missing.txt"),
            .destination = remote("/home/test/missing_concurrent.txt"),
            .sizeBytes = 10,
        });
        files.push_back({
            .source = toLocal(uploadSrc_.path() / "file1.txt"),
            .destination = remote("/home/test/present_concurrent.txt"),
            .sizeBytes = std::string{"Bulk upload file one"}.size(),
        });

        BulkUploadOperation operation{
            sftp,
            {.remotePath = remote("/home/test"),
                .localPath = toLocal(uploadSrc_.path()),
                .failFast = false,
                .concurrency = 2}
        };
        operation.setPrescannedFileList(std::move(files));

        ASSERT_EQ(runBulkToCompletion(operation), BulkUploadOperation::WorkStatus::Complete);

        EXPECT_TRUE(remoteHasEntry(*sftp, "/home/test", "present_concurrent.txt"));
        const auto failed = operation.getFailed();
        ASSERT_EQ(failed.size(), 1u);
        EXPECT_TRUE(failed.front().first.ends_with("/missing.txt")) << failed.front().first;
    }
}
