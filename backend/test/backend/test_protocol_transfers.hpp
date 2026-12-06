#pragma once

#include <backend/sftp/download_operation.hpp>
#include <backend/sftp/upload_operation.hpp>
#include "operation_runs.hpp"
#include "remote_protocol_tests.hpp"

#include <fmt/format.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace Test
{
    /**
     * @brief Single downloads and uploads on both protocols.
     */
    class ProtocolTransferTests : public RemoteProtocolTests
    {
      protected:
        static std::string partOf(std::filesystem::path const& path)
        {
            return fmt::format("{}.filepart", path.string());
        }

        DownloadOperation::DownloadOperationOptions
        downloadOf(std::string_view relative, std::filesystem::path const& local, bool bigFileOptimized = false) const
        {
            return {
                .remotePath = remoteAt(relative),
                .localPath = toLocal(local),
                .bigFileOptimized = bigFileOptimized,
            };
        }

        /**
         * @brief An upload of the local file @p name, written with @p content, to @p name below the work directory.
         */
        UploadOperation::UploadOperationOptions
        uploadOf(std::string_view name, std::string_view content, bool bigFileOptimized = false) const
        {
            const auto local = localDirectory_.path() / "source" / name;
            writeLocalFile(local, content);
            return {
                .remotePath = remoteAt(name),
                .localPath = toLocal(local),
                .bigFileOptimized = bigFileOptimized,
            };
        }

        static UnsafeFastMode unsafeFast()
        {
            return []()
            {
                return true;
            };
        }
    };

    TEST_P(ProtocolTransferTests, ADownloadWritesTheRemoteFile)
    {
        const auto content = patternedContent(300u * 1024u);
        putRemoteFile("file.bin", content);
        for (const bool bigFileOptimized : {false, true})
        {
            SCOPED_TRACE(fmt::format("bigFileOptimized: {}", bigFileOptimized));
            const auto local = localDirectory_.path() / fmt::format("file{}.bin", bigFileOptimized);
            DownloadOperation operation{fileSystem(), downloadOf("file.bin", local, bigFileOptimized)};

            const auto result = runToEnd(operation, operationLimit);

            ASSERT_TRUE(result.has_value()) << result.error().toString();
            EXPECT_EQ(localContentOf(local), content);
            EXPECT_FALSE(std::filesystem::exists(partOf(local)));
        }
    }

    TEST_P(ProtocolTransferTests, ADownloadOfAnEmptyFileWritesAnEmptyFile)
    {
        putRemoteFile("empty.txt", "");
        const auto local = localDirectory_.path() / "empty.txt";
        DownloadOperation operation{fileSystem(), downloadOf("empty.txt", local)};

        const auto result = runToEnd(operation, operationLimit);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(localContentOf(local), "");
    }

    TEST_P(ProtocolTransferTests, ADownloadLeavesAnExistingLocalFile)
    {
        putRemoteFile("file.txt", "remote content");
        const auto local = localDirectory_.path() / "file.txt";
        writeLocalFile(local, "local content");
        DownloadOperation operation{fileSystem(), downloadOf("file.txt", local)};

        const auto result = runToEnd(operation, operationLimit);

        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error().type, Operation::ErrorType::FileExists);
        EXPECT_EQ(localContentOf(local), "local content");
    }

    TEST_P(ProtocolTransferTests, ADownloadReplacesAnExistingLocalFileWhenAllowed)
    {
        putRemoteFile("file.txt", "remote content");
        const auto local = localDirectory_.path() / "file.txt";
        writeLocalFile(local, "local content that is longer");
        auto options = downloadOf("file.txt", local);
        options.mayOverwrite = true;
        DownloadOperation operation{fileSystem(), std::move(options)};

        const auto result = runToEnd(operation, operationLimit);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(localContentOf(local), "remote content");
    }

    TEST_P(ProtocolTransferTests, ADownloadContinuesThePartialFileOfItsSource)
    {
        const auto content = patternedContent(1024u * 1024u);
        constexpr std::size_t partial = 600u * 1024u;
        putRemoteFile("file.bin", content);
        const auto local = localDirectory_.path() / "file.bin";
        writeLocalFile(partOf(local), std::string_view{content}.substr(0u, partial));
        std::optional<std::uint64_t> firstProgress{};
        auto options = downloadOf("file.bin", local);
        options.progressCallback = [&firstProgress](auto, auto, auto current, auto)
        {
            if (!firstProgress && current > 0u)
                firstProgress = static_cast<std::uint64_t>(current);
        };
        options.tryContinue = true;
        DownloadOperation operation{fileSystem(), std::move(options)};

        const auto result = runToEnd(operation, operationLimit);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(localContentOf(local), content);
        ASSERT_TRUE(firstProgress.has_value());
        EXPECT_GT(*firstProgress, partial);
    }

    TEST_P(ProtocolTransferTests, ADownloadStartsOverThePartialFileOfAnotherSource)
    {
        const auto content = patternedContent(64u * 1024u);
        putRemoteFile("file.bin", content);
        const auto local = localDirectory_.path() / "file.bin";
        writeLocalFile(partOf(local), std::string(16u * 1024u, 'w'));
        auto options = downloadOf("file.bin", local);
        options.tryContinue = true;
        DownloadOperation operation{fileSystem(), std::move(options)};

        const auto result = runToEnd(operation, operationLimit);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(localContentOf(local), content);
    }

    TEST_P(ProtocolTransferTests, ADownloadGivesItsFileTheModificationTimeOfItsSource)
    {
        // 2023-11-14 22:13:57 UTC, seconds that a listing to the minute or the day leaves out.
        constexpr std::uint64_t sourceTime{1700000037u};
        putRemoteFile("timed.txt", "timed content");
        ASSERT_NO_FATAL_FAILURE(setRemoteModificationTime("timed.txt", sourceTime));
        for (const bool inheritPermissions : {true, false})
        {
            SCOPED_TRACE(fmt::format("inheritPermissions: {}", inheritPermissions));
            const auto local = localDirectory_.path() / fmt::format("timed{}.txt", inheritPermissions);
            auto options = downloadOf("timed.txt", local);
            options.inheritPermissions = inheritPermissions;
            DownloadOperation operation{fileSystem(), std::move(options)};

            const auto result = runToEnd(operation, operationLimit);

            ASSERT_TRUE(result.has_value()) << result.error().toString();
            EXPECT_EQ(localModificationTimeOf(local), sourceTime);
        }
    }

    TEST_P(ProtocolTransferTests, AStoppedDownloadEndsCanceledAndTheNextOneRuns)
    {
        putRemoteFile("big.bin", patternedContent(4u * 1024u * 1024u));
        putRemoteFile("small.txt", "small content");
        const auto local = localDirectory_.path() / "big.bin";
        std::uint64_t received{0u};
        auto options = downloadOf("big.bin", local);
        options.progressCallback = [&received](auto, auto, auto current, auto)
        {
            received = std::max(received, static_cast<std::uint64_t>(current));
        };
        options.doCleanup = true;
        DownloadOperation operation{fileSystem(), std::move(options)};
        ASSERT_TRUE(workUntil(
            operation,
            [&received]()
            {
                return received > 0u;
            }
        ));

        ASSERT_TRUE(operation.cancel(true).has_value());

        EXPECT_EQ(operation.state(), SharedData::OperationState::Canceled);
        EXPECT_FALSE(std::filesystem::exists(local));
        EXPECT_FALSE(std::filesystem::exists(partOf(local)));
        const auto next = localDirectory_.path() / "small.txt";
        DownloadOperation nextOperation{fileSystem(), downloadOf("small.txt", next)};
        const auto result = runToEnd(nextOperation, operationLimit);
        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(localContentOf(next), "small content");
    }

    TEST_P(ProtocolTransferTests, AStoppedAsynchronousDownloadEndsCanceledAndTheNextOneRuns)
    {
        putRemoteFile("big.bin", patternedContent(4u * 1024u * 1024u));
        putRemoteFile("small.txt", "small content");
        stallFtpDownloadsAfter(1024u * 1024u);
        const auto local = localDirectory_.path() / "big.bin";
        std::uint64_t received{0u};
        auto options = downloadOf("big.bin", local, true);
        options.progressCallback = [&received](auto, auto, auto current, auto)
        {
            received = std::max(received, static_cast<std::uint64_t>(current));
        };
        options.doCleanup = true;
        DownloadOperation operation{fileSystem(), std::move(options)};
        ASSERT_TRUE(workUntil(
            operation,
            [&received]()
            {
                return received > 0u;
            }
        ));

        ASSERT_TRUE(operation.cancel(true).has_value());

        EXPECT_EQ(operation.state(), SharedData::OperationState::Canceled);
        EXPECT_FALSE(std::filesystem::exists(local));
        EXPECT_FALSE(std::filesystem::exists(partOf(local)));
        stallFtpDownloadsAfter(std::nullopt);
        const auto next = localDirectory_.path() / "small.txt";
        DownloadOperation nextOperation{fileSystem(), downloadOf("small.txt", next, true)};
        const auto result = runToEnd(nextOperation, operationLimit);
        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(localContentOf(next), "small content");
    }

    TEST_P(ProtocolTransferTests, AnUploadWritesTheLocalFile)
    {
        const auto content = patternedContent(300u * 1024u);
        for (const bool bigFileOptimized : {false, true})
        {
            SCOPED_TRACE(fmt::format("bigFileOptimized: {}", bigFileOptimized));
            const auto name = fmt::format("file{}.bin", bigFileOptimized);
            UploadOperation operation{fileSystem(), uploadOf(name, content, bigFileOptimized)};

            const auto result = runToEnd(operation, operationLimit);

            ASSERT_TRUE(result.has_value()) << result.error().toString();
            EXPECT_EQ(remoteContentOf(name), content);
            EXPECT_FALSE(remoteExists(fmt::format("{}.filepart", name)));
        }
    }

    TEST_P(ProtocolTransferTests, ALimitedDownloadTakesAsLongAsItsContentAtTheRate)
    {
        using namespace std::chrono_literals;

        const auto content = patternedContent(64u * 1024u);
        putRemoteFile("limited.bin", content);
        for (const bool bigFileOptimized : {false, true})
        {
            SCOPED_TRACE(fmt::format("bigFileOptimized: {}", bigFileOptimized));
            const auto local = localDirectory_.path() / fmt::format("limited{}.bin", bigFileOptimized);
            DownloadOperation operation{fileSystem(), downloadOf("limited.bin", local, bigFileOptimized)};
            const auto since = std::chrono::steady_clock::now();
            fileSystem()->rateLimiter()->set({.downloadBytesPerSecond = 64u * 1024u}, since);

            const auto result = runToEnd(operation, operationLimit);
            const auto took = std::chrono::steady_clock::now() - since;

            ASSERT_TRUE(result.has_value()) << result.error().toString();
            EXPECT_EQ(localContentOf(local), content);
            // A turn at this rate is 6553 bytes at most, the last one is not waited out.
            EXPECT_GE(took, 900ms);
        }
    }

    TEST_P(ProtocolTransferTests, ALimitedUploadTakesAsLongAsItsContentAtTheRate)
    {
        using namespace std::chrono_literals;

        const auto content = patternedContent(64u * 1024u);
        for (const bool bigFileOptimized : {false, true})
        {
            SCOPED_TRACE(fmt::format("bigFileOptimized: {}", bigFileOptimized));
            const auto name = fmt::format("limited{}.bin", bigFileOptimized);
            UploadOperation operation{fileSystem(), uploadOf(name, content, bigFileOptimized)};
            const auto since = std::chrono::steady_clock::now();
            fileSystem()->rateLimiter()->set({.uploadBytesPerSecond = 64u * 1024u}, since);

            const auto result = runToEnd(operation, operationLimit);
            const auto took = std::chrono::steady_clock::now() - since;

            ASSERT_TRUE(result.has_value()) << result.error().toString();
            EXPECT_EQ(remoteContentOf(name), content);
            EXPECT_GE(took, 900ms);
        }
    }

    namespace
    {
        /**
         * @brief An operation whose test takes the steps itself.
         */
        class SteppedOperation : public Operation
        {
          public:
            using Operation::contentMoved;
            using Operation::permittedContent;

            SharedData::OperationType type() const override
            {
                return SharedData::OperationType::CustomAction;
            }

            RemoteIo::ProcessingStrand* strand() const override
            {
                return nullptr;
            }

            bool isBarrier() const noexcept override
            {
                return false;
            }

            int parallelWorkDoable(int) const noexcept override
            {
                return 1;
            }

            std::expected<WorkStatus, Error> work() override
            {
                return WorkStatus::Complete;
            }

            std::expected<void, Error> cancel(bool) override
            {
                return {};
            }
        };
    }

    TEST_P(ProtocolTransferTests, AStepWithBlockingCallsMovesThePieceItsTurnPermits)
    {
        using namespace std::chrono_literals;

        constexpr std::size_t buffer = 16u * 1024u;
        constexpr std::size_t turn = 4096u;
        constexpr std::size_t moved = 1024u;
        const std::weak_ptr<RemoteIo::IRemoteFileSystem> limited{fileSystem()};
        const auto since = std::chrono::steady_clock::now();
        // A turn at this rate is 4096 bytes, which take 125 ms.
        fileSystem()->rateLimiter()->set({.downloadBytesPerSecond = 32u * 1024u}, since);
        SteppedOperation operation;
        std::optional<std::chrono::steady_clock::time_point> wokenAt{};
        operation.setWakeAt(
            [&wokenAt](std::chrono::steady_clock::time_point time)
            {
                wokenAt = time;
            }
        );
        const auto permittedAt = [&](std::chrono::steady_clock::time_point time)
        {
            return operation.permittedContent(limited, RemoteIo::TransferDirection::Download, buffer, time);
        };

        EXPECT_EQ(permittedAt(since), turn);
        EXPECT_FALSE(wokenAt.has_value());
        operation.contentMoved(moved);
        // What the short step left is less than a call is worth, it goes with the next turn.
        EXPECT_EQ(permittedAt(since), std::nullopt);
        EXPECT_EQ(wokenAt, since + 125ms);
        EXPECT_EQ(permittedAt(since + 125ms), turn - moved + turn);
        operation.contentMoved(turn - moved + turn);
        EXPECT_EQ(permittedAt(since + 125ms), std::nullopt);
        EXPECT_EQ(wokenAt, since + 250ms);
        EXPECT_EQ(permittedAt(since + 250ms), turn);
    }

    TEST_P(ProtocolTransferTests, AStepThatWantsNoContentWaitsForNoTurn)
    {
        const std::weak_ptr<RemoteIo::IRemoteFileSystem> limited{fileSystem()};
        const auto since = std::chrono::steady_clock::now();
        fileSystem()->rateLimiter()->set({.downloadBytesPerSecond = 32u * 1024u}, since);
        SteppedOperation operation;
        // Takes the turn of now.
        ASSERT_TRUE(operation.permittedContent(limited, RemoteIo::TransferDirection::Download, 4096u, since));
        operation.contentMoved(4096u);

        EXPECT_EQ(operation.permittedContent(limited, RemoteIo::TransferDirection::Download, 0u, since), 0u);
    }

    TEST_P(ProtocolTransferTests, ALimitedDownloadWithBlockingCallsMovesNoMoreThanItsTurnPerStep)
    {
        const auto content = patternedContent(16u * 1024u);
        putRemoteFile("pieces.bin", content);
        const auto local = localDirectory_.path() / "pieces.bin";
        std::uint64_t received{0u};
        std::uint64_t largestStep{0u};
        auto options = downloadOf("pieces.bin", local);
        options.progressCallback = [&received, &largestStep](auto, auto, auto current, auto)
        {
            if (current <= received)
                return;
            largestStep = std::max<std::uint64_t>(largestStep, current - received);
            received = current;
        };
        DownloadOperation operation{fileSystem(), std::move(options)};
        // A turn at this rate is 6553 bytes.
        fileSystem()->rateLimiter()->set({.downloadBytesPerSecond = 64u * 1024u}, std::chrono::steady_clock::now());

        const auto result = runToEnd(operation, operationLimit);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(localContentOf(local), content);
        // The rest of a turn that is less than the smallest one moves with the next.
        EXPECT_LT(largestStep, 6553u + RemoteIo::TransferRateLimiter::smallestTurn);
        EXPECT_GT(largestStep, 0u);
    }

    TEST_P(ProtocolTransferTests, ALimitOfTheOtherDirectionHoldsNothingBack)
    {
        const auto content = patternedContent(64u * 1024u);
        putRemoteFile("free.bin", content);
        // At this rate either transfer would need two minutes.
        fileSystem()->rateLimiter()->set({.uploadBytesPerSecond = 512u}, std::chrono::steady_clock::now());
        for (const bool bigFileOptimized : {false, true})
        {
            SCOPED_TRACE(fmt::format("bigFileOptimized: {}", bigFileOptimized));
            const auto local = localDirectory_.path() / fmt::format("free{}.bin", bigFileOptimized);
            DownloadOperation operation{fileSystem(), downloadOf("free.bin", local, bigFileOptimized)};

            const auto result = runToEnd(operation, operationLimit);

            ASSERT_TRUE(result.has_value()) << result.error().toString();
            EXPECT_EQ(localContentOf(local), content);
        }
    }

    TEST_P(ProtocolTransferTests, AnUploadOfAnEmptyFileWritesAnEmptyFile)
    {
        UploadOperation operation{fileSystem(), uploadOf("empty.txt", "")};

        const auto result = runToEnd(operation, operationLimit);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(remoteContentOf("empty.txt"), "");
    }

    TEST_P(ProtocolTransferTests, AnUploadLeavesAnExistingRemoteFile)
    {
        // A small file is checked at the rename, a larger one before it is sent too.
        for (const std::size_t size : {std::size_t{16u}, std::size_t{8u * 1024u}})
        {
            SCOPED_TRACE(fmt::format("size: {}", size));
            const auto name = fmt::format("kept{}.txt", size);
            putRemoteFile(name, "kept content");
            UploadOperation operation{fileSystem(), uploadOf(name, std::string(size, 'n'))};

            const auto result = runToEnd(operation, operationLimit);

            ASSERT_FALSE(result.has_value());
            EXPECT_EQ(result.error().type, Operation::ErrorType::FileExists);
            EXPECT_EQ(remoteContentOf(name), "kept content");
            EXPECT_FALSE(remoteExists(fmt::format("{}.filepart", name)));
        }
    }

    TEST_P(ProtocolTransferTests, AnUploadReplacesAnExistingRemoteFileWhenAllowed)
    {
        putRemoteFile("replaced.txt", "old content that is longer");
        auto options = uploadOf("replaced.txt", "new content");
        options.mayOverwrite = true;
        UploadOperation operation{fileSystem(), std::move(options)};

        const auto result = runToEnd(operation, operationLimit);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(remoteContentOf("replaced.txt"), "new content");
        EXPECT_FALSE(remoteExists("replaced.txt.filepart"));
    }

    TEST_P(ProtocolTransferTests, AnUploadKeepsTheModificationTimeOfItsSource)
    {
        ASSERT_TRUE(fileSystem()->capabilities().setModificationTime);
        // 2023-11-14 22:13:57 UTC.
        constexpr std::uint64_t sourceTime{1700000037u};
        auto options = uploadOf("timed.txt", "timed content");
        std::filesystem::last_write_time(
            localDirectory_.path() / "source" / "timed.txt",
            std::chrono::file_clock::from_sys(std::chrono::sys_seconds{std::chrono::seconds{sourceTime}})
        );
        UploadOperation operation{fileSystem(), std::move(options)};

        const auto result = runToEnd(operation, operationLimit);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        const auto uploaded = fileSystem()->later(RemoteIo::Stat{.path = remoteAt("timed.txt")}).get();
        ASSERT_TRUE(uploaded.has_value()) << uploaded.error().toString();
        EXPECT_EQ(uploaded->mtime, sourceTime);
    }

    TEST_P(ProtocolTransferTests, AnUploadContinuesItsPartialFile)
    {
        const auto content = patternedContent(1024u * 1024u);
        constexpr std::size_t partial = 600u * 1024u;
        putRemoteFile("file.bin.filepart", content.substr(0u, partial));
        std::optional<std::uint64_t> firstProgress{};
        auto options = uploadOf("file.bin", content);
        options.progressCallback = [&firstProgress](auto, auto, auto current, auto)
        {
            if (!firstProgress && current > 0u)
                firstProgress = static_cast<std::uint64_t>(current);
        };
        options.tryContinue = true;
        UploadOperation operation{fileSystem(), std::move(options)};

        const auto result = runToEnd(operation, operationLimit);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(remoteContentOf("file.bin"), content);
        EXPECT_FALSE(remoteExists("file.bin.filepart"));
        ASSERT_TRUE(firstProgress.has_value());
        EXPECT_GT(*firstProgress, partial);
    }

    TEST_P(ProtocolTransferTests, AnUploadStartsOverThePartialFileOfAnotherSource)
    {
        const auto content = patternedContent(64u * 1024u);
        putRemoteFile("file.bin.filepart", std::string(16u * 1024u, 'w'));
        auto options = uploadOf("file.bin", content);
        options.tryContinue = true;
        UploadOperation operation{fileSystem(), std::move(options)};

        const auto result = runToEnd(operation, operationLimit);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(remoteContentOf("file.bin"), content);
    }

    TEST_P(ProtocolTransferTests, AStoppedUploadKeepsAPartialFileThatTheNextUploadContinues)
    {
        const auto content = patternedContent(4u * 1024u * 1024u);
        {
            std::uint64_t sent{0u};
            auto options = uploadOf("file.bin", content);
            options.progressCallback = [&sent](auto, auto, auto current, auto)
            {
                sent = static_cast<std::uint64_t>(current);
            };
            UploadOperation stopped{fileSystem(), std::move(options)};
            ASSERT_TRUE(workUntil(
                stopped,
                [&sent]()
                {
                    return sent > 0u;
                }
            ));
            stopped.partialFileOnCancel(UploadOperation::PartialFile::Kept);
            ASSERT_TRUE(stopped.cancel(true).has_value());
            EXPECT_EQ(stopped.state(), SharedData::OperationState::Canceled);
        }
        // What was on the way when the transfer stopped may be lost, the rest stays.
        const auto kept = remoteContentOf("file.bin.filepart");
        ASSERT_TRUE(kept.has_value());
        EXPECT_LT(kept->size(), content.size());
        EXPECT_TRUE(content.starts_with(*kept));
        EXPECT_FALSE(remoteExists("file.bin"));

        std::optional<std::uint64_t> firstProgress{};
        auto options = uploadOf("file.bin", content);
        options.progressCallback = [&firstProgress](auto, auto, auto current, auto)
        {
            if (!firstProgress && current > 0u)
                firstProgress = static_cast<std::uint64_t>(current);
        };
        UploadOperation continued{fileSystem(), std::move(options)};
        const auto result = runToEnd(continued, operationLimit);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(remoteContentOf("file.bin"), content);
        EXPECT_FALSE(remoteExists("file.bin.filepart"));
        ASSERT_TRUE(firstProgress.has_value());
        EXPECT_GT(*firstProgress, kept->size());
    }

    TEST_P(ProtocolTransferTests, AStoppedUploadDiscardingItsPartialFileLeavesNone)
    {
        std::uint64_t sent{0u};
        auto options = uploadOf("file.bin", patternedContent(4u * 1024u * 1024u));
        options.progressCallback = [&sent](auto, auto, auto current, auto)
        {
            sent = static_cast<std::uint64_t>(current);
        };
        UploadOperation operation{fileSystem(), std::move(options)};
        ASSERT_TRUE(workUntil(
            operation,
            [&sent]()
            {
                return sent > 0u;
            }
        ));

        operation.partialFileOnCancel(UploadOperation::PartialFile::Discarded);
        ASSERT_TRUE(operation.cancel(true).has_value());

        EXPECT_EQ(operation.state(), SharedData::OperationState::Canceled);
        EXPECT_FALSE(remoteExists("file.bin.filepart"));
        EXPECT_FALSE(remoteExists("file.bin"));
    }

    TEST_P(ProtocolTransferTests, AnUnsafeFastUploadWritesStraightToItsDestination)
    {
        auto options = uploadOf("fast.txt", "fast content");
        options.unsafeFastMode = unsafeFast();
        UploadOperation operation{fileSystem(), std::move(options)};

        const auto result = runToEnd(operation, operationLimit);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(remoteContentOf("fast.txt"), "fast content");
        if (auto const* tree = servedTree())
            EXPECT_EQ(tree->stored(), (std::vector<std::string>{remoteAt("fast.txt").value()}));
    }

    TEST_P(ProtocolTransferTests, AnUnsafeFastUploadLeavesAnExistingRemoteFileUnlessAllowed)
    {
        putRemoteFile("kept.txt", "kept content");
        putRemoteFile("replaced.txt", "old content");
        auto kept = uploadOf("kept.txt", "new content");
        kept.unsafeFastMode = unsafeFast();
        auto replaced = uploadOf("replaced.txt", "new content");
        replaced.unsafeFastMode = unsafeFast();
        replaced.mayOverwrite = true;
        UploadOperation keeping{fileSystem(), std::move(kept)};
        UploadOperation replacing{fileSystem(), std::move(replaced)};

        const auto refused = runToEnd(keeping, operationLimit);
        const auto result = runToEnd(replacing, operationLimit);

        ASSERT_FALSE(refused.has_value());
        EXPECT_EQ(refused.error().type, Operation::ErrorType::FileExists);
        EXPECT_EQ(remoteContentOf("kept.txt"), "kept content");
        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(remoteContentOf("replaced.txt"), "new content");
    }

    TEST_P(ProtocolTransferTests, AnUnsafeFastDownloadWritesStraightToItsDestination)
    {
        putRemoteFile("fast.txt", "fast content");
        const auto local = localDirectory_.path() / "fast.txt";
        auto options = downloadOf("fast.txt", local);
        options.unsafeFastMode = unsafeFast();
        DownloadOperation operation{fileSystem(), std::move(options)};

        const auto result = runToEnd(operation, operationLimit);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(localContentOf(local), "fast content");
    }

    TEST_P(ProtocolTransferTests, AnUnsafeFastDownloadAsksNothingBehindItsTransferWhereItsEntryShowsThePermissions)
    {
        // 2023-11-14 22:13:57 UTC, which an FTP listing tells to the day.
        constexpr std::uint64_t sourceTime{1700000037u};
        putRemoteFile("listed.txt", "listed content");
        ASSERT_NO_FATAL_FAILURE(setRemoteModificationTime("listed.txt", sourceTime));
        auto looking = fileSystem()->later(RemoteIo::Lstat{.path = remoteAt("listed.txt")});
        ASSERT_EQ(looking.wait_for(lookLimit), std::future_status::ready);
        const auto listed = looking.get();
        ASSERT_TRUE(listed.has_value()) << listed.error().toString();
        ASSERT_NE(listed->permissions, std::filesystem::perms::unknown);
        const auto local = localDirectory_.path() / "listed.txt";
        auto options = downloadOf("listed.txt", local);
        options.entry = *listed;
        options.unsafeFastMode = unsafeFast();
        DownloadOperation operation{fileSystem(), std::move(options)};
        const auto timesAskedBefore = ftpCommandCount("MDTM");

        const auto result = runToEnd(operation, operationLimit);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(localContentOf(local), "listed content");
        EXPECT_EQ(ftpCommandCount("MDTM"), timesAskedBefore);
        // The time is the source's as exact as the entry tells it.
        EXPECT_EQ(
            SharedData::compareTimes(
                localModificationTimeOf(local), SharedData::TimePrecision::Second, sourceTime, listed->mtimePrecision
            ),
            std::strong_ordering::equal
        );
    }

    INSTANTIATE_FOR_BOTH_PROTOCOLS(ProtocolTransferTests);
}
