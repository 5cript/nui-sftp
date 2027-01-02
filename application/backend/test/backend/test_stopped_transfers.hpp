#pragma once

#include "test_shared_destinations.hpp"

#include <remote_io/async/buffer_provider.hpp>

#include <atomic>
#include <cstddef>

namespace Test
{
    /**
     * @brief Transfers that stopped while others have to do with the same destination.
     */
    class StoppedTransferTests : public SharedDestinationTests
    {
      protected:
        using PartialFiles = OperationQueue::PartialFilesOnCancel;
        using State = SharedData::UnfinishedState;

        /** @brief What the opens of a partial file on the server did. */
        struct Opens
        {
            std::atomic_int startedOver{0};
            std::atomic_int continued{0};
        };

        /**
         * @brief Every tab has a list of its own of what did not finish.
         */
        OperationQueue& addTab(int parallelism = 2)
        {
            unfinishedOperations_ = std::make_shared<UnfinishedOperations>();
            return addQueue({}, parallelism);
        }

        static Paths::RemotePath partOf(std::string const& target)
        {
            return remote("/home/test/" + target + ".filepart");
        }

        bool hasPart(std::string const& target) const
        {
            return fake_->exists(partOf(target));
        }

        Ids::OperationId
        uploadBulk(OperationQueue& queue, std::vector<std::string> const& names, std::size_t size = 8u * 1024u)
        {
            SharedData::BulkUploadRequest request{};
            for (auto const& name : names)
            {
                const auto path = localDirectory_.path() / name;
                const std::size_t sizeBytes = name.starts_with("tiny") ? 1u : size;
                std::ofstream{path, std::ios::binary} << std::string(sizeBytes, 'x');
                request.entries.push_back(
                    {.source = toLocal(path), .destination = remote("/home/test/" + name), .sizeBytes = sizeBytes}
                );
            }
            const auto id = Ids::generateOperationId();
            runOnStrand(
                [&]()
                {
                    queue.addBulkUploadOperation(fake_, std::move(request), newId, id);
                }
            );
            noteEnd(queue, id, noContent);
            return id;
        }

        /**
         * @brief @p first and enough others that a bulk is not done with them soon.
         */
        static std::vector<std::string> manyNames(std::string first)
        {
            std::vector<std::string> names{std::move(first)};
            for (int number = 0; number < 60; ++number)
                names.push_back("other" + std::to_string(number));
            return names;
        }

        void cancelAs(OperationQueue& queue, Ids::OperationId const& id, PartialFiles partialFiles)
        {
            runOnStrand(
                [&]()
                {
                    queue.cancel(id, partialFiles);
                }
            );
            work(queue);
        }

        void discard(OperationQueue& queue, Ids::OperationId const& id)
        {
            runOnStrand(
                [&]()
                {
                    queue.discardKept(fake_, id);
                }
            );
            work(queue);
        }

        void resume(OperationQueue& queue, Ids::OperationId const& id, std::function<std::string()> content = noContent)
        {
            runOnStrand(
                [&]()
                {
                    const auto resumed = queue.resumeInterrupted(fake_, id);
                    EXPECT_TRUE(resumed.has_value()) << resumed.error().toString();
                }
            );
            noteEnd(queue, id, std::move(content));
        }

        /**
         * @brief What a session does when it is cut off while a step of @p queue waits for an answer that opens a file.
         */
        void loseConnectionDuringAnOpen(OperationQueue& queue, std::string const& path)
        {
            const auto opens = std::make_shared<std::atomic_int>(0);
            const auto isCut = std::make_shared<std::atomic_bool>(true);
            fake_->failWhen<RemoteIo::OpenFile>(
                [opens, isCut, path](RemoteIo::OpenFile const& open)
                {
                    if (!*isCut || open.path.value() != path)
                        return false;
                    ++*opens;
                    return true;
                },
                {.kind = RemoteIo::RemoteErrorKind::ConnectionLost, .message = "cut off"}
            );
            for (int cycle = 0; cycle < 100 && *opens == 0; ++cycle)
            {
                runOnStrand(
                    [&queue]()
                    {
                        queue.work();
                        queue.takeBackBatch();
                    }
                );
            }
            ASSERT_GT(*opens, 0);
            loseConnection(queue);
            *isCut = false;
        }

