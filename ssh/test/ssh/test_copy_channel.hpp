#pragma once

#include "test_sftp_file_system.hpp"

#include <remote_io/async/transfer_context.hpp>
#include <ssh/async/copy_piece_length.hpp>
#include <ssh/copy_channel.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace SecureShell::Test
{
    /**
     * @brief Copies on the server through the channel of their own they get, with a server that announces copy-data.
     */
    class CopyChannelTests : public SftpFileSystemTests
    {
      public:
        using Outcome = AsyncTransferContext::Outcome;
        using ErrorKind = RemoteIo::RemoteErrorKind;

        static constexpr std::uint64_t mebibyte = 1024u * 1024u;

        /**
         * @brief A copy with what a test can wait for.
         */
        struct RunningCopy
        {
            std::shared_ptr<AsyncTransferContext> context{};
            /** @brief Ready once the first bytes were copied, or the copy ended. */
            std::future<void> moved{};
            std::future<void> ended{};

            /**
             * @brief How the copy ended, still running when it did not in time.
             */
            Outcome outcome(std::chrono::seconds patience = replyTimeout)
            {
                std::ignore = ended.wait_for(patience);
                return context->outcome();
            }

            ErrorKind errorKind() const
            {
                const auto error = context->error();
                return error ? error->kind : ErrorKind::None;
            }
        };

        static RemoteIo::CopyFile copyOf(std::string_view source, std::string_view destination)
        {
            return RemoteIo::CopyFile{.source = remote(source), .destination = remote(destination)};
        }

        /**
         * @brief Starts all of @p operations in one task and calls @p prepare with each before its first turn.
         */
        static std::vector<RunningCopy> startCopies(
            SftpSession& sftp,
            std::vector<RemoteIo::CopyFile> operations,
            std::function<void(std::size_t index, AsyncTransferContext&)> prepare = {}
        )
        {
            using Started = std::expected<std::vector<RunningCopy>, RemoteIo::RemoteError>;
            auto future = sftp.performPromise(
                [&sftp, operations = std::move(operations), prepare = std::move(prepare)]() -> Started
                {
                    std::vector<RunningCopy> copies;
                    for (auto const& operation : operations)
                    {
                        auto context = sftp.inStrand(operation);
                        if (!context)
                            return std::unexpected(std::move(context).error());
                        copies.push_back(observed(*std::move(context)));
                        if (prepare)
                            prepare(copies.size() - 1u, *copies.back().context);
                    }
                    return copies;
                }
            );
            if (future.wait_for(replyTimeout) != std::future_status::ready)
                throw std::runtime_error("The copies did not start in time");
            auto copies = future.get();
            if (!copies)
                throw std::runtime_error(copies.error().toString());
            return *std::move(copies);
        }

        static RunningCopy startCopy(SftpSession& sftp, RemoteIo::CopyFile operation)
        {
            return std::move(startCopies(sftp, {std::move(operation)}).front());
        }

        /**
         * @brief Waits until the processing thread went through everything it was given.
         */
        static void letTheThreadCatchUp(SftpSession& sftp)
        {
            for (int cycle = 0; cycle < 3; ++cycle)
                std::ignore = sftp.performPromise(
                                      []()
                                      {
                                          return true;
                                      }
                ).wait_for(replyTimeout);
        }

      private:
        static RunningCopy observed(std::shared_ptr<AsyncTransferContext> context)
        {
            struct Signals
            {
                std::promise<void> moved{};
                std::promise<void> ended{};
                std::atomic_bool toldMoved{false};
                std::atomic_bool toldEnded{false};
            };
            const auto signals = std::make_shared<Signals>();
            context->observe(
                [signals, weakContext = std::weak_ptr{context}]()
                {
                    const auto context = weakContext.lock();
                    if (!context)
                        return;
                    if (!signals->toldMoved.exchange(true))
                        signals->moved.set_value();
                    if (context->hasEnded() && !signals->toldEnded.exchange(true))
                        signals->ended.set_value();
                }
            );
            return RunningCopy{
                .context = std::move(context),
                .moved = signals->moved.get_future(),
                .ended = signals->ended.get_future(),
            };
        }
    };

/** @brief A server that announces copy-data, with a session on it. */
#define CREATE_COPYING_SERVER_AND_SESSION() \
    CREATE_SERVER_AND_JOINER(Sftp); \
    ASSERT_TRUE(serverStartResult->command("advertise", {{"name", "copy-data"}})); \
    auto [owner, sftp] = createSftpSession(serverStartResult->port)

    TEST_F(CopyChannelTests, ACopyHasTheContentPermissionsAndTimeAskedFor)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        using std::filesystem::perms;
        auto operation = copyOf("/home/test/file1.txt", "/home/test/copy.txt");
        operation.permissions = perms::owner_all | perms::group_read;
        operation.modificationTime = std::chrono::system_clock::time_point{std::chrono::seconds{1'600'000'000}};

        auto copy = startCopy(*sftp, operation);
        ASSERT_EQ(copy.outcome(), Outcome::Completed) << copy.context->error().value_or(RemoteIo::RemoteError{}).toString();
        EXPECT_EQ(readRemote(*sftp, "/home/test/copy.txt"), "Fake file content");
        EXPECT_EQ(readRemote(*sftp, "/home/test/file1.txt"), "Fake file content");
        const auto attributes = serverStartResult->query("modeAndTimeOf", {{"path", "/home/test/copy.txt"}});
        ASSERT_TRUE(attributes.has_value());
        EXPECT_EQ(attributes->at("mode"), 0740);
        EXPECT_EQ(attributes->at("mtime"), 1'600'000'000);
    }

    TEST_F(CopyChannelTests, AnEmptyFileIsCopiedWithoutCopyingData)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        ASSERT_TRUE(serverStartResult->command("createFile", {{"path", "/home/test/empty"}, {"content", ""}}));

        auto copy = startCopy(*sftp, copyOf("/home/test/empty", "/home/test/copy"));
        ASSERT_EQ(copy.outcome(), Outcome::Completed);
        EXPECT_EQ(readRemote(*sftp, "/home/test/copy"), "");
        // A length of 0 would stand for the rest of the file.
        EXPECT_TRUE(serverStartResult->query("copies")->empty());
    }

    TEST_F(CopyChannelTests, ALargeFileIsCopiedInPiecesThatCoverItOnce)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        constexpr auto size = 21u * mebibyte + 5u;
        ASSERT_TRUE(serverStartResult->command("createFile", {{"path", "/home/test/large"}, {"size", size}}));

        auto copy = startCopy(*sftp, copyOf("/home/test/large", "/home/test/copy"));
        ASSERT_EQ(copy.outcome(), Outcome::Completed);
        EXPECT_EQ(copy.context->bytesTransferred(), size);

        const auto pieces = serverStartResult->query("copies");
        ASSERT_TRUE(pieces.has_value());
        EXPECT_GT(pieces->size(), 1u);
        std::uint64_t covered = 0u;
        for (auto const& piece : *pieces)
        {
            EXPECT_EQ(piece.at("offset"), covered);
            covered += piece.at("length").get<std::uint64_t>();
        }
        EXPECT_EQ(covered, size);
        const auto information = runLater(*sftp, RemoteIo::Lstat{.path = remote("/home/test/copy")});
        ASSERT_TRUE(information.has_value());
        EXPECT_EQ(information->size, size);
    }

    TEST_F(CopyChannelTests, ManyFilesShareOneChannel)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        constexpr std::size_t count = 3u * CopyChannel::maximumCopiesAtOnce;
        std::vector<RemoteIo::CopyFile> operations;
        for (std::size_t index = 0u; index < count; ++index)
            operations.push_back(copyOf("/home/test/file1.txt", fmt::format("/home/test/copy{}", index)));

        auto copies = startCopies(*sftp, operations);
        for (auto& copy : copies)
            ASSERT_EQ(copy.outcome(), Outcome::Completed);
        EXPECT_EQ(serverStartResult->query("copies")->size(), count);
        EXPECT_EQ(serverStartResult->query("openSftpSessions"), 2);
        EXPECT_EQ(readRemote(*sftp, fmt::format("/home/test/copy{}", count - 1u)), "Fake file content");
    }

    TEST_F(CopyChannelTests, TheServerStaysUsableWhileItCopies)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        ASSERT_TRUE(serverStartResult->command("holdRequests", {{"name", "copy-data"}}));
        auto copy = startCopy(*sftp, copyOf("/home/test/file1.txt", "/home/test/copy.txt"));
        ASSERT_EQ(serverStartResult->query("waitForHeldRequests", {{"count", 1}}), 1);

        const auto listed = runLater(*sftp, RemoteIo::ListDirectory{.path = remote("/home/test")});
        EXPECT_TRUE(listed.has_value());
        EXPECT_FALSE(copy.context->hasEnded());

        ASSERT_TRUE(serverStartResult->command("holdRequests", nlohmann::json::object()));
        ASSERT_TRUE(serverStartResult->command("releaseRequests", nlohmann::json::object()));
        EXPECT_EQ(copy.outcome(), Outcome::Completed);
    }

    TEST_F(CopyChannelTests, APausedCopyGoesOnWhereItStopped)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        constexpr auto size = CopyPieceLength::initial + 5u;
        ASSERT_TRUE(serverStartResult->command("createFile", {{"path", "/home/test/large"}, {"size", size}}));
        ASSERT_TRUE(serverStartResult->command("holdRequests", {{"name", "copy-data"}}));
        auto copy = startCopy(*sftp, copyOf("/home/test/large", "/home/test/copy"));
        ASSERT_EQ(serverStartResult->query("waitForHeldRequests", {{"count", 1}}), 1);

        copy.context->pause(true);
        ASSERT_TRUE(serverStartResult->command("holdRequests", nlohmann::json::object()));
        ASSERT_TRUE(serverStartResult->command("releaseRequests", nlohmann::json::object()));
        ASSERT_EQ(copy.moved.wait_for(replyTimeout), std::future_status::ready);
        letTheThreadCatchUp(*sftp);
        EXPECT_EQ(serverStartResult->query("copies")->size(), 1u);
        EXPECT_EQ(copy.context->bytesTransferred(), CopyPieceLength::initial);

        copy.context->pause(false);
        EXPECT_EQ(copy.outcome(), Outcome::Completed);
        EXPECT_EQ(copy.context->bytesTransferred(), size);
    }

    TEST_F(CopyChannelTests, PausedCopiesKeepNoOtherFromItsTurn)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        std::vector<RemoteIo::CopyFile> operations;
        for (std::size_t index = 0u; index < CopyChannel::maximumCopiesAtOnce; ++index)
            operations.push_back(copyOf("/home/test/file1.txt", fmt::format("/home/test/paused{}", index)));
        // Paused before they started, and between their first requests and the copying.
        auto neverStarted = startCopies(
            *sftp,
            {copyOf("/home/test/file1.txt", "/home/test/neverStarted")},
            [](std::size_t, AsyncTransferContext& context)
            {
                context.pause(true);
            }
        );
        ASSERT_TRUE(serverStartResult->command("holdRequests", {{"name", "OPEN"}}));
        auto paused = startCopies(*sftp, operations);
        ASSERT_EQ(serverStartResult->query("waitForHeldRequests", {{"count", 1}}), 1);
        for (auto& copy : paused)
            copy.context->pause(true);
        ASSERT_TRUE(serverStartResult->command("holdRequests", nlohmann::json::object()));
        ASSERT_TRUE(serverStartResult->command("releaseRequests", nlohmann::json::object()));

        auto copy = startCopy(*sftp, copyOf("/home/test/file1.txt", "/home/test/copy"));
        EXPECT_EQ(copy.outcome(), Outcome::Completed);
        EXPECT_EQ(serverStartResult->query("copies")->size(), 1u);

        paused.push_back(std::move(neverStarted.front()));
        for (auto& resumed : paused)
            resumed.context->pause(false);
        for (auto& resumed : paused)
            EXPECT_EQ(resumed.outcome(), Outcome::Completed);
    }

    TEST_F(CopyChannelTests, ACanceledCopyLeavesNothingBehind)
    {
        // Stuck before the file exists, while it is copied, and at the very end.
        for (auto const* const stuckAt : {"OPEN", "copy-data", "CLOSE"})
        {
            CREATE_COPYING_SERVER_AND_SESSION();
            ASSERT_TRUE(serverStartResult->command("holdRequests", {{"name", stuckAt}}));
            auto copy = startCopy(*sftp, copyOf("/home/test/file1.txt", "/home/test/copy.txt"));
            ASSERT_EQ(serverStartResult->query("waitForHeldRequests", {{"count", 1}}), 1) << stuckAt;

            copy.context->cancel();
            EXPECT_EQ(copy.outcome(), Outcome::Canceled) << stuckAt;
            ASSERT_TRUE(serverStartResult->command("holdRequests", nlohmann::json::object()));
            ASSERT_TRUE(serverStartResult->command("releaseRequests", nlohmann::json::object()));

            ASSERT_EQ(serverStartResult->query("waitForRequests", {{"name", "REMOVE"}, {"count", 1}}), 1) << stuckAt;
            EXPECT_FALSE(remoteExists(*sftp, "/home/test/copy.txt")) << stuckAt;
            EXPECT_TRUE(remoteExists(*sftp, "/home/test/file1.txt")) << stuckAt;
        }
    }

    TEST_F(CopyChannelTests, ACopyThatIsCanceledBeforeItsTurnIsNeverSent)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        auto copies = startCopies(
            *sftp,
            {copyOf("/home/test/file1.txt", "/home/test/canceled"), copyOf("/home/test/file1.txt", "/home/test/copy")},
            [](std::size_t index, AsyncTransferContext& context)
            {
                if (index == 0u)
                    context.cancel();
            }
        );
        EXPECT_EQ(copies.back().outcome(), Outcome::Completed);
        EXPECT_EQ(serverStartResult->query("copies")->size(), 1u);
        EXPECT_FALSE(remoteExists(*sftp, "/home/test/canceled"));
    }

    TEST_F(CopyChannelTests, AnExistingDestinationStaysAsItIs)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        ASSERT_TRUE(serverStartResult->command("createFile", {{"path", "/home/test/taken"}, {"content", "mine"}}));

        auto copy = startCopy(*sftp, copyOf("/home/test/file1.txt", "/home/test/taken"));
        EXPECT_EQ(copy.outcome(), Outcome::Failed);
        EXPECT_EQ(readRemote(*sftp, "/home/test/taken"), "mine");
    }

    TEST_F(CopyChannelTests, AMissingSourceFailsWithoutLeavingAFile)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        auto copy = startCopy(*sftp, copyOf("/home/test/missing", "/home/test/copy"));
        EXPECT_EQ(copy.outcome(), Outcome::Failed);
        EXPECT_EQ(copy.errorKind(), ErrorKind::NoSuchFile);
        EXPECT_FALSE(remoteExists(*sftp, "/home/test/copy"));
    }

    TEST_F(CopyChannelTests, ACopyThatFailsInTheMiddleLeavesNoFile)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        constexpr auto size = 2u * CopyPieceLength::initial;
        ASSERT_TRUE(serverStartResult->command("createFile", {{"path", "/home/test/large"}, {"size", size}}));
        ASSERT_TRUE(serverStartResult->command("failCopiesAfter", {{"count", 1}}));

        auto copy = startCopy(*sftp, copyOf("/home/test/large", "/home/test/copy"));
        EXPECT_EQ(copy.outcome(), Outcome::Failed);
        EXPECT_EQ(copy.errorKind(), ErrorKind::Failure);
        EXPECT_FALSE(remoteExists(*sftp, "/home/test/copy"));
        EXPECT_TRUE(remoteExists(*sftp, "/home/test/large"));
    }

    TEST_F(CopyChannelTests, ACopyThatIsShorterThanItsSourceFails)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        ASSERT_TRUE(serverStartResult->command("shortenCopies", nlohmann::json::object()));

        auto copy = startCopy(*sftp, copyOf("/home/test/file1.txt", "/home/test/copy"));
        EXPECT_EQ(copy.outcome(), Outcome::Failed);
        EXPECT_EQ(copy.errorKind(), ErrorKind::Truncated);
        EXPECT_FALSE(remoteExists(*sftp, "/home/test/copy"));
    }

    TEST_F(CopyChannelTests, ASourceThatShrinksWhileItIsCopiedFails)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        ASSERT_TRUE(serverStartResult->command("holdRequests", {{"name", "copy-data"}}));
        auto copy = startCopy(*sftp, copyOf("/home/test/file1.txt", "/home/test/copy"));
        ASSERT_EQ(serverStartResult->query("waitForHeldRequests", {{"count", 1}}), 1);

        ASSERT_TRUE(serverStartResult->command("createFile", {{"path", "/home/test/file1.txt"}, {"content", "less"}}));
        ASSERT_TRUE(serverStartResult->command("releaseRequests", nlohmann::json::object()));
        EXPECT_EQ(copy.outcome(), Outcome::Failed);
        EXPECT_EQ(copy.errorKind(), ErrorKind::Truncated);
        EXPECT_FALSE(remoteExists(*sftp, "/home/test/copy"));
    }

    TEST_F(CopyChannelTests, WhatTheServerCouldNotWriteUntilTheCloseFailsTheCopy)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        ASSERT_TRUE(serverStartResult->command("failCloses", {{"count", 1}}));

        auto copy = startCopy(*sftp, copyOf("/home/test/file1.txt", "/home/test/copy"));
        EXPECT_EQ(copy.outcome(), Outcome::Failed);
        EXPECT_FALSE(remoteExists(*sftp, "/home/test/copy"));
    }

    TEST_F(CopyChannelTests, ARefusalOfThePermissionsFailsNoCopy)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        ASSERT_TRUE(serverStartResult->command("failSetAttributes", nlohmann::json::object()));

        auto copy = startCopy(*sftp, copyOf("/home/test/file1.txt", "/home/test/copy"));
        EXPECT_EQ(copy.outcome(), Outcome::Completed);
        EXPECT_EQ(readRemote(*sftp, "/home/test/copy"), "Fake file content");
    }

    TEST_F(CopyChannelTests, AServerWithoutCopyDataRefusesTheCopyAtOnce)
    {
        CREATE_SERVER_AND_JOINER(Sftp);
        auto [owner, sftp] = createSftpSession(serverStartResult->port);
        EXPECT_FALSE(sftp->capabilities().serverSideCopy);

        const auto copy = runLater(*sftp, copyOf("/home/test/file1.txt", "/home/test/copy"));
        ASSERT_FALSE(copy.has_value());
        EXPECT_EQ(copy.error().kind, ErrorKind::Unsupported);
        EXPECT_EQ(serverStartResult->query("openSftpSessions"), 1);
    }

    TEST_F(CopyChannelTests, ARefusedChannelFailsTheCopyAndTheNextOneTriesAgain)
    {
        for (auto const* const refusal : {"refuseSessionsAfter", "refuseSftpRequestsAfter"})
        {
            CREATE_COPYING_SERVER_AND_SESSION();
            EXPECT_TRUE(sftp->capabilities().serverSideCopy);
            ASSERT_TRUE(serverStartResult->command(refusal, {{"count", 0}}));
            auto refused = startCopy(*sftp, copyOf("/home/test/file1.txt", "/home/test/copy"));
            EXPECT_EQ(refused.outcome(), Outcome::Failed) << refusal;
            EXPECT_EQ(refused.errorKind(), ErrorKind::ConnectionLimit) << refusal;

            const auto listed = runLater(*sftp, RemoteIo::ListDirectory{.path = remote("/home/test")});
            EXPECT_TRUE(listed.has_value()) << refusal;

            ASSERT_TRUE(serverStartResult->command(refusal, nlohmann::json::object()));
            auto copy = startCopy(*sftp, copyOf("/home/test/file1.txt", "/home/test/copy"));
            EXPECT_EQ(copy.outcome(), Outcome::Completed) << refusal;
        }
    }

    TEST_F(CopyChannelTests, AWrongAnswerEndsTheChannelButNotTheSession)
    {
        for (const auto& [answer, kind] : std::vector<std::pair<std::string, ErrorKind>>{
                 {"unknownId", ErrorKind::ProtocolViolation},
                 {"wrongType", ErrorKind::ProtocolViolation},
                 {"truncated", ErrorKind::ProtocolViolation},
                 {"oversized", ErrorKind::ProtocolViolation},
                 {"endChannel", ErrorKind::Failure},
             })
        {
            CREATE_COPYING_SERVER_AND_SESSION();
            ASSERT_TRUE(serverStartResult->command("answerCopies", {{"with", answer}}));
            auto copy = startCopy(*sftp, copyOf("/home/test/file1.txt", "/home/test/copy"));
            EXPECT_EQ(copy.outcome(), Outcome::Failed) << answer;
            EXPECT_EQ(copy.errorKind(), kind) << answer;

            const auto listed = runLater(*sftp, RemoteIo::ListDirectory{.path = remote("/home/test")});
            EXPECT_TRUE(listed.has_value()) << answer;

            ASSERT_TRUE(serverStartResult->command("answerCopies", nlohmann::json::object()));
            auto next = startCopy(*sftp, copyOf("/home/test/file1.txt", "/home/test/next"));
            EXPECT_EQ(next.outcome(), Outcome::Completed) << answer;
        }
    }

    TEST_F(CopyChannelTests, ALostConnectionFailsEveryCopy)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        ASSERT_TRUE(serverStartResult->command("holdRequests", {{"name", "copy-data"}}));
        std::vector<RemoteIo::CopyFile> operations;
        for (std::size_t index = 0u; index < CopyChannel::maximumCopiesAtOnce + 1u; ++index)
            operations.push_back(copyOf("/home/test/file1.txt", fmt::format("/home/test/copy{}", index)));
        auto copies = startCopies(*sftp, operations);
        ASSERT_EQ(serverStartResult->query("waitForHeldRequests", {{"count", 1}}), 1);

        ASSERT_TRUE(serverStartResult->command("dropConnections", nlohmann::json::object()));
        for (auto& copy : copies)
        {
            EXPECT_EQ(copy.outcome(), Outcome::Failed);
            EXPECT_EQ(copy.errorKind(), ErrorKind::ConnectionLost);
        }
    }

    TEST_F(CopyChannelTests, ClosingTheSessionFailsTheCopies)
    {
        // Stuck while the channel is asked for its version, and in a copy.
        for (auto const* const stuckAt : {"STAT", "copy-data"})
        {
            CREATE_COPYING_SERVER_AND_SESSION();
            ASSERT_TRUE(serverStartResult->command("holdRequests", {{"name", stuckAt}}));
            auto copy = startCopy(*sftp, copyOf("/home/test/file1.txt", "/home/test/copy"));
            ASSERT_EQ(serverStartResult->query("waitForHeldRequests", {{"count", 1}}), 1) << stuckAt;

            EXPECT_TRUE(sftp->close());
            EXPECT_EQ(copy.outcome(), Outcome::Failed) << stuckAt;
            EXPECT_EQ(copy.errorKind(), ErrorKind::ConnectionLost) << stuckAt;
        }
    }

    TEST_F(CopyChannelTests, ClosingTheSessionRightAwayFailsTheCopy)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        auto copy = startCopy(*sftp, copyOf("/home/test/file1.txt", "/home/test/copy"));
        EXPECT_TRUE(sftp->close());
        EXPECT_NE(copy.outcome(), Outcome::Running);
    }

    TEST_F(CopyChannelTests, AServerThatStopsAnsweringFailsTheCopy)
    {
        CREATE_SERVER_AND_JOINER(Sftp);
        ASSERT_TRUE(serverStartResult->command("advertise", {{"name", "copy-data"}}));
        auto session = makePasswordTestSession(serverStartResult->port);
        ASSERT_TRUE(session.has_value()) << session.error();
        // A request of a copy gets ten times as long.
        ASSERT_EQ((*session)->setCallTimeout(300ms), SSH_OK);
        auto [owner, sftp] = startSftpSession(std::move(session).value());
        ASSERT_TRUE(serverStartResult->command("holdRequests", {{"name", "copy-data"}}));

        const auto started = std::chrono::steady_clock::now();
        auto copy = startCopy(*sftp, copyOf("/home/test/file1.txt", "/home/test/copy"));
        EXPECT_EQ(copy.outcome(), Outcome::Failed);
        EXPECT_EQ(copy.errorKind(), ErrorKind::TimedOut);
        EXPECT_GE(std::chrono::steady_clock::now() - started, 3s);
        EXPECT_TRUE(remoteExists(*sftp, "/home/test/file1.txt"));
    }

#undef CREATE_COPYING_SERVER_AND_SESSION
}
