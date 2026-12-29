#pragma once

#include "test_shared_destinations.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace Test
{
    /**
     * @brief Copies and moves within a server that the queue of its session runs.
     */
    class RemoteCopyQueueingTests : public SharedDestinationTests
    {
      protected:
        void SetUp() override
        {
            fake_ = std::make_shared<RemoteIo::Test::FakeRemoteFileSystem>(
                fakeStrand_.get(),
                RemoteIo::Test::FakeRemoteFileSystem::Options{
                    .capabilities =
                        {
                            .canonicalPath = true,
                            .renameSemantics = RemoteIo::RenameSemantics::Replaces,
                            .probeEntries = true,
                            .serverSideCopy = true,
                        },
                    .home = remote("/home/test"),
                }
            );
            SharedDestinationTests::SetUp();
            if (IsSkipped())
                return;
            fake_->addDirectory(remote("/home/test/folder"));
            fake_->addFile(remote("/home/test/first"), contentOf("first"));
            fake_->addFile(remote("/home/test/second"), contentOf("second"));
        }

        Ids::OperationId transfer(OperationQueue& queue, bool move)
        {
            const auto id = Ids::generateOperationId();
            const auto added = runOnStrand(
                [&]()
                {
                    queue.whenProgressing(
                        id,
                        [this](OperationQueue::OperationProgress const& progress)
                        {
                            if (auto const* const bulk = std::get_if<SharedData::BulkProgress>(&progress))
                                progress_.push_back(*bulk);
                        }
                    );
                    return queue.addRemoteCopyOperation(
                        fake_,
                        id,
                        {
                            .entries =
                                {
                                    {.source = remote("/home/test/first"),
                                     .destination = remote("/home/test/folder/first")},
                                    {.source = remote("/home/test/missing"),
                                     .destination = remote("/home/test/folder/missing")},
                                    {.source = remote("/home/test/second"),
                                     .destination = remote("/home/test/folder/second")},
                                },
                            .move = move,
                        }
                    );
                }
            );
            EXPECT_TRUE(added.has_value());
            noteEnd(
                queue,
                id,
                [this]()
                {
                    return fake_->contentOf(remote("/home/test/folder/first")).value_or(std::string{});
                }
            );
            return id;
        }

        /**
         * @brief Expects that @p id brought both files to the folder, told its progress and lists the missing one.
         */
        void expectArrivedWithoutTheMissing(Ids::OperationId const& id) const
        {
            expectArrived(id, "first");
            EXPECT_EQ(fake_->contentOf(remote("/home/test/folder/second")), contentOf("second"));
            auto const& failed = ends_.at(id.value()).completed.failedEntries;
            ASSERT_EQ(failed.size(), 1u);
            EXPECT_EQ(failed.front().first, "/home/test/missing");
            ASSERT_FALSE(progress_.empty());
            EXPECT_EQ(progress_.back().operationId, id);
        }

        std::vector<SharedData::BulkProgress> progress_{};
    };

    TEST_F(RemoteCopyQueueingTests, ItemsAreCopiedAndTheOneThatIsMissingIsListed)
    {
        auto& queue = addQueue();
        const auto id = transfer(queue, false);
        work(queue);
        expectArrivedWithoutTheMissing(id);
        EXPECT_TRUE(fake_->exists(remote("/home/test/first")));
        EXPECT_TRUE(fake_->exists(remote("/home/test/second")));
    }

    TEST_F(RemoteCopyQueueingTests, ItemsAreMovedAndTheOneThatIsMissingIsListed)
    {
        auto& queue = addQueue();
        const auto id = transfer(queue, true);
        work(queue);
        expectArrivedWithoutTheMissing(id);
        EXPECT_FALSE(fake_->exists(remote("/home/test/first")));
        EXPECT_FALSE(fake_->exists(remote("/home/test/second")));
    }

    TEST_F(RemoteCopyQueueingTests, AFileThatIsBeingCopiedHasTheEndingTheSessionGivesUnfinishedUploads)
    {
        Persistence::UploadOptions uploads{};
        uploads.tempFileSuffix = ".unfinished";
        auto& queue = addQueue({.uploadOptions = std::move(uploads)});
        std::vector<std::string> unfinished;
        fake_->failWhen<RemoteIo::CopyFile>(
            [&unfinished](RemoteIo::CopyFile const& copy)
            {
                unfinished.push_back(copy.destination.value());
                return false;
            },
            {}
        );
        const auto id = transfer(queue, false);
        work(queue);
        expectArrived(id, "first");
        ASSERT_EQ(unfinished.size(), 2u);
        for (auto const& path : unfinished)
            EXPECT_TRUE(path.ends_with(".unfinished")) << path;
    }
}