        std::shared_ptr<Opens> countOpens(Paths::RemotePath const& part)
        {
            auto opens = std::make_shared<Opens>();
            fake_->failWhen<RemoteIo::OpenFile>(
                [opens, part](RemoteIo::OpenFile const& open)
                {
                    if (open.path == part && contains(open.mode, RemoteIo::OpenMode::Write))
                        ++(contains(open.mode, RemoteIo::OpenMode::Truncate) ? opens->startedOver : opens->continued);
                    return false;
                },
                {}
            );
            return opens;
        }

        State endOf(Ids::OperationId const& id) const
        {
            return ends_.at(id.value()).completed.unfinished;
        }

        static Ids::OperationId newId(std::size_t)
        {
            return Ids::generateOperationId();
        }

        static std::string noContent()
        {
            return {};
        }
    };

    TEST_F(StoppedTransferTests, OneThatWaitedStillReplacesTheOtherFileWhenTheCutFailsItsStep)
    {
        auto& one = addQueue();
        auto& other = addQueue();
        const auto firstUpload = upload(one, "first");
        const auto firstDownload = download(one, "first source", "local");
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(one));
        const auto secondUpload = upload(other, "second");
        work(other);
        work(one);
        expectArrived(firstUpload, "first");
        expectArrived(firstDownload, "first source");
        ASSERT_FALSE(ended(secondUpload));
        ASSERT_NO_FATAL_FAILURE(loseConnectionDuringAnOpen(other, "/home/test/target.filepart"));

