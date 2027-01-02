#pragma once

#include "operation_runs.hpp"
#include "test_operation_queue_batches.hpp"

#include <backend/server_identity.hpp>
#include <backend/sftp/written_files.hpp>
#include <persistence/state/session_options.hpp>
#include <persistence/state/sftp_options.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace Test
{
    /**
     * @brief Transfers of one or more queues to the same destination, see WrittenFiles.
     */
    class SharedDestinationTests : public OperationQueueBatchTests
    {
      protected:
        void SetUp() override
        {
            OperationQueueBatchTests::SetUp();
            if (!IsSkipped())
                fake_->addDirectory(remote("/home/test"));
        }

        void TearDown() override
        {
            for (auto const& queue : queues_)
            {
                runOnStrand(
                    [&queue]()
                    {
                        queue->dropAll();
                    }
                );
            }
            queues_.clear();
            OperationQueueBatchTests::TearDown();
        }

        /**
         * @brief A running queue of another tab that is connected to the same server.
         */
        OperationQueue& addQueue(Persistence::SftpOptions options = {}, int parallelism = 2)
        {
            auto queue = makeQueue(std::move(options), parallelism);
            queue->writtenFiles(files_, "server");
            setPaused(false);
            queues_.push_back(queue);
            return *queue;
        }

        static std::string contentOf(std::string const& name)
        {
            std::string content;
            while (content.size() < 8u * 1024u)
                content += name + "\n";
            return content;
        }

        Paths::LocalPath writeLocal(std::string const& name)
        {
            const auto path = localDirectory_.path() / name;
            std::ofstream{path, std::ios::binary} << contentOf(name);
            return toLocal(path);
        }

        std::string readLocal(std::string const& name) const
        {
            std::ifstream file{localDirectory_.path() / name, std::ios::binary};
            return {std::istreambuf_iterator<char>{file}, {}};
        }

        /**
         * @brief Queues the upload of a file whose content tells its @p name to @p target.
         */
        Ids::OperationId upload(
            OperationQueue& queue,
            std::string const& name,
            std::string const& target = "target",
            SharedData::OperationMode mode = SharedData::OperationMode::Queued
        )
        {
            const auto source = writeLocal(name);
            const auto destination = remote("/home/test/" + target);
            const auto id = Ids::generateOperationId();
            const auto added = runOnStrand(
                [&]()
                {
                    return queue.addUploadOperation(fake_, id, source, destination, false, false, false, false, mode);
                }
            );
            EXPECT_TRUE(added.has_value()) << added.error().toString();
            noteEnd(
                queue,
                id,
                [this, destination]()
                {
                    return fake_->contentOf(destination).value_or(std::string{});
                }
            );
            return id;
        }

        /**
         * @brief Queues the download of a file whose content tells its @p name to the local @p target.
         */
        Ids::OperationId download(OperationQueue& queue, std::string const& name, std::string const& target = "target")
        {
            const auto source = remote("/home/test/" + name);
            fake_->addFile(source, contentOf(name));
            const auto id = Ids::generateOperationId();
            const auto added = runOnStrand(
                [&]()
                {
                    return queue.addDownloadOperation(
                        fake_, id, toLocal(localDirectory_.path() / target), source, false, false, false, false
                    );
                }
            );
            EXPECT_TRUE(added.has_value()) << added.error().toString();
            noteEnd(
                queue,
                id,
                [this, target]()
                {
                    return readLocal(target);
                }
            );
            return id;
        }

        /**
         * @brief Notes how the operation @p id ended and what @p content was at its destination then.
         */
        void noteEnd(OperationQueue& queue, Ids::OperationId const& id, std::function<std::string()> content)
        {
            runOnStrand(
                [&, this]()
                {
                    queue.whenCompleted(
                        id,
                        [this, content = std::move(content)](SharedData::OperationCompleted const& completed)
                        {
                            ends_.insert_or_assign(completed.operationId.value(), End{completed, content()});
                        }
                    );
                }
            );
        }

        bool ended(Ids::OperationId const& id) const
        {
            return ends_.contains(id.value());
        }

        /**
         * @brief Works @p queue for as many cycles as every transfer of a test needs.
         */
        void work(OperationQueue& queue)
        {
            for (int cycle = 0; cycle < 100; ++cycle)
                workCycle(queue);
        }

        /**
         * @brief Works @p queue until the partial file of @p target is there, the transfer to it is under way then.
         */
        void workUntilWriting(OperationQueue& queue, std::string const& target = "target")
        {
            const auto isWriting = [&]()
            {
                return std::ranges::contains(files_->partialFiles("server"), "/home/test/" + target + ".filepart") &&
                    fake_->exists(remote("/home/test/" + target + ".filepart"));
            };
            for (int cycle = 0; cycle < 100 && !isWriting(); ++cycle)
                workCycle(queue);
            ASSERT_TRUE(isWriting());
        }

        void expectArrived(Ids::OperationId const& id, std::string const& name) const
        {
            ASSERT_TRUE(ended(id)) << name << " did not end";
            auto const& [completed, content] = ends_.at(id.value());
            EXPECT_EQ(completed.reason, SharedData::OperationCompletionReason::Completed)
                << name << ": " << (completed.error ? completed.error->toString() : std::string{});
            EXPECT_TRUE(content == contentOf(name)) << "the target does not hold " << name;
        }

        void expectFailedWithFileExists(Ids::OperationId const& id) const
        {
            ASSERT_TRUE(ended(id));
            auto const& completed = ends_.at(id.value()).completed;
            ASSERT_TRUE(completed.error.has_value());
            EXPECT_EQ(completed.error->type, SharedData::OperationErrorType::FileExists);
        }

        void cancel(OperationQueue& queue, Ids::OperationId const& id)
        {
            runOnStrand(
                [&]()
                {
                    queue.cancel(id);
                }
            );
        }

        void removeRemote(std::string const& path)
        {
            fakeStrand_
                ->pushPromiseTask(
                    [this, &path]()
                    {
                        return fake_->inStrand(RemoteIo::RemoveFile{.path = remote(path)}).has_value();
                    }
                )
                .get();
        }

        /** @brief Has the start of an image of its own and an end like any other one. */
        static std::string imageOf(char fill)
        {
            return std::string(20u * 1024u, fill) + std::string(100u * 1024u, '\0');
        }

        std::unique_ptr<UploadOperation> imageUpload(
            char fill,
            std::string const& target = "target",
            std::optional<Paths::RemotePath> adoptPartialOf = std::nullopt
        )
        {
            const auto path = localDirectory_.path() / std::string(1u, fill);
            std::ofstream{path, std::ios::binary} << imageOf(fill);
            auto operation = std::make_unique<UploadOperation>(
                fake_,
                UploadOperation::UploadOperationOptions{
                    .remotePath = remote("/home/test/" + target),
                    .localPath = toLocal(path),
                    .bigFileOptimized = false,
                    .adoptPartialOf = std::move(adoptPartialOf),
                }
            );
            operation->fileLine({.files = files_, .server = "server"});
            return operation;
        }

        std::unique_ptr<DownloadOperation> imageDownload(char fill)
        {
            const auto source = remote(std::string{"/home/test/"} + fill);
            fake_->addFile(source, imageOf(fill));
            auto operation = std::make_unique<DownloadOperation>(
                fake_,
                DownloadOperation::DownloadOperationOptions{
                    .remotePath = source,
                    .localPath = toLocal(localDirectory_.path() / "target"),
                    .doCleanup = true,
                    .bigFileOptimized = false,
                }
            );
            operation->fileLine({.files = files_, .server = "server"});
            return operation;
        }

        std::string remotePart() const
        {
            return fake_->contentOf(remote("/home/test/target.filepart")).value_or(std::string{});
        }

        /**
         * @brief What a session leaves when its connection is lost.
         */
        void loseConnection(OperationQueue& queue)
        {
            runOnStrand(
                [&queue]()
                {
                    queue.rememberInterrupted();
                    queue.dropAll();
                }
            );
        }

        /**
         * @brief Goes on with an interrupted upload to @p target in @p queue, the one of the next connection.
         */
        void resumeUpload(OperationQueue& queue, Ids::OperationId const& id, std::string const& target = "target")
        {
            runOnStrand(
                [&]()
                {
                    const auto resumed = queue.resumeInterrupted(fake_, id);
                    EXPECT_TRUE(resumed.has_value()) << resumed.error().toString();
                }
            );
            noteEnd(
                queue,
                id,
                [this, target]()
                {
                    return fake_->contentOf(remote("/home/test/" + target)).value_or(std::string{});
                }
            );
        }

        struct End
        {
            SharedData::OperationCompleted completed;
            std::string content;
        };

        std::shared_ptr<WrittenFiles> files_{std::make_shared<WrittenFiles>()};
        std::vector<std::shared_ptr<OperationQueue>> queues_{};
        /** @brief Written on the strand, read once it is idle. */
        std::map<std::string, End> ends_{};
    };

    TEST_F(SharedDestinationTests, UploadsToOneTargetGoOneAfterTheOtherAndTheLastOneWins)
    {
        auto& queue = addQueue();
        const auto first = upload(queue, "first");
        const auto second = upload(queue, "second");
        const auto third = upload(queue, "third");
        work(queue);
        expectArrived(first, "first");
        expectArrived(second, "second");
        expectArrived(third, "third");
        EXPECT_EQ(fake_->contentOf(remote("/home/test/target")), contentOf("third"));
        EXPECT_FALSE(fake_->exists(remote("/home/test/target.filepart")));
    }

    TEST_F(SharedDestinationTests, DownloadsToOneTargetGoOneAfterTheOther)
    {
        auto& queue = addQueue();
        const auto first = download(queue, "first");
        const auto second = download(queue, "second");
        work(queue);
        expectArrived(first, "first");
        expectArrived(second, "second");
        EXPECT_FALSE(std::filesystem::exists(localDirectory_.path() / "target.filepart"));
    }

    TEST_F(SharedDestinationTests, UploadsOfTheUnsafeFastModeGoOneAfterTheOther)
    {
        auto& queue = addQueue();
        queue.unsafeFast(true);
        const auto first = upload(queue, "first");
        const auto second = upload(queue, "second");
        work(queue);
        expectArrived(first, "first");
        expectArrived(second, "second");
    }

    TEST_F(SharedDestinationTests, TransfersOfTwoTabsGoOneAfterTheOther)
    {
        auto& one = addQueue();
        auto& other = addQueue();
        const auto firstUpload = upload(one, "first upload");
        const auto firstDownload = download(one, "first download");
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(one));
        const auto secondUpload = upload(other, "second upload");
        const auto secondDownload = download(other, "second download");
        work(other);
        EXPECT_FALSE(ended(secondUpload));
        EXPECT_FALSE(ended(secondDownload));

        work(one);
        work(other);
        expectArrived(firstUpload, "first upload");
        expectArrived(firstDownload, "first download");
        expectArrived(secondUpload, "second upload");
        expectArrived(secondDownload, "second download");
    }

    TEST_F(SharedDestinationTests, TheEndOfTheOtherTransferWakesTheQueueOfTheOneThatWaits)
    {
        auto& one = addQueue();
        auto& other = addQueue();
        upload(one, "first");
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(one));
        const auto second = upload(other, "second");
        const auto woken = std::make_shared<std::atomic_int>(0);
        runOnStrand(
            [&]()
            {
                other.setWake(
                    [woken]()
                    {
                        ++*woken;
                    }
                );
            }
        );
        work(other);
        *woken = 0;
        EXPECT_FALSE(workCycle(other)) << "one that waits must not keep the queue busy";
        EXPECT_EQ(*woken, 0);

        work(one);
        EXPECT_GT(*woken, 0);
        work(other);
        expectArrived(second, "second");
    }

    TEST_F(SharedDestinationTests, WaitingTransfersTakeNoSlot)
    {
        auto& one = addQueue();
        auto& other = addQueue();
        upload(one, "first", "a");
        upload(one, "second", "b");
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(one, "a"));
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(one, "b"));
        // As many as the queue has slots.
        const auto waitingForA = upload(other, "third", "a");
        const auto waitingForB = upload(other, "fourth", "b");
        const auto free = upload(other, "fifth", "c");
        work(other);
        expectArrived(free, "fifth");
        EXPECT_FALSE(ended(waitingForA));
        EXPECT_FALSE(ended(waitingForB));
    }

    TEST_F(SharedDestinationTests, AnEarlierUploadDoesNotReplaceWhatALaterOnePutThere)
    {
        auto& one = addQueue();
        const auto earlier = upload(one, "earlier");
        auto& other = addQueue();
        const auto later = upload(other, "later");
        work(other);
        expectArrived(later, "later");
        work(one);
        expectFailedWithFileExists(earlier);
        EXPECT_EQ(fake_->contentOf(remote("/home/test/target")), contentOf("later"));
    }

    TEST_F(SharedDestinationTests, OneThatWaitedForACanceledTransferDoesNotReplaceTheFileOfSomebodyElse)
    {
        auto& one = addQueue();
        auto& other = addQueue();
        const auto first = upload(one, "first");
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(one));
        const auto second = upload(other, "second");
        work(other);

        cancel(one, first);
        fake_->addFile(remote("/home/test/target"), "somebody else's");
        work(one);
        work(other);
        expectFailedWithFileExists(second);
        EXPECT_EQ(fake_->contentOf(remote("/home/test/target")), "somebody else's");
    }

    TEST_F(SharedDestinationTests, OneThatWaitedForACanceledTransferTakesItsPlace)
    {
        auto& one = addQueue();
        auto& other = addQueue();
        const auto first = upload(one, "first");
        const auto firstDownload = download(one, "first download");
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(one));
        const auto second = upload(other, "second");
        const auto secondDownload = download(other, "second download");
        work(other);
        cancel(one, first);
        cancel(one, firstDownload);
        work(one);
        work(other);
        expectArrived(second, "second");
        expectArrived(secondDownload, "second download");
    }

    TEST_F(SharedDestinationTests, CancelingOneThatWaitsLeavesTheOtherAlone)
    {
        auto& one = addQueue();
        auto& other = addQueue();
        const auto first = upload(one, "first");
        const auto firstDownload = download(one, "first download");
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(one));
        const auto second = upload(other, "second");
        const auto secondDownload = download(other, "second download");
        work(other);
        cancel(other, second);
        cancel(other, secondDownload);
        work(other);
        EXPECT_TRUE(ended(second));
        EXPECT_TRUE(ended(secondDownload));
        EXPECT_TRUE(fake_->exists(remote("/home/test/target.filepart")));
        EXPECT_TRUE(std::filesystem::exists(localDirectory_.path() / "target.filepart"));

        work(one);
        expectArrived(first, "first");
        expectArrived(firstDownload, "first download");
    }

    TEST_F(SharedDestinationTests, ACanceledDownloadThatNeverStartedLeavesThePartialFileThatIsThere)
    {
        auto& queue = addQueue();
        setPaused(true);
        const auto part = localDirectory_.path() / "target.filepart";
        std::ofstream{part} << "of somebody else";
        const auto id = download(queue, "first");
        cancel(queue, id);
        work(queue);
        EXPECT_TRUE(ended(id));
        EXPECT_EQ(readLocal("target.filepart"), "of somebody else");
    }

    TEST_F(SharedDestinationTests, AnInterruptedUploadThatIsCanceledLeavesItsPartToTheTabThatWritesItNow)
    {
        auto& one = addQueue();
        const auto interrupted = upload(one, "first");
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(one));
        tearDownQueue();

        auto& other = addQueue();
        const auto second = upload(other, "second");
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(other));

        auto& again = addQueue();
        setPaused(true);
        runOnStrand(
            [&]()
            {
                EXPECT_TRUE(again.resumeInterrupted(fake_, interrupted).has_value());
                again.cancel(interrupted);
            }
        );
        work(again);
        EXPECT_TRUE(fake_->exists(remote("/home/test/target.filepart")));
        work(other);
        expectArrived(second, "second");
    }

    TEST_F(SharedDestinationTests, DiscardingAKeptPartLeavesItToTheTabThatWritesItNow)
    {
        auto& one = addQueue();
        const auto kept = upload(one, "first");
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(one));
        runOnStrand(
            [&]()
            {
                one.cancel(kept, OperationQueue::PartialFilesOnCancel::Kept);
            }
        );
        work(one);
        auto& other = addQueue();
        const auto second = upload(other, "second");
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(other));

        runOnStrand(
            [&]()
            {
                one.discardKept(fake_, kept);
            }
        );
        work(one);
        EXPECT_TRUE(fake_->exists(remote("/home/test/target.filepart")));
        work(other);
        expectArrived(second, "second");
    }

    TEST_F(SharedDestinationTests, DiscardingThePartOfATrackedUploadLeavesItToTheTabThatWritesItNow)
    {
        auto& one = addQueue();
        auto& other = addQueue();
        const auto id = upload(other, "of the other tab");
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(other));
        const auto done = std::make_shared<std::atomic_bool>(false);
        runOnStrand(
            [&]()
            {
                one.discardPartialUpload(
                    fake_,
                    remote("/home/test/target"),
                    [done]()
                    {
                        *done = true;
                    }
                );
            }
        );
        work(one);
        EXPECT_TRUE(*done);
        EXPECT_TRUE(fake_->exists(remote("/home/test/target.filepart")));
        work(other);
        expectArrived(id, "of the other tab");
    }

    TEST_F(SharedDestinationTests, AnUploadDoesNotContinueThePartOfTheOneItWaitedFor)
    {
        auto first = imageUpload('a');
        auto second = imageUpload('b');
        // Behind the start of its own, what both have from here on is the same.
        ASSERT_TRUE(workUntil(
            *first,
            [this]()
            {
                return remotePart().size() > 90u * 1024u;
            }
        ));
        ASSERT_TRUE(second->work().has_value());
        ASSERT_TRUE(second->waitsForFile());
        first->keepPartialFiles();
        std::ignore = first->cancel(true);

        const auto result = runToEnd(*second);
        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_TRUE(fake_->contentOf(remote("/home/test/target")) == imageOf('b')) << "the file has parts of both";
    }

    TEST_F(SharedDestinationTests, ADownloadDoesNotContinueThePartOfTheOneItWaitedFor)
    {
        auto first = imageDownload('a');
        auto second = imageDownload('b');
        ASSERT_TRUE(workUntil(
            *first,
            [this]()
            {
                return readLocal("target.filepart").size() > 90u * 1024u;
            }
        ));
        ASSERT_TRUE(second->work().has_value());
        ASSERT_TRUE(second->waitsForFile());
        first->keepPartialFiles();
        std::ignore = first->cancel(true);

        const auto result = runToEnd(*second);
        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_TRUE(readLocal("target") == imageOf('b')) << "the file has parts of both";
    }

    TEST_F(SharedDestinationTests, AStoppedUploadDoesNotContinueThePartThatAnotherOneWroteSince)
    {
        auto stopped = imageUpload('a');
        ASSERT_TRUE(workUntil(
            *stopped,
            [this]()
            {
                return remotePart().size() > 90u * 1024u;
            }
        ));
        stopped->keepPartialFiles();
        const auto kept = stopped->keptPartialFiles();
        ASSERT_TRUE(kept.has_value());
        auto turns = stopped->turnsForLater();
        std::ignore = stopped->cancel(true);

        auto other = imageUpload('b');
        const auto wroteMost = [this]()
        {
            return remotePart().starts_with('b') && remotePart().size() > 90u * 1024u;
        };
        ASSERT_TRUE(workUntil(*other, wroteMost));
        other->keepPartialFiles();
        std::ignore = other->cancel(true);

        auto again = imageUpload('a');
        again->inheritPartialFiles(*kept);
        again->inheritTurns(std::move(turns));
        const auto result = runToEnd(*again);
        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_TRUE(fake_->contentOf(remote("/home/test/target")) == imageOf('a')) << "the file has parts of both";
    }

    TEST_F(SharedDestinationTests, AnUploadLeavesThePartOfARenamedFileToTheOneThatWritesIt)
    {
        auto writing = imageUpload('w');
        ASSERT_TRUE(workUntil(
            *writing,
            [this]()
            {
                return remotePart().size() > 30u * 1024u;
            }
        ));
        auto renamed = imageUpload('r', "moved", remote("/home/test/target"));
        const auto renamedEnd = runToEnd(*renamed);
        ASSERT_TRUE(renamedEnd.has_value()) << renamedEnd.error().toString();
        const auto writingEnd = runToEnd(*writing);
        ASSERT_TRUE(writingEnd.has_value()) << writingEnd.error().toString();
        EXPECT_TRUE(fake_->contentOf(remote("/home/test/moved")) == imageOf('r'));
        EXPECT_TRUE(fake_->contentOf(remote("/home/test/target")) == imageOf('w'));
    }

    TEST_F(SharedDestinationTests, OnlyTheFileOfTheOtherTransferIsReplaced)
    {
        for (const bool unsafeFast : {false, true})
        {
            auto& queue = addQueue();
            queue.unsafeFast(unsafeFast);
            queue.limitParallelism(1u);
            const auto firstUpload = upload(queue, "first upload");
            const auto secondUpload = upload(queue, "second upload");
            for (int cycle = 0; cycle < 100 && !ended(firstUpload); ++cycle)
                workCycle(queue);
            expectArrived(firstUpload, "first upload");
            ASSERT_FALSE(ended(secondUpload));
            fake_->addFile(remote("/home/test/target"), "saved since");
            work(queue);
            expectFailedWithFileExists(secondUpload);
            EXPECT_EQ(fake_->contentOf(remote("/home/test/target")), "saved since");

            const auto firstDownload = download(queue, "first download");
            const auto secondDownload = download(queue, "second download");
            for (int cycle = 0; cycle < 100 && !ended(firstDownload); ++cycle)
                workCycle(queue);
            expectArrived(firstDownload, "first download");
            ASSERT_FALSE(ended(secondDownload));
            std::ofstream{localDirectory_.path() / "target"} << "saved since";
            work(queue);
            expectFailedWithFileExists(secondDownload);
            EXPECT_EQ(readLocal("target"), "saved since");

            removeRemote("/home/test/target");
            std::filesystem::remove(localDirectory_.path() / "target");
        }
    }

    TEST_F(SharedDestinationTests, OneThatWaitedStillReplacesTheOtherFileAfterALostConnection)
    {
        auto& one = addQueue();
        auto& other = addQueue();
        const auto first = upload(one, "first");
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(one));
        const auto second = upload(other, "second");
        work(other);
        work(one);
        expectArrived(first, "first");
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(other));
        ASSERT_FALSE(ended(second));
        loseConnection(other);

        auto& again = addQueue();
        resumeUpload(again, second);
        work(again);
        expectArrived(second, "second");
    }

    TEST_F(SharedDestinationTests, OneThatLostItsConnectionWhileItWaitedReplacesWhatArrivedMeanwhile)
    {
        auto& one = addQueue();
        auto& other = addQueue();
        const auto first = upload(one, "first");
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(one));
        const auto second = upload(other, "second");
        work(other);
        loseConnection(other);
        // Lost once more before it could start again.
        auto& lostToo = addQueue();
        resumeUpload(lostToo, second);
        loseConnection(lostToo);
        work(one);
        expectArrived(first, "first");

        auto& again = addQueue();
        resumeUpload(again, second);
        work(again);
        expectArrived(second, "second");
    }

    TEST_F(SharedDestinationTests, AContinuedOneStillReplacesTheFileItWaitedFor)
    {
        auto& one = addQueue();
        auto& other = addQueue();
        upload(one, "first");
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(one));
        const auto second = upload(other, "second");
        work(other);
        work(one);
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(other));
        ASSERT_FALSE(ended(second));
        runOnStrand(
            [&]()
            {
                other.cancel(second, OperationQueue::PartialFilesOnCancel::Kept);
            }
        );
        work(other);
        runOnStrand(
            [&]()
            {
                EXPECT_TRUE(other.continueKept(fake_, second).has_value());
            }
        );
        noteEnd(
            other,
            second,
            [this]()
            {
                return fake_->contentOf(remote("/home/test/target")).value_or(std::string{});
            }
        );
        work(other);
        expectArrived(second, "second");
    }

    TEST_F(SharedDestinationTests, AnInterruptedOneDoesNotReplaceALaterFileItNeverWaitedFor)
    {
        auto& one = addQueue();
        const auto interrupted = upload(one, "interrupted");
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(one));
        loseConnection(one);
        auto& other = addQueue();
        const auto later = upload(other, "later");
        work(other);
        expectArrived(later, "later");

        auto& again = addQueue();
        resumeUpload(again, interrupted);
        work(again);
        expectFailedWithFileExists(interrupted);
        EXPECT_EQ(fake_->contentOf(remote("/home/test/target")), contentOf("later"));
    }

    TEST_F(SharedDestinationTests, OneThatWaitedForALaterOneReplacesItsFile)
    {
        auto& one = addQueue();
        const auto earlier = upload(one, "earlier");
        auto& other = addQueue();
        const auto later = upload(other, "later");
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(other));
        work(one);
        work(other);
        expectArrived(later, "later");
        work(one);
        expectArrived(earlier, "earlier");
    }

    TEST_F(SharedDestinationTests, DiscardingOneThatNeverWroteLeavesThePartThatAnotherTabKept)
    {
        auto& one = addQueue();
        // Each tab has a list of its own.
        unfinishedOperations_ = std::make_shared<UnfinishedOperations>();
        auto& other = addQueue();
        const auto writing = upload(one, "writing");
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(one));
        const auto waiting = upload(other, "waiting");
        work(other);
        runOnStrand(
            [&]()
            {
                other.cancel(waiting, OperationQueue::PartialFilesOnCancel::Kept);
                one.cancel(writing, OperationQueue::PartialFilesOnCancel::Kept);
            }
        );
        work(one);
        work(other);
        ASSERT_TRUE(fake_->exists(remote("/home/test/target.filepart")));
        runOnStrand(
            [&]()
            {
                other.discardKept(fake_, waiting);
            }
        );
        work(other);
        EXPECT_TRUE(fake_->exists(remote("/home/test/target.filepart")));
    }

    TEST_F(SharedDestinationTests, DiscardingOnesThatNeverStartedLeavesPartialFilesOfAnotherOrigin)
    {
        auto& queue = addQueue();
        setPaused(true);
        const auto single = upload(queue, "single");
        const auto bulk = Ids::generateOperationId();
        SharedData::BulkUploadRequest request{};
        request.entries.push_back(
            {.source = writeLocal("bulk"), .destination = remote("/home/test/bulk"), .sizeBytes = 8u * 1024u}
        );
        runOnStrand(
            [&]()
            {
                queue.addBulkUploadOperation(
                    fake_,
                    std::move(request),
                    [](std::size_t)
                    {
                        return Ids::generateOperationId();
                    },
                    bulk
                );
            }
        );
        for (auto const& [id, target] : {std::pair{single, "target"}, std::pair{bulk, "bulk"}})
        {
            const auto part = remote(std::string{"/home/test/"} + target + ".filepart");
            fake_->addFile(part, "of an older run");
            runOnStrand(
                [&]()
                {
                    queue.cancel(id, OperationQueue::PartialFilesOnCancel::Kept);
                }
            );
            work(queue);
            runOnStrand(
                [&]()
                {
                    queue.discardKept(fake_, id);
                }
            );
            work(queue);
            EXPECT_TRUE(fake_->exists(part)) << target;
        }
    }

    TEST_F(SharedDestinationTests, DiscardingOneLeavesThePartThatAnotherTabWroteAndKeptSince)
    {
        auto& one = addQueue();
        unfinishedOperations_ = std::make_shared<UnfinishedOperations>();
        auto& other = addQueue();
        std::optional<Ids::OperationId> firstKept{};
        for (auto* const queue : {&one, &other})
        {
            const auto id = upload(*queue, queue == &one ? "one" : "other");
            ASSERT_NO_FATAL_FAILURE(workUntilWriting(*queue));
            workCycle(*queue);
            runOnStrand(
                [&]()
                {
                    queue->cancel(id, OperationQueue::PartialFilesOnCancel::Kept);
                }
            );
            work(*queue);
            if (queue == &one)
                firstKept = id;
        }
        ASSERT_TRUE(fake_->exists(remote("/home/test/target.filepart")));
        runOnStrand(
            [&]()
            {
                one.discardKept(fake_, *firstKept);
            }
        );
        work(one);
        EXPECT_TRUE(fake_->exists(remote("/home/test/target.filepart")));
    }

    TEST_F(SharedDestinationTests, APriorityTransferThatWaitsLetsTheRegularOneItWaitsForGoOn)
    {
        auto& queue = addQueue();
        const auto regular = upload(queue, "regular");
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(queue));
        const auto priority = upload(queue, "priority", "target", SharedData::OperationMode::PriorityQueued);
        work(queue);
        expectArrived(regular, "regular");
        expectArrived(priority, "priority");
    }

    TEST_F(SharedDestinationTests, InABulkOnlyTheFileThatIsTakenWaits)
    {
        for (const bool mayOverwrite : {false, true})
        {
            auto& one = addQueue();
            auto& other = addQueue();
            const auto first = upload(one, "first", "taken");
            ASSERT_NO_FATAL_FAILURE(workUntilWriting(one, "taken"));

            SharedData::BulkUploadRequest request{};
            for (std::string const& name : {"taken", "free", "free too"})
            {
                request.entries.push_back({
                    .source = writeLocal(name),
                    .destination = remote("/home/test/" + name),
                    .sizeBytes = contentOf(name).size(),
                    .mayOverwrite = mayOverwrite,
                });
            }
            const auto bulk = Ids::generateOperationId();
            runOnStrand(
                [&]()
                {
                    other.addBulkUploadOperation(
                        fake_,
                        std::move(request),
                        [](std::size_t)
                        {
                            return Ids::generateOperationId();
                        },
                        bulk
                    );
                }
            );
            noteEnd(
                other,
                bulk,
                [this]()
                {
                    return fake_->contentOf(remote("/home/test/taken")).value_or(std::string{});
                }
            );
            work(other);
            EXPECT_EQ(fake_->contentOf(remote("/home/test/free")), contentOf("free"));
            EXPECT_EQ(fake_->contentOf(remote("/home/test/free too")), contentOf("free too"));
            EXPECT_FALSE(ended(bulk));

            work(one);
            expectArrived(first, "first");
            work(other);
            // The bulk was asked about existing files as a whole, so the wait gives it no right of its own.
            expectArrived(bulk, mayOverwrite ? "taken" : "first");
            EXPECT_EQ(ends_.at(bulk.value()).completed.failedEntries.size(), mayOverwrite ? 0u : 1u);
            for (std::string const& name : {"taken", "free", "free too"})
                removeRemote("/home/test/" + name);
        }
    }

    TEST_F(SharedDestinationTests, ACanceledBulkLeavesTheFileItWaitedForAlone)
    {
        auto& one = addQueue();
        auto& other = addQueue();
        const auto first = upload(one, "first", "taken");
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(one, "taken"));
        SharedData::BulkUploadRequest request{};
        request.entries.push_back(
            {.source = writeLocal("taken"), .destination = remote("/home/test/taken"), .sizeBytes = 8u * 1024u}
        );
        const auto bulk = Ids::generateOperationId();
        runOnStrand(
            [&]()
            {
                other.addBulkUploadOperation(
                    fake_,
                    std::move(request),
                    [](std::size_t)
                    {
                        return Ids::generateOperationId();
                    },
                    bulk
                );
            }
        );
        work(other);
        cancel(other, bulk);
        work(other);
        EXPECT_TRUE(fake_->exists(remote("/home/test/taken.filepart")));
        work(one);
        expectArrived(first, "first");
    }

    TEST_F(SharedDestinationTests, ArchivesToOneTargetGoOneAfterTheOther)
    {
        auto& queue = addQueue();
        fake_->addFile(remote("/home/test/remote"), contentOf("remote"));
        const auto source = writeLocal("local");
        std::vector<Ids::OperationId> ids{};
        for (int round = 0; round < 2; ++round)
        {
            const auto uploadId = ids.emplace_back(Ids::generateOperationId());
            const auto downloadId = ids.emplace_back(Ids::generateOperationId());
            runOnStrand(
                [&]()
                {
                    EXPECT_TRUE(queue
                            .addArchiveUploadOperation(
                                fake_,
                                uploadId,
                                {source},
                                remote("/home/test/archive.tar"),
                                TarArchive::Compression::None,
                                {},
                                false
                            )
                            .has_value());
                    EXPECT_TRUE(queue
                            .addArchiveDownloadOperation(
                                fake_,
                                downloadId,
                                {SharedData::ArchiveDownloadRoot{
                                    .path = remote("/home/test/remote"),
                                    .entry =
                                        {.name = "remote",
                                            .type = SharedData::FileType::Regular,
                                            .size = contentOf("remote").size()},
                                }},
                                toLocal(localDirectory_.path() / "archive.tar"),
                                TarArchive::Compression::None,
                                {},
                                false
                            )
                            .has_value());
                }
            );
        }
        // Three of them wait or run while the queue has two slots.
        work(queue);
        work(queue);
        ASSERT_EQ(completions().size(), ids.size());
        for (auto const& completed : completions())
        {
            EXPECT_EQ(completed.reason, SharedData::OperationCompletionReason::Completed)
                << (completed.error ? completed.error->toString() : std::string{});
        }
        EXPECT_TRUE(fake_->contentOf(remote("/home/test/archive.tar")).value_or("").contains(contentOf("local")));
        EXPECT_TRUE(readLocal("archive.tar").contains(contentOf("remote")));
    }

    TEST(ServerIdentityTests, TellsServersLoginsAndJumpHostsApart)
    {
        Persistence::SshSessionOptions ssh{};
        ssh.host = "Example.org";
        ssh.users = {{.name = "one"}};
        auto same = ssh;
        same.host = "example.org";
        same.port = 22;
        EXPECT_EQ(serverIdentity(ssh), serverIdentity(same));

        auto other = same;
        other.port = 2222;
        EXPECT_NE(serverIdentity(ssh), serverIdentity(other));
        other = same;
        other.users = {{.name = "two"}};
        EXPECT_NE(serverIdentity(ssh), serverIdentity(other));
        other = same;
        Persistence::SshOptions behindJumpHost{};
        behindJumpHost.proxyJump = "jump";
        other.sshOptions = behindJumpHost;
        EXPECT_NE(serverIdentity(ssh), serverIdentity(other));

        Persistence::FtpSessionOptions ftp{};
        ftp.host = "example.org";
        ftp.port = 22;
        ftp.users = {{.name = "one"}};
        EXPECT_NE(serverIdentity(ssh), serverIdentity(ftp));

        for (std::string const& proxyHost : {"proxy.example.org", "other.example.org"})
        {
            Persistence::ProxyOptions proxy{};
            proxy.mode = Persistence::ProxyMode::Socks5;
            proxy.host = proxyHost;
            auto sshBehindProxy = ssh;
            sshBehindProxy.proxyOptions = proxy;
            auto ftpBehindProxy = ftp;
            ftpBehindProxy.proxyOptions = proxy;
            EXPECT_NE(serverIdentity(ssh), serverIdentity(sshBehindProxy));
            EXPECT_NE(serverIdentity(ftp), serverIdentity(ftpBehindProxy));
            proxy.host = "third.example.org";
            auto behindAnother = ssh;
            behindAnother.proxyOptions = proxy;
            EXPECT_NE(serverIdentity(behindAnother), serverIdentity(sshBehindProxy));
        }
    }
}
