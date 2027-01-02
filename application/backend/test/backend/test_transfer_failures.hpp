#pragma once

#include <backend/sftp/archive_upload_operation.hpp>
#include <backend/sftp/download_operation.hpp>
#include <backend/sftp/rename_operation.hpp>
#include <backend/sftp/upload_operation.hpp>
#include <utility/permissions.hpp>
#include "operation_runs.hpp"
#include "real_server_tests.hpp"

#include <expected>
#include <fstream>
#include <string>

extern std::filesystem::path temporaryRoot;

namespace Test
{
    class TransferFailureTests : public RealServerTests
    {
      public:
        static std::string alphabet(std::size_t length)
        {
            std::string result;
            result.reserve(length);
            for (std::size_t index = 0; index < length; ++index)
                result.push_back(static_cast<char>('a' + (index % 26)));
            return result;
        }

        static std::string readLocalFile(std::filesystem::path const& path)
        {
            std::ifstream file{path, std::ios::binary};
            return std::string{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
        }

        static void writeLocalFile(std::filesystem::path const& path, std::string const& content)
        {
            std::ofstream file{path, std::ios::binary};
            file << content;
        }

        static std::string readRemoteFile(SecureShell::SftpSession& sftp, std::filesystem::path const& path)
        {
            auto openFuture = sftp.openFile(remote(path.generic_string()), SecureShell::SftpSession::OpenType::Read, std::filesystem::perms::unknown);
            if (openFuture.wait_for(5s) != std::future_status::ready)
                return "<open timed out>";
            auto openResult = openFuture.get();
            if (!openResult.has_value())
                return "<missing>";
            auto file = openResult->lock();
            std::string data;
            auto readFuture = file->readAll(
                [&data](std::string_view chunk)
                {
                    data.append(chunk);
                    return true;
                }
            );
            if (readFuture.wait_for(10s) != std::future_status::ready || !readFuture.get().has_value())
                return "<read failed>";
            return data;
        }

      protected:
        Utility::TemporaryDirectory localDirectory_{temporaryRoot, true};
    };

    TEST_F(TransferFailureTests, RenameThatTimedOutRunsAfterTheOperationIsGone)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        std::promise<void> release{};
        auto blocked = sftp->performPromise(
            [released = release.get_future().share()]()
            {
                released.wait();
            }
        );
        {
            RenameOperation operation{
                sftp,
                {
                    .sourcePath = remote("/home/test/file1.txt"),
                    .destinationPath = remote("/home/test/moved.txt"),
                    .futureTimeout = std::chrono::seconds{1},
                }
            };
            const auto result = operation.work();
            ASSERT_FALSE(result.has_value());
            EXPECT_EQ(result.error().type, Operation::ErrorType::FutureTimeout);
        }
        release.set_value();
        blocked.wait();
        EXPECT_EQ(readRemoteFile(*sftp, "/home/test/moved.txt"), "Fake file content");
    }

#ifndef _WIN32
    TEST_F(TransferFailureTests, DownloadGetsItsPermissionsAndTimeBeforeItIsMovedIntoPlace)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        ASSERT_TRUE(serverStartResult->command(
            "createFile", {{"path", "/home/test/private.txt"}, {"content", "private"}, {"mode", 0640}}
        ));
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        struct Case
        {
            bool inheritPermissions;
            std::optional<std::filesystem::perms> filePermissions;
            std::filesystem::perms expected;
        };
        using std::filesystem::perms;
        const std::vector<Case> cases{
            {false, std::nullopt, Utility::newFilePermissions()},
            {true, std::nullopt, (perms::owner_read | perms::owner_write | perms::group_read) & ~Utility::processUmask()},
            {false, perms::owner_read | perms::owner_write, perms::owner_read | perms::owner_write},
        };
        for (std::size_t index = 0; index < cases.size(); ++index)
        {
            auto const& testCase = cases[index];
            const auto localPath = localDirectory_.path() / fmt::format("private_{}.txt", index);
            SharedData::DirectoryEntry entry{};
            entry.name = "private.txt";
            entry.type = SharedData::FileType::Regular;
            entry.size = 7u;
            entry.mtime = 1700000000u;

            DownloadOperation operation{
                sftp,
                {
                    .remotePath = remote("/home/test/private.txt"),
                    .localPath = toLocal(localPath),
                    .inheritPermissions = testCase.inheritPermissions,
                    .filePermissions = testCase.filePermissions,
                    .entry = entry,
                    .markAsDownloaded = false,
                }
            };

            const auto result = runToEnd(operation);
            ASSERT_TRUE(result.has_value()) << result.error().toString();
            EXPECT_EQ(readLocalFile(localPath), "private");
            EXPECT_EQ(std::filesystem::status(localPath).permissions(), testCase.expected) << "case " << index;
            const auto modified = std::chrono::file_clock::to_sys(std::filesystem::last_write_time(localPath));
            EXPECT_EQ(std::chrono::duration_cast<std::chrono::seconds>(modified.time_since_epoch()).count(), 1700000000);
        }
    }

    TEST_F(TransferFailureTests, DownloadTempFileIsOnlyReadableByItsOwner)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        const auto localPath = localDirectory_.path() / "large.txt";
        DownloadOperation operation{
            sftp,
            {
                .remotePath = remote("/home/test/large.txt"),
                .localPath = toLocal(localPath),
            }
        };
        ASSERT_TRUE(operation.prepare().has_value());
        EXPECT_EQ(
            std::filesystem::status(localPath.generic_string() + ".filepart").permissions(),
            std::filesystem::perms::owner_read | std::filesystem::perms::owner_write
        );
    }
