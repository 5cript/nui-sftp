#pragma once

#include "test_operation_queue_batches.hpp"
#include <backend/sftp/unfinished_operations.hpp>
#include <utility/temporary_directory.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

extern std::filesystem::path temporaryRoot;

namespace Test
{
    class UnfinishedOperationsTests : public ::testing::Test
    {
      protected:
        using State = SharedData::UnfinishedState;
        using PartialFiles = SharedData::PartialFilesOnCancel;

        std::filesystem::path makePartialFile()
        {
            const auto partialFile = root_.path() / "file.bin.filepart";
            std::ofstream{partialFile} << "part";
            return partialFile;
        }

        Utility::TemporaryDirectory root_{temporaryRoot, true};
        UnfinishedOperations operations_{};
        Ids::OperationId id_{Ids::generateOperationId()};
        std::vector<Paths::RemotePath> onServer_{Paths::RemotePath::make("/home/test/file.bin.filepart").value()};
    };

    TEST(UnfinishedOperationTests, OnlyDeletesNeedTheUserAfterALoss)
    {
        const auto isDelete = [](KeptContinuation continuation)
        {
            return UnfinishedOperation{.continuation = std::move(continuation)}.isDelete();
        };
        EXPECT_TRUE(isDelete(InterruptedDelete{}));
        EXPECT_TRUE(isDelete(BulkResumeEntry{.request = SharedData::BulkDeleteRequest{}}));
        EXPECT_FALSE(isDelete(BulkResumeEntry{.request = SharedData::BulkUploadRequest{}}));
        EXPECT_FALSE(isDelete(BulkResumeEntry{.request = SharedData::BulkDownloadRequest{}}));
        EXPECT_FALSE(isDelete(KeptSingleTransfer{}));
        EXPECT_FALSE(isDelete(InterruptedRename{}));
        EXPECT_FALSE(UnfinishedOperation{}.isDelete());
    }

    TEST_F(UnfinishedOperationsTests, ACancelDeletesTheLocalPartialFilesAtOnce)
    {
        const auto partialFile = makePartialFile();
        operations_.store(
            id_,
            {.partialFiles = {.local = {partialFile}}, .continuation = KeptSingleTransfer{}},
            State::Interrupted
        );

        EXPECT_EQ(operations_.cancel(id_, PartialFiles::Deleted), State::None);

        EXPECT_FALSE(std::filesystem::exists(partialFile));
        EXPECT_EQ(operations_.size(), 0u);
    }

    TEST_F(UnfinishedOperationsTests, PartialFilesOnTheServerStayDueUntilTheyAreDeleted)
    {
        const auto partialFile = makePartialFile();
        operations_.store(
            id_,
            {.partialFiles = {.local = {partialFile}, .remote = onServer_}, .continuation = KeptSingleTransfer{}},
            State::Kept
        );
        EXPECT_TRUE(operations_.toDelete().empty());

        EXPECT_EQ(operations_.cancel(id_, PartialFiles::Deleted), State::ToDelete);

        EXPECT_FALSE(std::filesystem::exists(partialFile));
        const auto due = operations_.toDelete();
        ASSERT_EQ(due.size(), 1u);
        EXPECT_EQ(due.front().operationId, id_);
        EXPECT_EQ(due.front().paths, onServer_);
        EXPECT_EQ(operations_.state(id_), State::ToDelete);
        operations_.deleted(id_);
        EXPECT_EQ(operations_.state(id_), State::None);
    }

    TEST_F(UnfinishedOperationsTests, ACancelThatKeepsThePartialFilesLeavesATransferToContinue)
    {
        const auto partialFile = makePartialFile();
        operations_.store(
            id_,
            {.partialFiles = {.local = {partialFile}}, .continuation = KeptSingleTransfer{}},
            State::Interrupted
        );

        EXPECT_EQ(operations_.cancel(id_, PartialFiles::Kept), State::Kept);

        EXPECT_TRUE(std::filesystem::exists(partialFile));
        EXPECT_TRUE(operations_.beginResume(id_, State::Kept).has_value());
    }

    TEST_F(UnfinishedOperationsTests, ATransferWithoutPartialFilesIsStoppedAndCanContinue)
    {
        operations_.store(id_, {.continuation = KeptSingleTransfer{}}, State::Interrupted);
        EXPECT_EQ(operations_.cancel(id_, PartialFiles::Kept), State::Stopped);
        ASSERT_TRUE(operations_.beginResume(id_, State::Kept).has_value());
        EXPECT_EQ(operations_.refused(id_), State::Stopped);
        EXPECT_EQ(operations_.cancel(id_, PartialFiles::Deleted), State::None);
        EXPECT_EQ(operations_.store(id_, {.continuation = KeptSingleTransfer{}}, State::Kept), State::Stopped);
    }

    TEST_F(UnfinishedOperationsTests, ACanceledDeleteLeavesNothingToContinue)
    {
        operations_.store(id_, {.continuation = InterruptedDelete{}}, State::Interrupted);

        EXPECT_EQ(operations_.cancel(id_, PartialFiles::Kept), State::None);

        EXPECT_EQ(operations_.size(), 0u);
    }

