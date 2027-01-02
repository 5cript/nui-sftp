#pragma once

#include <backend/sftp/upload_operation.hpp>
#include "remote_protocol_tests.hpp"
#include "operation_runs.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <memory>
#include <string>

namespace Test
{
    /**
     * @brief Uploads of content in memory instead of a local file, on both protocols.
     */
    class ContentUploadTests : public RemoteProtocolTests
    {
      protected:
        /**
         * @brief An upload of @p content to @p relative below the work directory, which it may replace.
         */
        std::unique_ptr<UploadOperation> uploadOf(std::string content, std::string_view relative)
        {
            return std::make_unique<UploadOperation>(
                fileSystem(),
                UploadOperation::UploadOperationOptions{
                    .remotePath = remoteAt(relative),
                    .content = std::make_shared<std::string const>(std::move(content)),
                    .mayOverwrite = true,
                }
            );
        }
    };

    TEST_P(ContentUploadTests, ContentGoesToANewFile)
    {
        auto upload = uploadOf("echo hello\n", "deploy.sh");

        const auto result = runToEnd(*upload, operationLimit);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(remoteContentOf("deploy.sh"), "echo hello\n");
        EXPECT_FALSE(remoteExists("deploy.sh.save.filepart"));
    }

    TEST_P(ContentUploadTests, ContentReplacesTheFileThere)
    {
        putRemoteFile("deploy.sh", "echo old version\n");
        auto upload = uploadOf("echo new\n", "deploy.sh");

        const auto result = runToEnd(*upload, operationLimit);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(remoteContentOf("deploy.sh"), "echo new\n");
    }

    TEST_P(ContentUploadTests, EmptyContentLeavesAnEmptyFile)
    {
        putRemoteFile("notes.txt", "something");
        auto upload = uploadOf("", "notes.txt");

        const auto result = runToEnd(*upload, operationLimit);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(remoteContentOf("notes.txt"), "");
    }

    TEST_P(ContentUploadTests, ContentOfManyBuffersArrivesWholeOnBothTransferPaths)
    {
        const auto content = patternedContent(3u * 1024u * 1024u + 17u);
        for (const bool bigFileOptimized : {false, true})
        {
            const auto name = fmt::format("big-{}.bin", bigFileOptimized);
            UploadOperation upload{
                fileSystem(),
                {
                    .remotePath = remoteAt(name),
                    .content = std::make_shared<std::string const>(content),
                    .bigFileOptimized = bigFileOptimized,
                }
            };

            const auto result = runToEnd(upload, operationLimit);

            ASSERT_TRUE(result.has_value()) << name << ": " << result.error().toString();
            EXPECT_EQ(remoteContentOf(name), content) << name;
        }
    }

    TEST_P(ContentUploadTests, AStalePartialFileIsNeverContinued)
    {
        // A partial file that starts like the content: continuing it would append the rest a second time.
        putRemoteFile("deploy.sh.save.filepart", "echo ");
        UploadOperation upload{
            fileSystem(),
            {
                .remotePath = remoteAt("deploy.sh"),
                .content = std::make_shared<std::string const>("echo hello\n"),
                .tryContinue = true,
            }
        };

        const auto result = runToEnd(upload, operationLimit);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(remoteContentOf("deploy.sh"), "echo hello\n");
        EXPECT_FALSE(remoteExists("deploy.sh.save.filepart"));
    }