#endif

    TEST_F(TransferFailureTests, AsyncDownloadReadFailureKeepsExistingFile)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        ASSERT_TRUE(serverStartResult->command("failReadsAfter", {{"bytes", 20000}}));
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        const auto localPath = localDirectory_.path() / "large.txt";
        writeLocalFile(localPath, "original content");

        DownloadOperation operation{
            sftp,
            {
                .remotePath = remote("/home/test/large.txt"),
                .localPath = toLocal(localPath),
                .mayOverwrite = true,
                .bigFileOptimized = true,
            }
        };

        const auto result = runToEnd(operation);
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(readLocalFile(localPath), "original content");
        EXPECT_FALSE(std::filesystem::exists(localPath.generic_string() + ".filepart"));
    }

    TEST_F(TransferFailureTests, AFailedDownloadKeepsItsPartialFileOnlyWithoutCleanup)
    {
        for (const bool doCleanup : {true, false})
        {
            CREATE_SERVER_AND_JOINER(sftpServer);
            ASSERT_TRUE(serverStartResult->command("failReadsAfter", {{"bytes", 20000}}));
            auto [_, sftp] = createSftpSession(serverStartResult->port);

            const auto localPath = localDirectory_.path() / (doCleanup ? "cleaned.txt" : "kept.txt");
            const auto partial = localPath.generic_string() + ".filepart";
            {
                DownloadOperation operation{
                    sftp,
                    {
                        .remotePath = remote("/home/test/large.txt"),
                        .localPath = toLocal(localPath),
                        .doCleanup = doCleanup,
                        .bigFileOptimized = true,
                    }
                };
                ASSERT_FALSE(runToEnd(operation).has_value()) << doCleanup;
            }
            EXPECT_FALSE(std::filesystem::exists(localPath)) << doCleanup;
            EXPECT_EQ(std::filesystem::exists(partial), !doCleanup) << doCleanup;
        }
    }

    TEST_F(TransferFailureTests, AsyncDownloadConnectionDropKeepsExistingFile)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        ASSERT_TRUE(serverStartResult->command("dropAfterBytes", {{"bytes", 20000}}));
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        const auto localPath = localDirectory_.path() / "large.txt";
        writeLocalFile(localPath, "original content");

        DownloadOperation operation{
            sftp,
            {
                .remotePath = remote("/home/test/large.txt"),
                .localPath = toLocal(localPath),
                .mayOverwrite = true,
                .bigFileOptimized = true,
                .futureTimeout = std::chrono::seconds{3},
            }
        };

        const auto result = runToEnd(operation);
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(readLocalFile(localPath), "original content");
    }

    TEST_F(TransferFailureTests, SyncDownloadReadFailureKeepsExistingFile)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        ASSERT_TRUE(serverStartResult->command("failReadsAfter", {{"bytes", 0}}));
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        const auto localPath = localDirectory_.path() / "file1.txt";
        writeLocalFile(localPath, "original content");

        DownloadOperation operation{
            sftp,
            {
                .remotePath = remote("/home/test/file1.txt"),
                .localPath = toLocal(localPath),
                .mayOverwrite = true,
            }
        };

        const auto result = runToEnd(operation);
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(readLocalFile(localPath), "original content");
    }

    TEST_F(TransferFailureTests, DownloadOfFileShorterThanListedKeepsExistingFile)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        for (const bool bigFileOptimized : {false, true})
        {
            const auto localPath = localDirectory_.path() / fmt::format("large_{}.txt", bigFileOptimized);
            writeLocalFile(localPath, "original content");

            SharedData::DirectoryEntry entry{};
            entry.name = "large.txt";
            entry.type = SharedData::FileType::Regular;
            entry.size = 70000u;

            DownloadOperation operation{
                sftp,
                {
                    .remotePath = remote("/home/test/large.txt"),
                    .localPath = toLocal(localPath),
                    .mayOverwrite = true,
                    .bigFileOptimized = bigFileOptimized,
                    .entry = entry,
                }
            };

            const auto result = runToEnd(operation);
            ASSERT_FALSE(result.has_value()) << "bigFileOptimized: " << bigFileOptimized;
            EXPECT_EQ(readLocalFile(localPath), "original content") << "bigFileOptimized: " << bigFileOptimized;
        }
    }

    TEST_F(TransferFailureTests, ReservedDownloadOfFileShorterThanListedKeepsExistingFile)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        for (const bool bigFileOptimized : {false, true})
        {
            const auto localPath = localDirectory_.path() / fmt::format("reserved_{}.txt", bigFileOptimized);
            writeLocalFile(localPath, "original content");

            SharedData::DirectoryEntry entry{};
            entry.name = "large.txt";
            entry.type = SharedData::FileType::Regular;
            entry.size = 70000u;

            DownloadOperation operation{
                sftp,
                {
                    .remotePath = remote("/home/test/large.txt"),
                    .localPath = toLocal(localPath),
                    .mayOverwrite = true,
                    .reserveSpace = true,
                    .bigFileOptimized = bigFileOptimized,
                    .entry = entry,
                }
            };

            const auto result = runToEnd(operation);
            ASSERT_FALSE(result.has_value()) << "bigFileOptimized: " << bigFileOptimized;
            if (!bigFileOptimized)
                EXPECT_EQ(result.error().type, Operation::ErrorType::SizeMismatch) << result.error().toString();
            EXPECT_EQ(readLocalFile(localPath), "original content") << "bigFileOptimized: " << bigFileOptimized;
        }
    }

    TEST_F(TransferFailureTests, ReservedDownloadResumesFromPartialFile)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        for (const bool bigFileOptimized : {false, true})
        {
            const auto localPath = localDirectory_.path() / fmt::format("resumed_{}.txt", bigFileOptimized);
            writeLocalFile(localPath.generic_string() + ".filepart", alphabet(65536).substr(0, 20000));

            DownloadOperation operation{
                sftp,
                {
                    .remotePath = remote("/home/test/large.txt"),
                    .localPath = toLocal(localPath),
                    .reserveSpace = true,
                    .tryContinue = true,
                    .bigFileOptimized = bigFileOptimized,
                }
            };

            const auto result = runToEnd(operation);
            ASSERT_TRUE(result.has_value()) << result.error().toString();
            EXPECT_EQ(readLocalFile(localPath), alphabet(65536)) << "bigFileOptimized: " << bigFileOptimized;
        }
    }

    TEST_F(TransferFailureTests, ReservedCompletePartialFileIsFinalized)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        const auto localPath = localDirectory_.path() / "file1.txt";
        writeLocalFile(localPath.generic_string() + ".filepart", "Fake file content");

        DownloadOperation operation{
            sftp,
            {
                .remotePath = remote("/home/test/file1.txt"),
                .localPath = toLocal(localPath),
                .reserveSpace = true,
                .tryContinue = true,
            }
        };

        const auto result = runToEnd(operation);
        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(readLocalFile(localPath), "Fake file content");
    }

    TEST_F(TransferFailureTests, AsyncDownloadResumesFromPartialFile)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        const auto localPath = localDirectory_.path() / "large.txt";
        writeLocalFile(localPath.generic_string() + ".filepart", alphabet(65536).substr(0, 20000));

        DownloadOperation operation{
            sftp,
            {
                .remotePath = remote("/home/test/large.txt"),
                .localPath = toLocal(localPath),
                .tryContinue = true,
                .bigFileOptimized = true,
            }
        };

        const auto result = runToEnd(operation);
        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(readLocalFile(localPath), alphabet(65536));
    }

    TEST_F(TransferFailureTests, CompletePartialFileIsFinalizedWithoutReading)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        const auto localPath = localDirectory_.path() / "file1.txt";
        writeLocalFile(localPath.generic_string() + ".filepart", "Fake file content");

        DownloadOperation operation{
            sftp,
            {
                .remotePath = remote("/home/test/file1.txt"),
                .localPath = toLocal(localPath),
                .tryContinue = true,
            }
        };

        const auto result = runToEnd(operation);
        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(readLocalFile(localPath), "Fake file content");
    }

    TEST_F(TransferFailureTests, FollowedSymlinkDownloadsTargetContent)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        const auto localPath = localDirectory_.path() / "followed.txt";
        DownloadOperation operation{
            sftp,
            {
                .remotePath = remote("/home/test/link_to_file1.txt"),
                .localPath = toLocal(localPath),
                .symlinkHandling = Persistence::SymlinkHandling::FollowSymlink,
            }
        };

        const auto result = runToEnd(operation);
        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_FALSE(std::filesystem::is_symlink(std::filesystem::symlink_status(localPath)));
        EXPECT_EQ(readLocalFile(localPath), "Fake file content");
    }

    TEST_F(TransferFailureTests, AsyncUploadWriteFailureKeepsExistingRemoteFile)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        ASSERT_TRUE(serverStartResult->command("failWritesAfter", {{"bytes", 20000}}));
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        const auto localPath = localDirectory_.path() / "upload.txt";
        writeLocalFile(localPath, alphabet(65536));

        UploadOperation operation{
            sftp,
            {
                .remotePath = remote("/home/test/file1.txt"),
                .localPath = toLocal(localPath),
                .mayOverwrite = true,
                .bigFileOptimized = true,
            }
        };

        const auto result = runToEnd(operation);
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(readRemoteFile(*sftp, "/home/test/file1.txt"), "Fake file content");
    }

    TEST_F(TransferFailureTests, SyncUploadWriteFailureKeepsExistingRemoteFile)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        ASSERT_TRUE(serverStartResult->command("failWritesAfter", {{"bytes", 0}}));
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        const auto localPath = localDirectory_.path() / "upload.txt";
        writeLocalFile(localPath, "new content");

        UploadOperation operation{
            sftp,
            {
                .remotePath = remote("/home/test/file1.txt"),
                .localPath = toLocal(localPath),
                .mayOverwrite = true,
            }
        };

        const auto result = runToEnd(operation);
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(readRemoteFile(*sftp, "/home/test/file1.txt"), "Fake file content");
    }

    TEST_F(TransferFailureTests, UploadWhoseCloseTheServerRefusesKeepsExistingRemoteFile)
    {
        for (const bool bigFileOptimized : {false, true})
        {
            CREATE_SERVER_AND_JOINER(sftpServer);
            auto [_, sftp] = createSftpSession(serverStartResult->port);
            const auto localPath = localDirectory_.path() / "upload.txt";
            writeLocalFile(localPath, alphabet(65536));
            // The server closes the file but reports that its writes did not all land.
            ASSERT_TRUE(serverStartResult->command("failCloses", nlohmann::json::object()));

            UploadOperation operation{
                sftp,
                {
                    .remotePath = remote("/home/test/file1.txt"),
                    .localPath = toLocal(localPath),
                    .mayOverwrite = true,
                    .bigFileOptimized = bigFileOptimized,
                }
            };

            const auto result = runToEnd(operation);
            ASSERT_FALSE(result.has_value()) << bigFileOptimized;
            EXPECT_EQ(result.error().type, Operation::ErrorType::SftpError) << bigFileOptimized;
            ASSERT_TRUE(serverStartResult->command("failCloses", {{"enabled", false}}));
            EXPECT_EQ(readRemoteFile(*sftp, "/home/test/file1.txt"), "Fake file content") << bigFileOptimized;
            // A later upload would continue it and put the refused bytes in place.
            EXPECT_EQ(readRemoteFile(*sftp, "/home/test/file1.txt.filepart"), "<missing>") << bigFileOptimized;
        }
    }

    TEST_F(TransferFailureTests, DownloadWhoseCloseTheServerRefusesKeepsExistingFile)
    {
        for (const bool bigFileOptimized : {false, true})
        {
            CREATE_SERVER_AND_JOINER(sftpServer);
            auto [_, sftp] = createSftpSession(serverStartResult->port);
            const auto localPath = localDirectory_.path() / "file1.txt";
            writeLocalFile(localPath, "original content");
            ASSERT_TRUE(serverStartResult->command("failCloses", nlohmann::json::object()));

            DownloadOperation operation{
                sftp,
                {
                    .remotePath = remote("/home/test/file1.txt"),
                    .localPath = toLocal(localPath),
                    .mayOverwrite = true,
                    // Kept partial files must not keep the refused one.
                    .doCleanup = false,
                    .bigFileOptimized = bigFileOptimized,
                }
            };

            const auto result = runToEnd(operation);
            ASSERT_FALSE(result.has_value()) << bigFileOptimized;
            EXPECT_EQ(result.error().type, Operation::ErrorType::SftpError) << bigFileOptimized;
            EXPECT_EQ(readLocalFile(localPath), "original content") << bigFileOptimized;
            EXPECT_FALSE(std::filesystem::exists(localPath.generic_string() + ".filepart")) << bigFileOptimized;
        }
    }

    TEST_F(TransferFailureTests, AsyncUploadResumesFromPartialRemoteFile)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        const auto content = alphabet(65536);
        ASSERT_TRUE(serverStartResult->command(
            "createFile", {{"path", "/home/test/resumed.txt.filepart"}, {"content", content.substr(0, 20000)}}
        ));
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        const auto localPath = localDirectory_.path() / "resumed.txt";
        writeLocalFile(localPath, content);

        UploadOperation operation{
            sftp,
            {
                .remotePath = remote("/home/test/resumed.txt"),
                .localPath = toLocal(localPath),
                .tryContinue = true,
                .bigFileOptimized = true,
            }
        };

        const auto result = runToEnd(operation);
        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(readRemoteFile(*sftp, "/home/test/resumed.txt"), content);
    }