    TEST_F(UnfinishedOperationsTests, ACancelDuringTheResumeIsHandedToTheOneThatQueuedIt)
    {
        operations_.store(id_, {.continuation = InterruptedDelete{}}, State::Interrupted);
        ASSERT_TRUE(operations_.beginResume(id_, State::Interrupted).has_value());

        EXPECT_EQ(operations_.cancel(id_, PartialFiles::Deleted), State::Resuming);

        EXPECT_FALSE(operations_.beginResume(id_, State::Interrupted).has_value());
        EXPECT_EQ(operations_.resumed(id_), PartialFiles::Deleted);
        EXPECT_EQ(operations_.state(id_), State::None);
    }

    TEST_F(UnfinishedOperationsTests, ACancelDuringTheResumeHoldsWhenItWasRefused)
    {
        operations_.store(
            id_,
            {.partialFiles = {.remote = onServer_}, .continuation = KeptSingleTransfer{}},
            State::Interrupted
        );
        ASSERT_TRUE(operations_.beginResume(id_, State::Interrupted).has_value());
        EXPECT_EQ(operations_.cancel(id_, PartialFiles::Deleted), State::Resuming);

        EXPECT_EQ(operations_.refused(id_), State::ToDelete);
    }

    TEST_F(UnfinishedOperationsTests, ARefusedResumeLeavesTheOperationAsItWas)
    {
        for (const auto state : {State::Interrupted, State::Kept})
        {
            operations_.store(
                id_, {.partialFiles = {.remote = onServer_}, .continuation = KeptSingleTransfer{}}, state
            );
            ASSERT_TRUE(operations_.beginResume(id_, state).has_value());
            EXPECT_EQ(operations_.refused(id_), state);
            EXPECT_TRUE(operations_.beginResume(id_, state).has_value());
        }
    }

    TEST_F(UnfinishedOperationsTests, ACancelJustBeforeTheResumeHolds)
    {
        const std::vector<std::pair<PartialFiles, State>> cancels{
            {PartialFiles::Deleted, State::ToDelete},
            {PartialFiles::Kept, State::Kept},
        };
        for (auto const& [partialFiles, expected] : cancels)
        {
            operations_.store(
                id_,
                {.partialFiles = {.remote = onServer_}, .continuation = KeptSingleTransfer{}},
                State::Interrupted
            );
            ASSERT_EQ(operations_.cancel(id_, partialFiles), expected);

            EXPECT_FALSE(operations_.beginResume(id_, State::Interrupted).has_value());

            EXPECT_EQ(operations_.state(id_), expected);
        }
    }

    TEST_F(UnfinishedOperationsTests, FilesThatAreInUseStay)
    {
        const auto partialFile = makePartialFile();
        operations_.store(
            id_,
            {.partialFiles = {.local = {partialFile}, .remote = onServer_}, .continuation = KeptSingleTransfer{}},
            State::Kept
        );

        EXPECT_EQ(
            operations_.cancel(id_, PartialFiles::Deleted, {.local = {partialFile}, .remote = onServer_}), State::None
        );

        EXPECT_TRUE(std::filesystem::exists(partialFile));
        EXPECT_TRUE(operations_.toDelete().empty());
    }

    TEST_F(UnfinishedOperationsTests, FilesThatAnotherOperationGoesOnWithGoWithTheLastOne)
    {
        const auto partialFile = makePartialFile();
        const auto otherId = Ids::generateOperationId();
        for (auto const& id : {id_, otherId})
        {
            operations_.store(
                id,
                {.partialFiles = {.local = {partialFile}, .remote = onServer_}, .continuation = KeptSingleTransfer{}},
                State::Kept
            );
        }

        EXPECT_EQ(operations_.cancel(id_, PartialFiles::Deleted), State::None);
        EXPECT_TRUE(std::filesystem::exists(partialFile));

        EXPECT_EQ(operations_.cancel(otherId, PartialFiles::Deleted), State::ToDelete);
        EXPECT_FALSE(std::filesystem::exists(partialFile));
    }

    TEST_F(UnfinishedOperationsTests, FilesThatAreDueAreNotDeletedWhileTheyAreInUse)
    {
        operations_.store(
            id_,
            {.partialFiles = {.remote = onServer_}, .continuation = KeptSingleTransfer{}},
            State::Kept
        );
        ASSERT_EQ(operations_.cancel(id_, PartialFiles::Deleted), State::ToDelete);

        const auto due = operations_.toDelete({.remote = onServer_});

        ASSERT_EQ(due.size(), 1u);
        EXPECT_TRUE(due.front().paths.empty());
    }

    /** @brief Operations a queue on a file system in memory goes on with. */
    class ResumeInterruptedTests : public OperationQueueBatchTests
    {
      protected:
        using State = SharedData::UnfinishedState;
        using PartialFiles = SharedData::PartialFilesOnCancel;