    TEST_P(ContentUploadTests, ContentChangedOnTheServerSinceItWasReadIsRefused)
    {
        putRemoteFile("deploy.sh", "echo theirs, longer than before\n");
        UploadOperation upload{
            fileSystem(),
            {
                .remotePath = remoteAt("deploy.sh"),
                .content = std::make_shared<std::string const>("echo mine\n"),
                .mayOverwrite = true,
                // What the server had when the content was read.
                .comparedDestination = SharedData::ComparedState{
                    .exists = true,
                    .type = SharedData::FileType::Regular,
                    .size = 11u,
                    .mtime = 1u,
                    .mustStillExist = true,
                },
            }
        };

        const auto result = runToEnd(upload, operationLimit);

        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error().type, SharedData::OperationErrorType::ChangedSinceCompare);
        EXPECT_EQ(remoteContentOf("deploy.sh"), "echo theirs, longer than before\n");
        EXPECT_FALSE(remoteExists("deploy.sh.save.filepart"));
    }

    TEST_P(ContentUploadTests, ContentWhoseFileTheServerLostIsWrittenAgainWhenItMayBe)
    {
        UploadOperation upload{
            fileSystem(),
            {
                .remotePath = remoteAt("deploy.sh"),
                .content = std::make_shared<std::string const>("echo mine\n"),
                .mayOverwrite = true,
                // The file was there when the content was read, it is gone now.
                .comparedDestination = SharedData::ComparedState{
                    .exists = true,
                    .type = SharedData::FileType::Regular,
                    .size = 11u,
                    .mtime = 1u,
                    .mustStillExist = false,
                },
            }
        };

        const auto result = runToEnd(upload, operationLimit);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(remoteContentOf("deploy.sh"), "echo mine\n");
        EXPECT_FALSE(remoteExists("deploy.sh.save.filepart"));
    }

    TEST_P(ContentUploadTests, ANewFileGetsExactlyTheModeItIsGivenWhateverTheServerUmask)
    {
        using std::filesystem::perms;
        useServerUmask(022u);
        const auto mode = perms::owner_all | perms::group_all | perms::others_read | perms::others_exec;
        UploadOperation upload{
            fileSystem(),
            {
                .remotePath = remoteAt("deploy.sh"),
                .content = std::make_shared<std::string const>("echo new\n"),
                .mayOverwrite = true,
                .inheritPermissions = true,
                .filePermissions = mode,
            }
        };

        const auto result = runToEnd(upload, operationLimit);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(remoteModeOf("deploy.sh"), mode);
    }

    TEST_P(ContentUploadTests, AReplacedFileKeepsItsModeNotTheOneGiven)
    {
        using std::filesystem::perms;
        useServerUmask(022u);
        const auto readOnlyExecutable = perms::owner_read | perms::owner_exec | perms::group_read | perms::group_exec |
            perms::others_read | perms::others_exec;
        putRemoteFile("deploy.sh", "echo old\n", readOnlyExecutable);
        UploadOperation upload{
            fileSystem(),
            {
                .remotePath = remoteAt("deploy.sh"),
                .content = std::make_shared<std::string const>("echo new\n"),
                .mayOverwrite = true,
                .filePermissions = perms::owner_read | perms::owner_write,
            }
        };

        const auto result = runToEnd(upload, operationLimit);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(remoteContentOf("deploy.sh"), "echo new\n");
        EXPECT_EQ(remoteModeOf("deploy.sh"), readOnlyExecutable);
    }

    TEST_P(ContentUploadTests, ALinkIsNeverReplacedNorFollowed)
    {
        // A document opens the file a link leads to; a link found at its path at save time is not that file.
        putRemoteFile("real.txt", "real\n");
        putRemoteLink("notes.txt", "real.txt");

        const auto result = runToEnd(*uploadOf("mine\n", "notes.txt"), operationLimit);

        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error().type, Operation::ErrorType::NotAFile);
        EXPECT_EQ(remoteContentOf("real.txt"), "real\n");
        auto looking = fileSystem()->later(RemoteIo::Lstat{.path = remoteAt("notes.txt")});
        ASSERT_EQ(looking.wait_for(lookLimit), std::future_status::ready);
        const auto link = looking.get();
        ASSERT_TRUE(link.has_value()) << link.error().toString();
        EXPECT_EQ(link->type, SharedData::FileType::Symlink);
    }

    INSTANTIATE_FOR_BOTH_PROTOCOLS(ContentUploadTests);
}