        auto& again = addQueue();
        resumeUpload(again, secondUpload);
        work(again);
        expectArrived(secondUpload, "second");
    }

    TEST_F(StoppedTransferTests, ADownloadThatWaitedStillReplacesTheOtherFileWhenTheCutFailsItsStep)
    {
        auto& one = addQueue();
        auto& other = addQueue();
        const auto first = download(one, "first");
        const auto second = download(other, "second");
        work(one);
        expectArrived(first, "first");
        ASSERT_FALSE(ended(second));
        ASSERT_NO_FATAL_FAILURE(loseConnectionDuringAnOpen(other, "/home/test/second"));

        auto& again = addQueue();
        resume(
            again,
            second,
            [this]()
            {
                return readLocal("target");
            }
        );
        work(again);
        expectArrived(second, "second");
    }

    TEST_F(StoppedTransferTests, AFailedUploadStillTellsWhatItLeft)
    {
        auto operation = imageUpload('a');
        ASSERT_TRUE(workUntil(
            *operation,
            [this]()
            {
                return remotePart().size() > 30u * 1024u;
            }
        ));
        std::filesystem::resize_file(localDirectory_.path() / "a", 40u * 1024u);
        ASSERT_FALSE(runToEnd(*operation).has_value());
        EXPECT_EQ(operation->partialFilesAfterLoss().remote, std::vector{partOf("target")});
        ASSERT_EQ(operation->turnsForLater().size(), 1u);

        auto other = imageUpload('b');
        ASSERT_TRUE(workUntil(
            *other,
            [this]()
            {
                return remotePart().starts_with('b');
            }
        ));
        other->keepPartialFiles();
        std::ignore = other->cancel(true);
        // It leaves the line behind what is queued on the strand.
        ASSERT_EQ(
            fake_
                ->performPromise(
                    []()
                    {
                        return true;
                    }
                )
                .wait_for(std::chrono::seconds{5}),
            std::future_status::ready
        );
        EXPECT_TRUE(operation->partialFilesAfterLoss().empty()) << "it is the one of the other upload now";
    }

    TEST_F(StoppedTransferTests, CancelingAFailedUploadLeavesThePartToTheOneThatWritesItNow)
    {
        auto operation = imageUpload('a');
        ASSERT_TRUE(workUntil(
            *operation,
            [this]()
            {
                return remotePart().size() > 30u * 1024u;
            }
        ));
        std::filesystem::resize_file(localDirectory_.path() / "a", 40u * 1024u);
        ASSERT_FALSE(runToEnd(*operation).has_value());
        auto other = imageUpload('b');
        ASSERT_TRUE(workUntil(
            *other,
            [this]()
            {
                return remotePart().starts_with('b');
            }
        ));

        operation->deletePartialFiles();
        std::ignore = operation->cancel(true);
        const auto result = runToEnd(*other);
        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_TRUE(fake_->contentOf(remote("/home/test/target")) == imageOf('b'));
    }

    TEST_F(StoppedTransferTests, AResumedBulkStillOwnsThePartOfAFileThatWaits)
    {
        auto& one = addTab();
        const auto id = uploadBulk(one, {"a"});
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(one, "a"));
        loseConnection(one);
        // Another transfer that is about to write.
        auto other = files_->queue({
            .destination = {.server = "server", .path = "/home/test/a"},
            .partialFile = partOf("a").value(),
            .source = {.path = "other"},
        });
        other->lineUp({});
        auto& again = addQueue();
        resume(again, id);
        work(again);
        ASSERT_FALSE(ended(id));

        cancelAs(again, id, PartialFiles::Kept);
        ASSERT_TRUE(ended(id));
        EXPECT_EQ(endOf(id), State::Kept);
        other.reset();
        discard(again, id);
        EXPECT_FALSE(hasPart("a"));
    }

    TEST_F(StoppedTransferTests, DownloadsOfOnePathOfTwoServersDoNotMix)
    {
        const auto otherServer = std::make_shared<RemoteIo::Test::FakeRemoteFileSystem>(
            fakeStrand_.get(), RemoteIo::Test::FakeRemoteFileSystem::Options{}
        );
        const auto source = remote("/home/test/database");
        fake_->addFile(source, imageOf('a'));
        otherServer->addFile(source, imageOf('b'));
        const auto downloadFrom = [&](auto const& fileSystem, std::string server)
        {
            auto operation = std::make_unique<DownloadOperation>(
                fileSystem,
                DownloadOperation::DownloadOperationOptions{
                    .remotePath = source,
                    .localPath = toLocal(localDirectory_.path() / "target"),
                    .doCleanup = false,
                    .bigFileOptimized = false,
                }
            );
            operation->fileLine({.files = files_, .server = std::move(server)});
            return operation;
        };
        auto first = downloadFrom(fake_, "production");
        ASSERT_TRUE(workUntil(
            *first,
            [this]()
            {
                return readLocal("target.filepart").size() > 90u * 1024u;
            }
        ));
        const auto turns = first->turnsForLater();
        std::ignore = first->cancel(true);

        auto second = downloadFrom(otherServer, "staging");
        const auto result = runToEnd(*second);
        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_TRUE(readLocal("target") == imageOf('b')) << "the file has parts of both";
    }

    TEST_F(StoppedTransferTests, OneThatWaitedContinuesThePartOfTheSameSource)
    {
        auto first = imageUpload('a');
        auto second = imageUpload('a');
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

        const auto opens = countOpens(partOf("target"));
        const auto result = runToEnd(*second);
        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(opens->continued, 1);
        EXPECT_EQ(opens->startedOver, 0);
        EXPECT_TRUE(fake_->contentOf(remote("/home/test/target")) == imageOf('a'));
    }

    TEST_F(StoppedTransferTests, DiscardingOneLeavesThePartThatAnotherTabContinuedFromTheSameSource)
    {
        auto& one = addTab();
        auto& other = addTab();
        const auto first = upload(one, "same");
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(one));
        const auto second = upload(other, "same");
        work(other);
        cancelAs(one, first, PartialFiles::Kept);
        const auto opens = countOpens(partOf("target"));
        for (int cycle = 0; cycle < 100 && opens->continued + opens->startedOver == 0; ++cycle)
            workCycle(other);
        ASSERT_FALSE(ended(second));
        cancelAs(other, second, PartialFiles::Kept);
        ASSERT_TRUE(hasPart("target"));

        discard(one, first);
        EXPECT_TRUE(hasPart("target"));
        discard(other, second);
        EXPECT_FALSE(hasPart("target"));
    }

    TEST_F(StoppedTransferTests, DiscardingABulkTakesThePartOfAFileThatFailed)
    {
        for (const bool byDiscard : {true, false})
        {
            auto& queue = addTab();
            const auto id = uploadBulk(queue, manyNames("bad"), 15u * 1024u);
            for (int cycle = 0; cycle < 100 && !hasPart("bad"); ++cycle)
                workCycle(queue);
            ASSERT_TRUE(hasPart("bad"));
            std::filesystem::resize_file(localDirectory_.path() / "bad", 9000u);
            for (int cycle = 0; cycle < 25; ++cycle)
                workCycle(queue);
            ASSERT_FALSE(ended(id));
            ASSERT_FALSE(std::ranges::contains(files_->partialFiles("server"), partOf("bad").value()))
                << "it did not fail yet";

            cancelAs(queue, id, byDiscard ? PartialFiles::Kept : PartialFiles::Deleted);
            if (byDiscard)
                discard(queue, id);
            EXPECT_FALSE(hasPart("bad"));
        }
    }

    TEST_F(StoppedTransferTests, DiscardingABulkTakesThePartOfAFileThatWasPutBack)
    {
        auto& queue = addTab();
        std::vector<RemoteIo::BufferLease> leases{};
        for (const std::size_t size : {std::size_t{8u * 1024u}, std::size_t{1u}})
        {
            for (auto lease = fake_->bufferProvider().lease(size); lease; lease = fake_->bufferProvider().lease(size))
                leases.push_back(std::move(lease));
        }
        const auto id = uploadBulk(queue, manyNames("first"));
        for (int cycle = 0; cycle < 20; ++cycle)
            workCycle(queue);
        ASSERT_TRUE(hasPart("first"));
        ASSERT_FALSE(ended(id));

        cancelAs(queue, id, PartialFiles::Kept);
        EXPECT_EQ(endOf(id), State::Kept);
        discard(queue, id);
        EXPECT_FALSE(hasPart("first"));
    }

    TEST_F(StoppedTransferTests, AResumedBulkLeavesThePartOfAFileItIsDoneWithToTheOtherTab)
    {
        auto& one = addTab();
        const auto id = uploadBulk(one, manyNames("a"));
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(one, "a"));
        loseConnection(one);
        ASSERT_TRUE(hasPart("a"));
        auto& again = addQueue();
        resume(again, id);
        for (int cycle = 0; cycle < 200 && !fake_->exists(remote("/home/test/a")); ++cycle)
            workCycle(again);
        ASSERT_TRUE(fake_->exists(remote("/home/test/a")));
        ASSERT_FALSE(ended(id));

        removeRemote("/home/test/a");
        auto& other = addTab();
        const auto otherId = upload(other, "of the other", "a");
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(other, "a"));
        cancelAs(other, otherId, PartialFiles::Kept);
        ASSERT_TRUE(hasPart("a"));
        ASSERT_FALSE(ended(id));

        cancelAs(again, id, PartialFiles::Deleted);
        EXPECT_TRUE(hasPart("a"));
    }

    TEST_F(StoppedTransferTests, ACanceledBulkThatDidNotStartAgainLeavesThePartAnotherTabWroteSince)
    {
        for (const bool wroteSince : {true, false})
        {
            auto& one = addTab();
            const auto id = uploadBulk(one, manyNames("a"));
            ASSERT_NO_FATAL_FAILURE(workUntilWriting(one, "a"));
            loseConnection(one);
            auto& again = addQueue();
            auto& other = addTab();
            if (wroteSince)
            {
                const auto otherId = upload(other, "of the other", "a");
                ASSERT_NO_FATAL_FAILURE(workUntilWriting(other, "a"));
                cancelAs(other, otherId, PartialFiles::Kept);
            }
            ASSERT_TRUE(hasPart("a"));
            resume(again, id);
            cancelAs(again, id, PartialFiles::Deleted);
            EXPECT_EQ(hasPart("a"), wroteSince);
            if (wroteSince)
                removeRemote("/home/test/a.filepart");
        }
    }

    TEST_F(StoppedTransferTests, ABulkThatGoesOnKnowsThatAnotherSourceWroteThePart)
    {
        enum class Stop
        {
            Canceled,
            Lost,
            LostDuringAStep,
        };
        const auto opens = countOpens(partOf("a"));
        // The last one starts once the others are done, while the first is under way.
        const std::vector<std::string> names{"a", "tiny0", "tiny1", "tiny2"};
        for (const auto stop : {Stop::Canceled, Stop::Lost, Stop::LostDuringAStep})
        {
            for (const bool anotherWrote : {true, false})
            {
                // Enough for a bulk to have several files under way.
                auto& one = addTab(4);
                const auto id = uploadBulk(one, names, 12u * 1024u);
                ASSERT_NO_FATAL_FAILURE(workUntilWriting(one, "a"));
                if (stop == Stop::Canceled)
                    cancelAs(one, id, PartialFiles::Kept);
                else if (stop == Stop::Lost)
                    loseConnection(one);
                else
                    ASSERT_NO_FATAL_FAILURE(loseConnectionDuringAnOpen(one, partOf("tiny2").value()));
                auto& again = stop == Stop::Canceled ? one : addQueue();
                if (anotherWrote)
                {
                    auto& other = addTab();
                    // The same content, only the list tells that it is another source.
                    const auto source = localDirectory_.path() / "same content";
                    std::ofstream{source, std::ios::binary} << std::string(12u * 1024u, 'x');
                    const auto otherId = Ids::generateOperationId();
                    runOnStrand(
                        [&]()
                        {
                            const auto added = other.addUploadOperation(
                                fake_, otherId, toLocal(source), remote("/home/test/a"), false, false, false, false
                            );
                            EXPECT_TRUE(added.has_value());
                        }
                    );
                    ASSERT_NO_FATAL_FAILURE(workUntilWriting(other, "a"));
                    for (int cycle = 0; cycle < 3; ++cycle)
                        workCycle(other);
                    cancelAs(other, otherId, PartialFiles::Kept);
                    // Nobody else remembers it then.
                    other.forgetKept(otherId);
                    work(other);
                }
                ASSERT_TRUE(hasPart("a")) << static_cast<int>(stop);
                opens->startedOver = 0;
                opens->continued = 0;
                ends_.erase(id.value());
                if (stop == Stop::Canceled)
                {
                    runOnStrand(
                        [&]()
                        {
                            EXPECT_TRUE(again.continueKept(fake_, id).has_value());
                        }
                    );
                    noteEnd(again, id, noContent);
                }
                else
                {
                    resume(again, id);
                }
                work(again);
                ASSERT_TRUE(ended(id));
                EXPECT_EQ(opens->startedOver, anotherWrote ? 1 : 0) << static_cast<int>(stop);
                EXPECT_EQ(opens->continued, anotherWrote ? 0 : 1) << static_cast<int>(stop);
                for (auto const& name : names)
                    removeRemote("/home/test/" + name);
            }
        }
    }

    TEST_F(StoppedTransferTests, ACanceledBulkDownloadKeepsThePartsItWasAskedToKeep)
    {
        auto& queue = addTab();
        SharedData::BulkDownloadRequest request{};
        for (std::string const& name : {"one", "two"})
        {
            const auto source = remote("/home/test/" + name);
            fake_->addFile(source, contentOf(name));
            request.entries.push_back({
                .source = source,
                .destination = toLocal(localDirectory_.path() / name),
                .sizeBytes = contentOf(name).size(),
            });
        }
        const auto id = Ids::generateOperationId();
        runOnStrand(
            [&]()
            {
                queue.addBulkDownloadOperation(fake_, std::move(request), newId, id);
            }
        );
        noteEnd(queue, id, noContent);
        const auto part = localDirectory_.path() / "one.filepart";
        for (int cycle = 0; cycle < 100 && !std::filesystem::exists(part); ++cycle)
            workCycle(queue);
        ASSERT_TRUE(std::filesystem::exists(part));

        cancelAs(queue, id, PartialFiles::Kept);
        EXPECT_EQ(endOf(id), State::Kept);
        EXPECT_TRUE(std::filesystem::exists(part));
        discard(queue, id);
        EXPECT_FALSE(std::filesystem::exists(part));
    }

    TEST_F(StoppedTransferTests, OneThatNeverWroteCanContinueButKeptNoPartialFiles)
    {
        auto& one = addTab();
        auto& other = addTab();
        const auto writing = upload(one, "writing");
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(one));
        const auto waiting = upload(other, "waiting");
        work(other);
        cancelAs(other, waiting, PartialFiles::Kept);
        cancelAs(one, writing, PartialFiles::Kept);
        ASSERT_TRUE(ended(waiting) && ended(writing));
        EXPECT_EQ(endOf(waiting), State::Stopped);
        EXPECT_EQ(endOf(writing), State::Kept);

        ends_.clear();
        runOnStrand(
            [&]()
            {
                EXPECT_TRUE(other.continueKept(fake_, waiting).has_value());
            }
        );
        noteEnd(
            other,
            waiting,
            [this]()
            {
                return fake_->contentOf(remote("/home/test/target")).value_or(std::string{});
            }
        );
        work(other);
        expectArrived(waiting, "waiting");
    }
}
