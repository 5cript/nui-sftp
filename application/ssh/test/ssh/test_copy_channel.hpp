#pragma once

#include "test_sftp_file_system.hpp"

#include <remote_io/async/copy_context.hpp>
#include <ssh/async/copy_piece_length.hpp>
#include <ssh/copy_channel.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <thread>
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
            std::shared_ptr<RemoteIo::CopyContext> context{};
            /** @brief Ready once the first bytes were copied, or the copy ended. */
            std::future<void> moved{};
            std::future<void> ended{};
            /** @brief Ready once the server does nothing more for the copy. */
            std::future<void> settled{};

            /**
             * @brief How the copy ended, still running when it did not in time.
             */
            Outcome outcome(std::chrono::seconds patience = replyTimeout)
            {
                std::ignore = ended.wait_for(patience);
                return context->outcome();
            }

            bool settles()
            {
                return settled.wait_for(replyTimeout) == std::future_status::ready;
            }

            ErrorKind errorKind() const
            {
                const auto error = context->error();
                return error ? error->kind : ErrorKind::None;
            }
        };

        static RemoteIo::CopyRemoteFile copyOf(std::string_view source, std::string_view destination)
        {
            return RemoteIo::CopyRemoteFile{.source = remote(source), .destination = remote(destination)};
        }

        /**
         * @brief A copy under a temporary name that is moved to @p finalPlace.
         */
        static RemoteIo::CopyRemoteFile copyVia(
            std::string_view source,
            std::string_view temporary,
            std::string_view finalPlace,
            bool mayReplace = false
        )
        {
            auto operation = copyOf(source, temporary);
            operation.finalPlace = {.path = remote(finalPlace), .mayReplace = mayReplace};
            return operation;
        }

        /**
         * @brief Starts all of @p operations in one task and calls @p prepare with each before its first turn.
         * @param told Called with each copy whenever its observer is.
         */
        static std::vector<RunningCopy> startCopies(
            SftpSession& sftp,
            std::vector<RemoteIo::CopyRemoteFile> operations,
            std::function<void(std::size_t index, AsyncTransferContext&)> prepare = {},
            std::function<void(RemoteIo::CopyContext&)> told = {}
        )
        {
            using Started = std::expected<std::vector<RunningCopy>, RemoteIo::RemoteError>;
            auto future = sftp.performPromise(
                [&sftp, operations = std::move(operations), prepare = std::move(prepare), told = std::move(told)]()
                    -> Started
                {
                    std::vector<RunningCopy> copies;
                    for (auto const& operation : operations)
                    {
                        auto context = sftp.inStrand(operation);
                        if (!context)
                            return std::unexpected(std::move(context).error());
                        copies.push_back(observed(*std::move(context), told));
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

        /**
         * @brief Lets the server go on after holdRequests.
         */
        static void releaseHeldRequests(NodeProcessResult& server)
        {
            ASSERT_TRUE(server.command("holdRequests", nlohmann::json::object()));
            ASSERT_TRUE(server.command("releaseRequests", nlohmann::json::object()));
        }

        static RunningCopy startCopy(SftpSession& sftp, RemoteIo::CopyRemoteFile operation)
        {
            return std::move(startCopies(sftp, {std::move(operation)}).front());
        }

        /**
         * @brief Waits until the processing thread went through everything it was given.
         */
        static void letTheThreadCatchUp(SftpSession& sftp)
        {
            for (int cycle = 0; cycle < 3; ++cycle)
                std::ignore =
                    sftp.performPromise(
                            []()
                            {
                                return true;
                            }
                    ).wait_for(replyTimeout);
        }

      private:
        static RunningCopy
        observed(std::shared_ptr<RemoteIo::CopyContext> context, std::function<void(RemoteIo::CopyContext&)> told)
        {
            struct Signals
            {
                std::promise<void> moved{};
                std::promise<void> ended{};
                std::promise<void> settled{};
                std::atomic_bool toldMoved{false};
                std::atomic_bool toldEnded{false};
                std::atomic_bool toldSettled{false};
            };
            const auto signals = std::make_shared<Signals>();
            context->observe(
                [signals, weakContext = std::weak_ptr{context}, told = std::move(told)]()
                {
                    const auto context = weakContext.lock();
                    if (!context)
                        return;
                    if (!signals->toldMoved.exchange(true))
                        signals->moved.set_value();
                    if (context->hasEnded() && !signals->toldEnded.exchange(true))
                        signals->ended.set_value();
                    if (context->settled() && !signals->toldSettled.exchange(true))
                        signals->settled.set_value();
                    if (told)
                        told(*context);
                }
            );
            return RunningCopy{
                .context = std::move(context),
                .moved = signals->moved.get_future(),
                .ended = signals->ended.get_future(),
                .settled = signals->settled.get_future(),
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
        ASSERT_EQ(copy.outcome(), Outcome::Completed)
            << copy.context->error().value_or(RemoteIo::RemoteError{}).toString();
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
        std::vector<RemoteIo::CopyRemoteFile> operations;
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
        std::vector<RemoteIo::CopyRemoteFile> operations;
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
        EXPECT_TRUE(copies.front().settles());
        EXPECT_EQ(serverStartResult->query("copies")->size(), 1u);
        EXPECT_FALSE(remoteExists(*sftp, "/home/test/canceled"));
    }

    TEST_F(CopyChannelTests, AnExistingDestinationStaysAsItIs)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        ASSERT_TRUE(serverStartResult->command("createFile", {{"path", "/home/test/taken"}, {"content", "mine"}}));

        auto copy = startCopy(*sftp, copyOf("/home/test/file1.txt", "/home/test/taken"));
        EXPECT_EQ(copy.outcome(), Outcome::Failed);
        EXPECT_EQ(copy.errorKind(), ErrorKind::AlreadyExists);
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
        for (
            const auto& [answer, kind] : std::vector<std::pair<std::string, ErrorKind>>{
                {"unknownId", ErrorKind::ProtocolViolation},
                {"wrongType", ErrorKind::ProtocolViolation},
                {"truncated", ErrorKind::ProtocolViolation},
                {"oversized", ErrorKind::ProtocolViolation},
                {"endChannel", ErrorKind::Failure},
            }
        )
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
        std::vector<RemoteIo::CopyRemoteFile> operations;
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

    TEST_F(CopyChannelTests, ACanceledCopyRemovesNoFileOfTheNextOne)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        ASSERT_TRUE(serverStartResult->command("holdRequests", {{"name", "copy-data"}}));
        auto canceled = startCopy(*sftp, copyOf("/home/test/file1.txt", "/home/test/copy"));
        ASSERT_EQ(serverStartResult->query("waitForHeldRequests", {{"count", 1}}), 1);
        canceled.context->cancel();

        ASSERT_TRUE(runLater(*sftp, RemoteIo::RemoveFile{.path = remote("/home/test/copy")}).has_value());
        auto next = startCopy(*sftp, copyOf("/home/test/file1.txt", "/home/test/copy"));
        letTheThreadCatchUp(*sftp);
        releaseHeldRequests(*serverStartResult);

        EXPECT_EQ(next.outcome(), Outcome::Completed);
        ASSERT_TRUE(canceled.settles());
        EXPECT_EQ(readRemote(*sftp, "/home/test/copy"), "Fake file content");
    }

    TEST_F(CopyChannelTests, ASecondCopyToTheSamePlaceLeavesTheRunningOneAlone)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        ASSERT_TRUE(serverStartResult->command("holdRequests", {{"name", "copy-data"}}));
        auto running = startCopy(*sftp, copyOf("/home/test/file1.txt", "/home/test/copy"));
        ASSERT_EQ(serverStartResult->query("waitForHeldRequests", {{"count", 1}}), 1);

        // Does not wait for the first one, which may be paused for long.
        auto second = startCopy(*sftp, copyOf("/home/test/file1.txt", "/home/test/copy"));
        EXPECT_EQ(second.outcome(), Outcome::Failed);
        EXPECT_EQ(second.errorKind(), ErrorKind::AlreadyExists);
        EXPECT_TRUE(second.settles());

        releaseHeldRequests(*serverStartResult);
        EXPECT_EQ(running.outcome(), Outcome::Completed);
        EXPECT_EQ(readRemote(*sftp, "/home/test/copy"), "Fake file content");
    }

    TEST_F(CopyChannelTests, ACanceledCopySettlesOnceItsFileIsGone)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        ASSERT_TRUE(serverStartResult->command("holdRequests", {{"name", "copy-data"}}));
        auto copy = startCopy(*sftp, copyOf("/home/test/file1.txt", "/home/test/copy"));
        ASSERT_EQ(serverStartResult->query("waitForHeldRequests", {{"count", 1}}), 1);

        copy.context->cancel();
        letTheThreadCatchUp(*sftp);
        EXPECT_FALSE(copy.context->settled());

        releaseHeldRequests(*serverStartResult);
        ASSERT_TRUE(copy.settles());
        EXPECT_FALSE(remoteExists(*sftp, "/home/test/copy"));
    }

    TEST_F(CopyChannelTests, LargeFilesShareTheServerInsteadOfQueuingAllTheirPieces)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        constexpr std::size_t count = 4u;
        ASSERT_TRUE(serverStartResult->command(
            "createFile", {{"path", "/home/test/large"}, {"size", 3u * CopyPieceLength::initial}}
        ));
        ASSERT_TRUE(serverStartResult->command("resetRequestCounts", nlohmann::json::object()));
        ASSERT_TRUE(serverStartResult->command("holdRequests", {{"name", "STAT"}}));
        std::vector<RemoteIo::CopyRemoteFile> operations;
        for (std::size_t index = 0u; index < count; ++index)
            operations.push_back(copyOf("/home/test/large", fmt::format("/home/test/copy{}", index)));
        operations.push_back(copyOf("/home/test/file1.txt", "/home/test/small"));
        auto copies = startCopies(*sftp, operations);
        ASSERT_EQ(serverStartResult->query("waitForHeldRequests", {{"count", 1}}), 1);
        // All files are open before the first piece.
        ASSERT_EQ(
            serverStartResult->query("waitForRequests", {{"name", "OPEN"}, {"count", 2u * (count + 1u)}}),
            2u * (count + 1u)
        );
        ASSERT_TRUE(serverStartResult->command("holdRequests", {{"name", "copy-data"}}));
        ASSERT_TRUE(serverStartResult->command("releaseRequests", nlohmann::json::object()));
        ASSERT_EQ(serverStartResult->query("waitForHeldRequests", {{"count", 2}}), 2);

        // Whatever was sent before this answer has reached the server.
        letTheThreadCatchUp(*sftp);
        EXPECT_TRUE(runLater(*sftp, RemoteIo::ListDirectory{.path = remote("/home/test")}).has_value());
        const auto pieces = serverStartResult->query("waitForRequests", {{"name", "EXTENDED"}, {"count", 1}});
        ASSERT_TRUE(pieces.has_value());
        // Two of large files, and the small one that has not to wait for them.
        EXPECT_LE(pieces->get<std::size_t>(), 3u);

        releaseHeldRequests(*serverStartResult);
        for (auto& copy : copies)
            EXPECT_EQ(copy.outcome(), Outcome::Completed);
        const auto done = serverStartResult->query("copies")->get<std::vector<nlohmann::json>>();
        const auto small = std::ranges::find(done, nlohmann::json{{"offset", 0}, {"length", 17}});
        EXPECT_LE(small - done.begin(), 2);
        // The large ones take turns.
        const auto secondPiece = std::ranges::find_if(
            done,
            [](auto const& piece)
            {
                return piece.at("offset") != 0;
            }
        );
        EXPECT_EQ(secondPiece - done.begin(), static_cast<std::ptrdiff_t>(count + 1u));
    }

    TEST_F(CopyChannelTests, ALargePieceThatDoesNotFitIsNotOvertakenByOneThatDoes)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        // Two of the first leave a gap that is too small for a piece of the third, but not for the last.
        const std::vector<std::uint64_t> sizes{3u * mebibyte, 3u * mebibyte, 12u * mebibyte, 2u * mebibyte};
        static_assert(CopyChannel::piecesAtOnce * CopyPieceLength::initial == 8u * mebibyte);
        std::vector<RemoteIo::CopyRemoteFile> operations;
        for (std::size_t index = 0u; index < sizes.size(); ++index)
        {
            const auto source = fmt::format("/home/test/source{}", index);
            ASSERT_TRUE(serverStartResult->command("createFile", {{"path", source}, {"size", sizes[index]}}));
            operations.push_back(copyOf(source, fmt::format("/home/test/copy{}", index)));
        }
        ASSERT_TRUE(serverStartResult->command("resetRequestCounts", nlohmann::json::object()));
        ASSERT_TRUE(serverStartResult->command("holdRequests", {{"name", "STAT"}}));
        auto copies = startCopies(*sftp, operations);
        // All files are open before the first piece.
        const auto opens = 2u * sizes.size();
        ASSERT_EQ(serverStartResult->query("waitForRequests", {{"name", "OPEN"}, {"count", opens}}), opens);
        ASSERT_TRUE(serverStartResult->command("holdRequests", {{"name", "copy-data"}}));
        ASSERT_TRUE(serverStartResult->command("releaseRequests", nlohmann::json::object()));
        ASSERT_EQ(serverStartResult->query("waitForHeldRequests", {{"count", 2}}), 2);

        // Whatever was sent before this answer has reached the server.
        letTheThreadCatchUp(*sftp);
        EXPECT_TRUE(runLater(*sftp, RemoteIo::ListDirectory{.path = remote("/home/test")}).has_value());
        EXPECT_EQ(serverStartResult->query("waitForRequests", {{"name", "EXTENDED"}, {"count", 1}}), 2);

        releaseHeldRequests(*serverStartResult);
        for (auto& copy : copies)
            EXPECT_EQ(copy.outcome(), Outcome::Completed);
    }

    TEST_F(CopyChannelTests, ACopyThatIsCanceledInTheTurnItIsDoneSettles)
    {
        for (const bool closes : {false, true})
        {
            CREATE_COPYING_SERVER_AND_SESSION();
            ASSERT_TRUE(serverStartResult->command("holdRequests", {{"name", "CLOSE"}}));
            // The observer of the one that is done first cancels the other one.
            std::vector<AsyncTransferContext*> contexts;
            bool isFirst = true;
            auto copies = startCopies(
                *sftp,
                {copyOf("/home/test/file1.txt", "/home/test/copy0"),
                    copyOf("/home/test/file1.txt", "/home/test/copy1")},
                [&contexts](std::size_t, AsyncTransferContext& context)
                {
                    contexts.push_back(&context);
                },
                [&](RemoteIo::CopyContext& context)
                {
                    if (!context.hasEnded() || !std::exchange(isFirst, false))
                        return;
                    for (auto* const other : contexts)
                        other->cancel();
                    if (closes)
                        sftp->close();
                }
            );
            // Both wait for the answers to their last requests, which the thread finds in the same turn.
            ASSERT_EQ(serverStartResult->query("waitForRequests", {{"name", "CLOSE"}, {"count", 4}}), 4);
            auto released = sftp->performPromise(
                [&serverStartResult, &sftp]()
                {
                    releaseHeldRequests(*serverStartResult);
                    // Waiting for this answer reads all those the server sent before.
                    return sftp->inStrand(RemoteIo::Lstat{.path = remote("/home/test/copy1")}).has_value();
                }
            );
            ASSERT_EQ(released.wait_for(replyTimeout), std::future_status::ready);
            EXPECT_TRUE(released.get());

            EXPECT_TRUE(copies.front().settles()) << closes;
            EXPECT_TRUE(copies.back().settles()) << closes;
            EXPECT_EQ(copies.front().context->outcome(), Outcome::Completed) << closes;
            EXPECT_EQ(copies.back().context->outcome(), Outcome::Canceled) << closes;
            if (!closes)
                EXPECT_FALSE(remoteExists(*sftp, "/home/test/copy1"));
        }
    }

    TEST_F(CopyChannelTests, ADirectoryIsNoSource)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        ASSERT_TRUE(runLater(*sftp, RemoteIo::CreateNewDirectory{.path = remote("/home/test/directory")}).has_value());
        auto copy = startCopy(*sftp, copyOf("/home/test/directory", "/home/test/copy"));
        EXPECT_EQ(copy.outcome(), Outcome::Failed);
        EXPECT_FALSE(remoteExists(*sftp, "/home/test/copy"));
    }

    TEST_F(CopyChannelTests, AChannelThatOpensTooLateIsUsedByTheNextCopy)
    {
        CREATE_SERVER_AND_JOINER(Sftp);
        ASSERT_TRUE(serverStartResult->command("advertise", {{"name", "copy-data"}}));
        auto session = makePasswordTestSession(serverStartResult->port);
        ASSERT_TRUE(session.has_value()) << session.error();
        ASSERT_EQ((*session)->setCallTimeout(300ms), SSH_OK);
        auto [owner, sftp] = startSftpSession(std::move(session).value());
        ASSERT_TRUE(serverStartResult->command("holdSessions", nlohmann::json::object()));

        for (int attempt = 0; attempt < 3; ++attempt)
        {
            auto copy = startCopy(*sftp, copyOf("/home/test/file1.txt", "/home/test/copy"));
            EXPECT_EQ(copy.outcome(), Outcome::Failed);
            EXPECT_EQ(copy.errorKind(), ErrorKind::TimedOut);
            EXPECT_TRUE(copy.settles());
        }

        ASSERT_TRUE(serverStartResult->command("releaseSessions", nlohmann::json::object()));
        auto copy = startCopy(*sftp, copyOf("/home/test/file1.txt", "/home/test/copy"));
        EXPECT_EQ(copy.outcome(), Outcome::Completed);
        // Every further one would count for the server's limit until the connection ends.
        EXPECT_EQ(serverStartResult->query("openSftpSessions"), 2);
        EXPECT_EQ(serverStartResult->query("openSessions"), serverStartResult->query("openSftpSessions"));
    }

    TEST_F(CopyChannelTests, ABusyThreadUsesUpNoTimeOfTheServer)
    {
        CREATE_SERVER_AND_JOINER(Sftp);
        ASSERT_TRUE(serverStartResult->command("advertise", {{"name", "copy-data"}}));
        auto session = makePasswordTestSession(serverStartResult->port);
        ASSERT_TRUE(session.has_value()) << session.error();
        constexpr auto callTimeout = 300ms;
        ASSERT_EQ((*session)->setCallTimeout(callTimeout), SSH_OK);
        auto [owner, sftp] = startSftpSession(std::move(session).value());

        auto copies = startCopies(
            *sftp,
            {copyOf("/home/test/file1.txt", "/home/test/copy")},
            [callTimeout](std::size_t, AsyncTransferContext&)
            {
                std::this_thread::sleep_for(2 * callTimeout);
            }
        );
        EXPECT_EQ(copies.front().outcome(), Outcome::Completed);
    }

    TEST_F(CopyChannelTests, AnObserverMayCloseTheSession)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        ASSERT_TRUE(serverStartResult->command("holdRequests", {{"name", "copy-data"}}));
        std::vector<RemoteIo::CopyRemoteFile> operations;
        for (int index = 0; index < 10; ++index)
            operations.push_back(copyOf("/home/test/file1.txt", fmt::format("/home/test/copy{}", index)));
        auto copies = startCopies(
            *sftp,
            operations,
            {},
            [&sftp](RemoteIo::CopyContext&)
            {
                sftp->close();
            }
        );
        ASSERT_EQ(serverStartResult->query("waitForHeldRequests", {{"count", 1}}), 1);

        releaseHeldRequests(*serverStartResult);
        for (auto& copy : copies)
        {
            EXPECT_NE(copy.outcome(), Outcome::Running);
            EXPECT_TRUE(copy.settles());
        }
    }

    TEST_F(CopyChannelTests, AnObserverMayStartTheNextCopy)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        std::promise<RemoteIo::OperationResult<RemoteIo::CopyRemoteFile>> started;
        std::atomic_bool startedOnce{false};
        auto copies = startCopies(
            *sftp,
            {copyOf("/home/test/file1.txt", "/home/test/first")},
            {},
            [&](RemoteIo::CopyContext& context)
            {
                if (context.settled() && !startedOnce.exchange(true))
                    started.set_value(sftp->inStrand(copyOf("/home/test/first", "/home/test/second")));
            }
        );
        auto next = started.get_future();
        ASSERT_EQ(next.wait_for(replyTimeout), std::future_status::ready);
        ASSERT_TRUE(next.get().has_value());
        ASSERT_EQ(serverStartResult->query("waitForRequests", {{"name", "CLOSE"}, {"count", 4}}), 4);
        EXPECT_EQ(readRemote(*sftp, "/home/test/second"), "Fake file content");
    }

    TEST_F(CopyChannelTests, ACopyThatIsDoneWhenTheChannelEndsIsCompleted)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        // The files of the copy are both closed.
        ASSERT_TRUE(serverStartResult->command("endChannelAfterCloses", {{"count", 2}}));
        ASSERT_TRUE(serverStartResult->command("holdRequests", {{"name", "CLOSE"}}));
        auto copy = startCopy(*sftp, copyOf("/home/test/file1.txt", "/home/test/copy"));
        ASSERT_EQ(serverStartResult->query("waitForHeldRequests", {{"count", 1}}), 1);
        // The thread finds the last answers and the end of the channel in the same turn.
        auto released = sftp->performPromise(
            [&serverStartResult]()
            {
                releaseHeldRequests(*serverStartResult);
                // The server sent both before it answers this.
                return serverStartResult->query("waitForRequests", {{"name", "CLOSE"}, {"count", 2}}) == 2;
            }
        );
        ASSERT_EQ(released.wait_for(replyTimeout), std::future_status::ready);
        EXPECT_TRUE(released.get());
        EXPECT_EQ(copy.outcome(), Outcome::Completed);
        EXPECT_TRUE(copy.settles());
        EXPECT_EQ(readRemote(*sftp, "/home/test/copy"), "Fake file content");
    }

    TEST_F(CopyChannelTests, ACompleteCopyIsMovedToItsFinalPlace)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        auto operation = copyVia("/home/test/file1.txt", "/home/test/temporary", "/home/test/copy");
        operation.permissions = std::filesystem::perms::owner_all;
        auto copy = startCopy(*sftp, operation);
        ASSERT_EQ(copy.outcome(), Outcome::Completed)
            << copy.context->error().value_or(RemoteIo::RemoteError{}).toString();
        ASSERT_TRUE(copy.settles());
        EXPECT_TRUE(copy.context->arrived());
        EXPECT_EQ(readRemote(*sftp, "/home/test/copy"), "Fake file content");
        EXPECT_FALSE(remoteExists(*sftp, "/home/test/temporary"));
        EXPECT_EQ(serverStartResult->query("modeAndTimeOf", {{"path", "/home/test/copy"}})->at("mode"), 0700);
    }

    TEST_F(CopyChannelTests, ManyCopiesAreMovedAtOnce)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        constexpr std::size_t count = CopyChannel::maximumCopiesAtOnce;
        ASSERT_TRUE(serverStartResult->command("resetRequestCounts", nlohmann::json::object()));
        ASSERT_TRUE(serverStartResult->command("holdRequests", {{"name", "RENAME"}}));
        std::vector<RemoteIo::CopyRemoteFile> operations;
        for (std::size_t index = 0u; index < count; ++index)
            operations.push_back(copyVia(
                "/home/test/file1.txt",
                fmt::format("/home/test/temporary{}", index),
                fmt::format("/home/test/copy{}", index)
            ));
        auto copies = startCopies(*sftp, operations);
        // None is answered yet.
        EXPECT_EQ(serverStartResult->query("waitForRequests", {{"name", "RENAME"}, {"count", count}}), count);

        releaseHeldRequests(*serverStartResult);
        for (auto& copy : copies)
            ASSERT_EQ(copy.outcome(), Outcome::Completed);
        for (std::size_t index = 0u; index < count; ++index)
            EXPECT_TRUE(remoteExists(*sftp, fmt::format("/home/test/copy{}", index))) << index;
    }

    TEST_F(CopyChannelTests, ATakenFinalPlaceIsNoticedBeforeAnythingIsCopied)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        ASSERT_TRUE(serverStartResult->command("createFile", {{"path", "/home/test/taken"}, {"content", "mine"}}));
        auto copy = startCopy(*sftp, copyVia("/home/test/file1.txt", "/home/test/temporary", "/home/test/taken"));
        EXPECT_EQ(copy.outcome(), Outcome::Failed);
        EXPECT_EQ(copy.errorKind(), ErrorKind::AlreadyExists);
        ASSERT_TRUE(copy.settles());
        EXPECT_FALSE(copy.context->arrived());
        EXPECT_TRUE(serverStartResult->query("copies")->empty());
        EXPECT_EQ(readRemote(*sftp, "/home/test/taken"), "mine");
        EXPECT_FALSE(remoteExists(*sftp, "/home/test/temporary"));
    }

    TEST_F(CopyChannelTests, AFinalPlaceThatIsTakenMeanwhileStaysAsItIs)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        ASSERT_TRUE(serverStartResult->command("holdRequests", {{"name", "copy-data"}}));
        auto copy = startCopy(*sftp, copyVia("/home/test/file1.txt", "/home/test/temporary", "/home/test/taken"));
        ASSERT_EQ(serverStartResult->query("waitForHeldRequests", {{"count", 1}}), 1);
        ASSERT_TRUE(serverStartResult->command("createFile", {{"path", "/home/test/taken"}, {"content", "mine"}}));
        ASSERT_TRUE(serverStartResult->command("resetRequestCounts", nlohmann::json::object()));

        releaseHeldRequests(*serverStartResult);
        EXPECT_EQ(copy.outcome(), Outcome::Failed);
        EXPECT_EQ(copy.errorKind(), ErrorKind::AlreadyExists);
        ASSERT_TRUE(copy.settles());
        // Not every server refuses to rename to a taken name.
        EXPECT_EQ(serverStartResult->query("requestCounts")->value("RENAME", 0), 0);
        EXPECT_EQ(readRemote(*sftp, "/home/test/taken"), "mine");
        EXPECT_FALSE(remoteExists(*sftp, "/home/test/temporary"));
    }

    TEST_F(CopyChannelTests, AFileIsReplacedInOneStepWhereThatIsAllowed)
    {
        CREATE_SERVER_AND_JOINER(Sftp);
        ASSERT_TRUE(serverStartResult->command("advertise", {{"name", "copy-data"}}));
        ASSERT_TRUE(serverStartResult->command("advertise", {{"name", "posix-rename@openssh.com"}}));
        auto [owner, sftp] = createSftpSession(serverStartResult->port);
        ASSERT_TRUE(serverStartResult->command("createFile", {{"path", "/home/test/taken"}, {"content", "old"}}));
        ASSERT_TRUE(serverStartResult->command("createDirectory", {{"path", "/home/test/directory"}}));

        auto replacing =
            startCopy(*sftp, copyVia("/home/test/file1.txt", "/home/test/temporary", "/home/test/taken", true));
        EXPECT_EQ(replacing.outcome(), Outcome::Completed);
        EXPECT_EQ(readRemote(*sftp, "/home/test/taken"), "Fake file content");

        auto refused =
            startCopy(*sftp, copyVia("/home/test/file1.txt", "/home/test/temporary", "/home/test/directory", true));
        EXPECT_EQ(refused.outcome(), Outcome::Failed);
        EXPECT_NE(refused.context->error()->message.find("is a directory"), std::string::npos);
        ASSERT_TRUE(refused.settles());
        EXPECT_FALSE(remoteExists(*sftp, "/home/test/temporary"));
        EXPECT_EQ(serverStartResult->query("copies")->size(), 1u);
    }

    TEST_F(CopyChannelTests, AServerThatCannotReplaceInOneStepRefusesTheCopyAtOnce)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        const auto copy =
            runLater(*sftp, copyVia("/home/test/file1.txt", "/home/test/temporary", "/home/test/copy", true));
        ASSERT_FALSE(copy.has_value());
        EXPECT_EQ(copy.error().kind, ErrorKind::Unsupported);
    }

    TEST_F(CopyChannelTests, ARefusedMoveFailsTheCopyAndLeavesNothing)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        ASSERT_TRUE(serverStartResult->command("failRenames", nlohmann::json::object()));
        auto copy = startCopy(*sftp, copyVia("/home/test/file1.txt", "/home/test/temporary", "/home/test/copy"));
        EXPECT_EQ(copy.outcome(), Outcome::Failed);
        EXPECT_EQ(copy.errorKind(), ErrorKind::Failure);
        ASSERT_TRUE(copy.settles());
        EXPECT_FALSE(copy.context->arrived());
        EXPECT_FALSE(remoteExists(*sftp, "/home/test/temporary"));
        EXPECT_FALSE(remoteExists(*sftp, "/home/test/copy"));
    }

    TEST_F(CopyChannelTests, ACopyThatIsCanceledBeforeItsMoveNeverArrives)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        ASSERT_TRUE(serverStartResult->command("holdRequests", {{"name", "CLOSE"}}));
        auto copy = startCopy(*sftp, copyVia("/home/test/file1.txt", "/home/test/temporary", "/home/test/copy"));
        ASSERT_EQ(serverStartResult->query("waitForHeldRequests", {{"count", 1}}), 1);
        copy.context->cancel();

        releaseHeldRequests(*serverStartResult);
        ASSERT_TRUE(copy.settles());
        EXPECT_FALSE(copy.context->arrived());
        EXPECT_FALSE(remoteExists(*sftp, "/home/test/temporary"));
        EXPECT_FALSE(remoteExists(*sftp, "/home/test/copy"));
    }

    TEST_F(CopyChannelTests, ACopyThatIsCanceledWhileItIsMovedArrivesNonetheless)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        ASSERT_TRUE(serverStartResult->command("resetRequestCounts", nlohmann::json::object()));
        ASSERT_TRUE(serverStartResult->command("holdRequests", {{"name", "RENAME"}}));
        auto copy = startCopy(*sftp, copyVia("/home/test/file1.txt", "/home/test/temporary", "/home/test/copy"));
        ASSERT_EQ(serverStartResult->query("waitForHeldRequests", {{"count", 1}}), 1);
        copy.context->cancel();
        letTheThreadCatchUp(*sftp);
        EXPECT_FALSE(copy.context->settled());

        releaseHeldRequests(*serverStartResult);
        ASSERT_TRUE(copy.settles());
        EXPECT_EQ(copy.context->outcome(), Outcome::Canceled);
        EXPECT_TRUE(copy.context->arrived());
        EXPECT_EQ(readRemote(*sftp, "/home/test/copy"), "Fake file content");
        EXPECT_FALSE(remoteExists(*sftp, "/home/test/temporary"));
        // Nothing may remove the file at its final place.
        EXPECT_EQ(serverStartResult->query("requestCounts")->value("REMOVE", 0), 0);
    }

    TEST_F(CopyChannelTests, ACopyThatWasNotMovedWhenTheChannelEndsIsNotCompleted)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        ASSERT_TRUE(serverStartResult->command("endChannelAfterCloses", {{"count", 2}}));
        // One that is on its way when the channel ends may be done or not.
        ASSERT_TRUE(serverStartResult->command("holdRequests", {{"name", "RENAME"}}));
        auto copy = startCopy(*sftp, copyVia("/home/test/file1.txt", "/home/test/temporary", "/home/test/copy"));
        EXPECT_EQ(copy.outcome(), Outcome::Failed);
        ASSERT_TRUE(copy.settles());
        EXPECT_FALSE(copy.context->arrived());
        EXPECT_FALSE(remoteExists(*sftp, "/home/test/copy"));
        EXPECT_TRUE(copy.context->begun());
        EXPECT_TRUE(copy.context->leftBehind());
        EXPECT_TRUE(remoteExists(*sftp, "/home/test/temporary"));
    }

    TEST_F(CopyChannelTests, CopiesThatHadNoTurnWhenTheChannelEndsHaveNotBegun)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        constexpr std::size_t count = CopyChannel::maximumCopiesAtOnce;
        ASSERT_TRUE(serverStartResult->command("endChannelAfterCloses", {{"count", 1}}));
        std::vector<RemoteIo::CopyRemoteFile> operations;
        for (std::size_t index = 0u; index < 2u * count; ++index)
            operations.push_back(copyOf("/home/test/file1.txt", fmt::format("/home/test/copy{}", index)));
        auto copies = startCopies(*sftp, operations);
        for (std::size_t index = 0u; index < copies.size(); ++index)
        {
            std::ignore = copies[index].outcome();
            ASSERT_TRUE(copies[index].settles());
        }
        EXPECT_TRUE(copies.front().context->begun());
        EXPECT_EQ(copies.back().outcome(), Outcome::Failed);
        EXPECT_FALSE(copies.back().context->begun());
        EXPECT_FALSE(copies.back().context->leftBehind());
        EXPECT_FALSE(remoteExists(*sftp, fmt::format("/home/test/copy{}", copies.size() - 1u)));
    }

    TEST_F(CopyChannelTests, CopiesGoOnWhileTheKeysAreExchanged)
    {
        CREATE_COPYING_SERVER_AND_SESSION();
        constexpr std::size_t count = 4u * CopyChannel::maximumCopiesAtOnce;
        std::vector<RemoteIo::CopyRemoteFile> operations;
        for (std::size_t index = 0u; index < count; ++index)
            operations.push_back(copyOf("/home/test/file1.txt", fmt::format("/home/test/copy{}", index)));

        auto copies = startCopies(*sftp, operations);
        for (int exchange = 0; exchange < 3; ++exchange)
            EXPECT_TRUE(serverStartResult->command("exchangeKeys", nlohmann::json::object()));
        for (auto& copy : copies)
            ASSERT_EQ(copy.outcome(), Outcome::Completed);
    }

#undef CREATE_COPYING_SERVER_AND_SESSION
}