        void interrupt(KeptContinuation continuation, Operation::KeptPartialFiles partialFiles = {})
        {
            unfinishedOperations_->store(
                id_,
                {.partialFiles = std::move(partialFiles), .continuation = std::move(continuation)},
                State::Interrupted
            );
        }

        std::expected<void, Operation::Error> resume(OperationQueue& queue)
        {
            return runOnStrand(
                [&]()
                {
                    return queue.resumeInterrupted(fake_, id_);
                }
            );
        }

        /** @brief Runs @p meanwhile when the server is asked about @p path, and fails that question with @p error. */
        void whenAskedAbout(
            Paths::RemotePath const& path,
            std::function<void()> meanwhile,
            std::optional<RemoteIo::RemoteError> error = std::nullopt
        )
        {
            fake_->failWhen<RemoteIo::Lstat>(
                [path, meanwhile = std::move(meanwhile), fails = error.has_value()](RemoteIo::Lstat const& asked)
                {
                    if (asked.path != path)
                        return false;
                    meanwhile();
                    return fails;
                },
                error.value_or(RemoteIo::RemoteError{})
            );
        }

        void deleteDue(OperationQueue& queue)
        {
            runOnStrand(
                [&]()
                {
                    queue.deleteDuePartialFiles(fake_);
                }
            );
            EXPECT_EQ(fakeStrand_->pushPromiseTask([]() {}).wait_for(waitLimit), std::future_status::ready);
        }

        Ids::OperationId id_{Ids::generateOperationId()};
    };

    TEST_F(ResumeInterruptedTests, ADeleteCanceledWhileItIsQueuedAgainDeletesNothing)
    {
        const auto path = addRemoteFile("stays.txt");
        auto queue = makeQueue();
        setPaused(false);
        interrupt(InterruptedDelete{.target = path});
        auto atCancel = State::None;
        whenAskedAbout(
            path,
            [&]()
            {
                atCancel = unfinishedOperations_->cancel(id_, PartialFiles::Deleted);
            }
        );

        EXPECT_TRUE(resume(*queue).has_value());
        workUntilCompletions(1);

        EXPECT_EQ(atCancel, State::Resuming);
        ASSERT_EQ(completions().size(), 1u);
        EXPECT_EQ(completions().front().reason, SharedData::OperationCompletionReason::Canceled);
        EXPECT_TRUE(fake_->contentOf(path).has_value());
        EXPECT_EQ(unfinishedOperations_->size(), 0u);
    }

    TEST_F(ResumeInterruptedTests, ADirectoryThatCannotBeQueuedSaysWhyAndCanBeTriedAgain)
    {
        const auto directory = remote("/home/test/tree");
        fake_->addDirectory(directory);
        auto queue = makeQueue();
        interrupt(BulkResumeEntry{
            .request = SharedData::BulkDownloadRequest{
                .entries = {{
                    .source = remote("/home/test/missing"),
                    .destination = toLocal(localDirectory_.path() / "tree"),
                    .isDirectory = true,
                }},
            },
        });

        const auto queued = resume(*queue);

        ASSERT_FALSE(queued.has_value());
        EXPECT_NE(queued.error().type, Operation::ErrorType::ImplementationError) << queued.error().toString();
        EXPECT_EQ(unfinishedOperations_->state(id_), State::Interrupted);
        EXPECT_FALSE(resume(*queue).has_value()) << "it was tried again";
        EXPECT_EQ(unfinishedOperations_->state(id_), State::Interrupted);
    }

    TEST_F(ResumeInterruptedTests, PartialFilesTheServerDidNotDeleteStayDueForTheNextConnection)
    {
        const auto partial = addRemoteFile("big.bin.filepart");
        auto queue = makeQueue();
        interrupt(KeptSingleTransfer{}, {.remote = {partial}});
        ASSERT_EQ(unfinishedOperations_->cancel(id_, PartialFiles::Deleted), State::ToDelete);
        fake_->failWhen<RemoteIo::RemoveFile>(
            [first = std::make_shared<std::atomic_bool>(true)](RemoteIo::RemoveFile const&)
            {
                return first->exchange(false);
            },
            RemoteIo::RemoteError{.kind = RemoteIo::RemoteErrorKind::ConnectionLost}
        );

        deleteDue(*queue);
        EXPECT_EQ(unfinishedOperations_->state(id_), State::ToDelete);

        deleteDue(*queue);
        EXPECT_FALSE(fake_->contentOf(partial).has_value());
        EXPECT_EQ(unfinishedOperations_->state(id_), State::None);
    }

    TEST_F(ResumeInterruptedTests, APartialFileThatWasNeverMadeCountsAsDeleted)
    {
        auto queue = makeQueue();
        interrupt(KeptSingleTransfer{}, {.remote = {remote("/home/test/never.bin.filepart")}});
        ASSERT_EQ(unfinishedOperations_->cancel(id_, PartialFiles::Deleted), State::ToDelete);

        deleteDue(*queue);

        EXPECT_EQ(unfinishedOperations_->size(), 0u);
    }
}