#ifndef _WIN32
    TEST_F(TransferFailureTests, DownloadRefusesASymlinkAtTheTempPath)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        const auto outside = localDirectory_.path() / "outside.txt";
        writeLocalFile(outside, "must stay");
        const auto localPath = localDirectory_.path() / "file1.txt";
        std::filesystem::create_symlink(outside, localPath.generic_string() + ".filepart");

        DownloadOperation operation{
            sftp,
            {
                .remotePath = remote("/home/test/file1.txt"),
                .localPath = toLocal(localPath),
            }
        };

        const auto result = runToEnd(operation);
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(readLocalFile(outside), "must stay");
    }
#endif

    TEST_F(TransferFailureTests, UploadOverwriteReplacesWithAndWithoutPosixRename)
    {
        for (const bool posixRename : {false, true})
        {
            CREATE_SERVER_AND_JOINER(sftpServer);
            if (posixRename)
                ASSERT_TRUE(serverStartResult->command("advertise", {{"name", "posix-rename@openssh.com"}}));
            auto [_, sftp] = createSftpSession(serverStartResult->port);

            const auto localPath = localDirectory_.path() / "upload.txt";
            writeLocalFile(localPath, "new content");

            UploadOperation operation{
                sftp,
                {
                    .remotePath = remote("/home/test/file1.txt"),
                    .localPath = toLocal(localPath),
                    .mayOverwrite = true,
                }
            };

            const auto result = runToEnd(operation);
            ASSERT_TRUE(result.has_value()) << result.error().toString();
            EXPECT_EQ(readRemoteFile(*sftp, "/home/test/file1.txt"), "new content");
            auto listing = sftp->listDirectory(remote("/home/test"));
            ASSERT_EQ(listing.wait_for(std::chrono::seconds{5}), std::future_status::ready);
            for (auto const& entry : listing.get().value())
                EXPECT_FALSE(entry.name.ends_with(".filepart.old")) << entry.name;
        }
    }

    TEST_F(TransferFailureTests, FailedUploadRenameKeepsExistingRemoteFile)
    {
        for (const bool posixRename : {false, true})
        {
            CREATE_SERVER_AND_JOINER(sftpServer);
            if (posixRename)
                ASSERT_TRUE(serverStartResult->command("advertise", {{"name", "posix-rename@openssh.com"}}));
            ASSERT_TRUE(serverStartResult->command("failRenames", {{"enabled", true}}));
            auto [_, sftp] = createSftpSession(serverStartResult->port);

            const auto localPath = localDirectory_.path() / "upload.txt";
            writeLocalFile(localPath, "new content");

            UploadOperation operation{
                sftp,
                {
                    .remotePath = remote("/home/test/file1.txt"),
                    .localPath = toLocal(localPath),
                    .mayOverwrite = true,
                }
            };

            const auto result = runToEnd(operation);
            ASSERT_FALSE(result.has_value());
            EXPECT_EQ(readRemoteFile(*sftp, "/home/test/file1.txt"), "Fake file content");
            EXPECT_EQ(readRemoteFile(*sftp, "/home/test/file1.txt.filepart"), "<missing>");
        }
    }

    TEST_F(TransferFailureTests, FailedArchiveUploadKeepsExistingRemoteArchive)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        ASSERT_TRUE(serverStartResult->command("createFile", {{"path", "/home/test/backup.tar"}, {"content", "old archive"}}));
        ASSERT_TRUE(serverStartResult->command("failWritesAfter", {{"bytes", 0}}));
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        const auto localPath = localDirectory_.path() / "packed.txt";
        writeLocalFile(localPath, alphabet(4096));

        ArchiveUploadOperation operation{
            sftp,
            {
                .localPaths = {toLocal(localPath)},
                .remoteArchivePath = remote("/home/test/backup.tar"),
                .compression = TarArchive::Compression::None,
                .mayOverwrite = true,
            }
        };

        const auto result = runToEnd(operation);
        ASSERT_FALSE(result.has_value());
        ASSERT_TRUE(serverStartResult->command("failWritesAfter", {{"bytes", nullptr}}));
        EXPECT_EQ(readRemoteFile(*sftp, "/home/test/backup.tar"), "old archive");
        EXPECT_EQ(readRemoteFile(*sftp, "/home/test/backup.tar.filepart"), "<missing>");
    }

    TEST_F(TransferFailureTests, ArchiveUploadWhoseCloseTheServerRefusesKeepsExistingRemoteArchive)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        ASSERT_TRUE(
            serverStartResult->command("createFile", {{"path", "/home/test/backup.tar"}, {"content", "old archive"}})
        );
        auto [_, sftp] = createSftpSession(serverStartResult->port);
        const auto localPath = localDirectory_.path() / "packed.txt";
        writeLocalFile(localPath, alphabet(4096));
        ASSERT_TRUE(serverStartResult->command("failCloses", nlohmann::json::object()));

        ArchiveUploadOperation operation{
            sftp,
            {
                .localPaths = {toLocal(localPath)},
                .remoteArchivePath = remote("/home/test/backup.tar"),
                .compression = TarArchive::Compression::None,
                .mayOverwrite = true,
            }
        };

        const auto result = runToEnd(operation);
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error().type, Operation::ErrorType::SftpError);
        ASSERT_TRUE(serverStartResult->command("failCloses", {{"enabled", false}}));
        EXPECT_EQ(readRemoteFile(*sftp, "/home/test/backup.tar"), "old archive");
        EXPECT_EQ(readRemoteFile(*sftp, "/home/test/backup.tar.filepart"), "<missing>");
    }

    TEST_F(TransferFailureTests, ArchiveUploadReplacesTheArchiveOnlyWhenComplete)
    {
        CREATE_SERVER_AND_JOINER(sftpServer);
        ASSERT_TRUE(serverStartResult->command("createFile", {{"path", "/home/test/backup.tar"}, {"content", "old archive"}}));
        auto [_, sftp] = createSftpSession(serverStartResult->port);

        const auto localPath = localDirectory_.path() / "packed.txt";
        writeLocalFile(localPath, alphabet(4096));

        ArchiveUploadOperation refused{
            sftp,
            {
                .localPaths = {toLocal(localPath)},
                .remoteArchivePath = remote("/home/test/backup.tar"),
                .compression = TarArchive::Compression::None,
            }
        };
        const auto refusedResult = runToEnd(refused);
        ASSERT_FALSE(refusedResult.has_value());
        EXPECT_EQ(refusedResult.error().type, SharedData::OperationErrorType::FileExists);
        EXPECT_EQ(readRemoteFile(*sftp, "/home/test/backup.tar"), "old archive");

        ArchiveUploadOperation replacing{
            sftp,
            {
                .localPaths = {toLocal(localPath)},
                .remoteArchivePath = remote("/home/test/backup.tar"),
                .compression = TarArchive::Compression::None,
                .mayOverwrite = true,
            }
        };
        const auto replacingResult = runToEnd(replacing);
        ASSERT_TRUE(replacingResult.has_value()) << replacingResult.error().toString();
        EXPECT_NE(readRemoteFile(*sftp, "/home/test/backup.tar"), "old archive");
        EXPECT_EQ(readRemoteFile(*sftp, "/home/test/backup.tar.filepart"), "<missing>");
    }
}
