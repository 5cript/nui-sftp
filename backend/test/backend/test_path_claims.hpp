#pragma once

#include "test_shared_destinations.hpp"

#include <backend/sftp/local_copy_operation.hpp>
#include <backend/sftp/path_claims.hpp>
#include <backend/sftp/remote_copy_operation.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace Test
{
    class PathClaimsTests : public ::testing::Test
    {
      protected:
        using enum PathClaims::Purpose;

        std::shared_ptr<PathClaims::Claim> claim(PathClaims::Uses const& uses, std::string const& name = "claim")
        {
            return claims_->claim(
                uses,
                [this, name]()
                {
                    woken_.push_back(name);
                }
            );
        }

        /**
         * @brief Whether an operation that uses @p later waits for one that uses @p earlier.
         */
        bool waits(PathClaims::Use const& earlier, PathClaims::Use const& later)
        {
            const auto unrelated = tree("/unrelated", Read);
            const auto waitsBehind = [&](PathClaims::Uses const& before)
            {
                const auto first = claim(before);
                const auto second = claim({later});
                EXPECT_FALSE(first->waits());
                EXPECT_EQ(second->awaitedPath(), second->waits() ? earlier.path : std::string{});
                return second->waits();
            };
            const bool waits = waitsBehind({earlier});
            // The side with fewer paths is walked, both ways have to come to the same.
            EXPECT_EQ(waitsBehind({earlier, unrelated}), waits);
            return waits;
        }

        static PathClaims::Use tree(std::string path, PathClaims::Purpose purpose)
        {
            return {.server = "server", .path = std::move(path), .purpose = purpose};
        }

        static PathClaims::Use file(std::string path, PathClaims::Purpose purpose)
        {
            return {.server = "server", .path = std::move(path), .purpose = purpose, .withContent = false};
        }

        std::shared_ptr<PathClaims> claims_{std::make_shared<PathClaims>()};
        std::vector<std::string> woken_{};
    };

    TEST_F(PathClaimsTests, WhatRemovesWaitsForEverybodyAndEverybodyForIt)
    {
        for (const auto purpose : {Read, Write, Remove})
        {
            EXPECT_TRUE(waits(tree("/a", purpose), tree("/a", Remove)));
            EXPECT_TRUE(waits(tree("/a", Remove), tree("/a", purpose)));
            EXPECT_TRUE(waits(file("/a/b/c", purpose), tree("/a", Remove)));
            EXPECT_TRUE(waits(tree("/a", Remove), file("/a/b/c", purpose)));
            EXPECT_TRUE(waits(tree("/a", purpose), file("/a/b/c", Remove)));
            EXPECT_TRUE(waits(file("/a/b/c", Remove), tree("/a", purpose)));
        }
    }

    TEST_F(PathClaimsTests, WhatReadsATreeWaitsForThoseThatWriteThere)
    {
        EXPECT_TRUE(waits(tree("/a", Write), tree("/a", Read)));
        EXPECT_TRUE(waits(file("/a/b", Write), tree("/a", Read)));
        EXPECT_TRUE(waits(tree("/a", Write), tree("/a/b", Read)));
        EXPECT_FALSE(waits(tree("/a", Write), file("/a/b", Read))) << "a file is replaced in one step";
        EXPECT_FALSE(waits(tree("/a", Read), tree("/a", Write)));
        EXPECT_FALSE(waits(tree("/a", Read), tree("/a", Read)));
        EXPECT_FALSE(waits(tree("/a", Write), tree("/a", Write))) << "their files wait one by one";
    }

    TEST_F(PathClaimsTests, OtherPlacesDoNotMeet)
    {
        EXPECT_FALSE(waits(tree("/a", Remove), tree("/ab", Remove)));
        EXPECT_FALSE(waits(tree("/a-b/c", Remove), tree("/a", Remove)));
        EXPECT_FALSE(waits(file("/a", Remove), file("/a/b", Remove))) << "without its content";
        EXPECT_FALSE(waits(file("/a/b", Remove), file("/a", Remove)));
        EXPECT_FALSE(waits(tree("/a", Remove), {.server = "other", .path = "/a", .purpose = Remove}));
        EXPECT_FALSE(waits(tree("/a", Remove), {.path = "/a", .purpose = Remove})) << "this machine";
        EXPECT_FALSE(waits({.server = "z", .path = "/a/b", .purpose = Read}, tree("/a", Remove)));
        EXPECT_FALSE(waits(tree("/a", Remove), {.server = "z", .path = "/a/b", .purpose = Read}));
    }

    TEST_F(PathClaimsTests, AFileIsReadPastItsWritersNextToATreeThatIsRead)
    {
        const auto writer = claim({tree("/a", Write)});
        EXPECT_FALSE(claim({file("/a/b", Read), tree("/c", Read)})->waits());
        EXPECT_TRUE(claim({file("/c", Read), tree("/a/b", Read)})->waits());
    }

    TEST_F(PathClaimsTests, TheRootHoldsEverything)
    {
        EXPECT_TRUE(waits(tree("/", Remove), tree("/a/b", Read)));
        EXPECT_TRUE(waits(tree("/a/b", Read), tree("/", Remove)));
        EXPECT_TRUE(waits(tree("C:/", Remove), tree("C:/a", Read)));
        EXPECT_TRUE(waits(tree("C:/a", Read), tree("C:/", Remove)));
        EXPECT_FALSE(waits(tree("C:/", Remove), tree("D:/a", Read)));
    }

    TEST_F(PathClaimsTests, OneIsWokenOnceTheLastInItsWayLeft)
    {
        auto first = claim({tree("/a/x", Read)});
        auto second = claim({tree("/a/y", Write)});
        auto third = claim({tree("/a", Remove)}, "third");
        const auto fourth = claim({tree("/a/z", Read)}, "fourth");
        EXPECT_EQ(third->awaitedPath(), "/a/x");
        second.reset();
        EXPECT_TRUE(third->waits());
        EXPECT_TRUE(woken_.empty());
        first.reset();
        EXPECT_FALSE(third->waits());
        EXPECT_TRUE(fourth->waits());
        EXPECT_EQ(woken_, std::vector<std::string>{"third"});
        third.reset();
        EXPECT_FALSE(fourth->waits());
        EXPECT_EQ(woken_, (std::vector<std::string>{"third", "fourth"}));
    }

    TEST_F(PathClaimsTests, OneThatIsGoneIsNotWokenAndHoldsNobodyUp)
    {
        auto first = claim({tree("/a", Read)});
        auto second = claim({tree("/a", Remove)}, "second");
        const auto third = claim({tree("/a", Read)}, "third");
        EXPECT_TRUE(third->waits());
        second.reset();
        EXPECT_FALSE(third->waits());
        first.reset();
        EXPECT_EQ(woken_, std::vector<std::string>{"third"});
        EXPECT_EQ(claim({}), nullptr);
    }

    TEST_F(PathClaimsTests, ThoseOfSeveralThreadsNeverMeet)
    {
        std::atomic_int inside{0};
        std::atomic_bool met{false};
        std::atomic_int done{0};
        const auto work = [&]()
        {
            for (int round = 0; round < 200; ++round)
            {
                const auto woken = std::make_shared<std::atomic_bool>(false);
                const auto own = claims_->claim(
                    {tree("/a", Remove)},
                    [woken]()
                    {
                        woken->store(true);
                        woken->notify_all();
                    }
                );
                if (own->waits())
                    woken->wait(false);
                met = met || ++inside != 1 || own->waits();
                --inside;
                ++done;
            }
        };
        {
            std::vector<std::jthread> threads;
            for (int index = 0; index < 4; ++index)
                threads.emplace_back(work);
        }
        EXPECT_FALSE(met);
        EXPECT_EQ(done, 800);
    }

    /**
     * @brief Operations of the queues that use the same paths.
     */
    class HeldUpOperationTests : public SharedDestinationTests
    {
      protected:
        void SetUp() override
        {
            SharedDestinationTests::SetUp();
            if (!IsSkipped())
                fake_->addFile(remote("/home/test/folder/kept"), "kept");
        }

        OperationQueue& addSharingQueue(int parallelism = 2)
        {
            auto& queue = addQueue({}, parallelism);
            runOnStrand(
                [this]()
                {
                    localQueue_->writtenFiles(files_);
                }
            );
            return queue;
        }

        Ids::OperationId removeOnServer(
            OperationQueue& queue,
            std::string const& path,
            SharedData::OperationMode mode = SharedData::OperationMode::Queued
        )
        {
            const auto id = Ids::generateOperationId();
            const auto count = runOnStrand(
                [&]()
                {
                    return queue.addBulkDeleteOperation(
                        fake_,
                        SharedData::BulkDeleteRequest{
                            .entries = {{.target = remote(path), .isDirectory = true}},
                            .mode = mode,
                        },
                        id
                    );
                }
            );
            EXPECT_EQ(count, 1u);
            noteEnd(
                queue,
                id,
                []()
                {
                    return std::string{};
                }
            );
            return id;
        }

        void expectCompleted(Ids::OperationId const& id) const
        {
            ASSERT_TRUE(ended(id));
            auto const& completed = ends_.at(id.value()).completed;
            EXPECT_EQ(completed.reason, SharedData::OperationCompletionReason::Completed)
                << (completed.error ? completed.error->toString() : std::string{});
            EXPECT_TRUE(completed.failedEntries.empty()) << completed.failedEntries.front().second.toString();
        }

        /**
         * @brief Works @p queue and the local one until the local one ended its operation.
         */
        void waitForLocalEnd(Ids::OperationId const& id)
        {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{20};
            while (!std::ranges::contains(completionOrder(), id) && std::chrono::steady_clock::now() < deadline)
                std::this_thread::sleep_for(std::chrono::milliseconds{2});
            EXPECT_TRUE(std::ranges::contains(completionOrder(), id));
        }
    };

    TEST_F(HeldUpOperationTests, ADeleteWaitsForTheUploadIntoTheDirectory)
    {
        auto& one = addSharingQueue();
        auto& other = addSharingQueue();
        const auto uploaded = upload(one, "content", "folder/target");
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(one, "folder/target"));
        const auto removed = removeOnServer(other, "/home/test/folder");
        work(other);
        EXPECT_FALSE(ended(removed));
        EXPECT_TRUE(fake_->exists(remote("/home/test/folder/kept")));

        work(one);
        expectArrived(uploaded, "content");
        work(other);
        expectCompleted(removed);
        EXPECT_FALSE(fake_->exists(remote("/home/test/folder")));
    }

    TEST_F(HeldUpOperationTests, ADeleteBehindADownloadInTheSameQueueWaitsForIt)
    {
        auto& queue = addSharingQueue();
        const auto downloaded = download(queue, "folder/source");
        const auto removed = removeOnServer(queue, "/home/test/folder");
        // Something else goes on meanwhile.
        const auto unrelated = upload(queue, "unrelated", "unrelated");
        work(queue);
        expectArrived(downloaded, "folder/source");
        expectArrived(unrelated, "unrelated");
        expectCompleted(removed);
        EXPECT_FALSE(fake_->exists(remote("/home/test/folder")));
    }

    TEST_F(HeldUpOperationTests, AnUploadWaitsForTheDeleteBeforeIt)
    {
        auto& one = addSharingQueue();
        auto& other = addSharingQueue();
        const auto removed = removeOnServer(one, "/home/test/folder");
        workCycle(one);
        ASSERT_FALSE(ended(removed));
        const auto uploaded = upload(other, "content", "folder/target");
        work(other);
        EXPECT_FALSE(ended(uploaded));
        work(one);
        expectCompleted(removed);
        fake_->addDirectory(remote("/home/test/folder"));
        work(other);
        expectArrived(uploaded, "content");
    }

    TEST_F(HeldUpOperationTests, APriorityDeleteThatWaitsLetsTheOtherQueueGoOn)
    {
        auto& queue = addSharingQueue();
        const auto uploaded = upload(queue, "content", "folder/target");
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(queue, "folder/target"));
        const auto removed = removeOnServer(queue, "/home/test/folder", SharedData::OperationMode::PriorityQueued);
        // Nothing else asks the queue to work.
        workByWakesUntilCompletions(2u);
        expectArrived(uploaded, "content");
        expectCompleted(removed);
    }

    TEST_F(HeldUpOperationTests, OneThatIsCanceledOrLostHoldsNobodyUp)
    {
        for (const bool isLost : {false, true})
        {
            fake_->addFile(remote("/home/test/folder/kept"), "kept");
            auto& one = addSharingQueue();
            auto& other = addSharingQueue();
            const auto uploaded = upload(one, "content", "folder/target");
            ASSERT_NO_FATAL_FAILURE(workUntilWriting(one, "folder/target"));
            const auto removed = removeOnServer(other, "/home/test/folder");
            work(other);
            ASSERT_FALSE(ended(removed));
            if (isLost)
                loseConnection(one);
            else
                cancel(one, uploaded);
            work(one);
            work(other);
            expectCompleted(removed);
        }
    }

    TEST_F(HeldUpOperationTests, ALocalDeleteWaitsForTheUploadThatReadsTheFiles)
    {
        auto& queue = addSharingQueue();
        const auto uploaded = upload(queue, "content");
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(queue));
        const auto source = localDirectory_.path() / "content";
        const auto other = localDirectory_.path() / "other";
        std::filesystem::create_directory(other);
        const auto removeLocally = [this](std::filesystem::path const& path)
        {
            const auto id = Ids::generateOperationId();
            EXPECT_TRUE(runOnStrand(
                [&]()
                {
                    return localQueue_->addDelete({.operationId = id, .targets = {toLocal(path)}, .recursive = true});
                }
            ).has_value());
            return id;
        };
        const auto waiting = removeLocally(source);
        // It goes past the one that waits.
        waitForLocalEnd(removeLocally(other));
        EXPECT_TRUE(std::filesystem::exists(source));

        work(queue);
        expectArrived(uploaded, "content");
        waitForLocalEnd(waiting);
        EXPECT_FALSE(std::filesystem::exists(source));
    }

    TEST_F(HeldUpOperationTests, ABulkHoldsUpWhoeverUsesOneOfItsFiles)
    {
        auto& one = addSharingQueue();
        auto& other = addSharingQueue();
        SharedData::BulkUploadRequest request{};
        for (auto const* const name : {"first", "second", "third"})
            request.entries.push_back({
                .source = writeLocal(name),
                .destination = remote(std::string{"/home/test/folder/"} + name),
                .sizeBytes = contentOf(name).size(),
            });
        const auto bulk = Ids::generateOperationId();
        ASSERT_GT(
            runOnStrand(
                [&]()
                {
                    return one.addBulkUploadOperation(
                        fake_,
                        request,
                        [](std::size_t)
                        {
                            return Ids::generateOperationId();
                        },
                        bulk
                    );
                }
            ),
            0u
        );
        noteEnd(
            one,
            bulk,
            []()
            {
                return std::string{};
            }
        );
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(one, "folder/first"));
        const auto removed = removeOnServer(other, "/home/test/folder");
        work(other);
        EXPECT_FALSE(ended(removed));
        work(one);
        expectCompleted(bulk);
        work(other);
        expectCompleted(removed);
    }

    TEST_F(HeldUpOperationTests, CopiesReadTheirSourcesAndWriteTheirDestinations)
    {
        using enum PathClaims::Purpose;
        const auto shown = [](Operation const& operation)
        {
            std::vector<std::pair<std::string, PathClaims::Purpose>> uses;
            for (auto const& use : operation.uses())
                uses.emplace_back(use.server + use.path, use.purpose);
            return uses;
        };
        using Uses = std::vector<std::pair<std::string, PathClaims::Purpose>>;

        RemoteCopyOperation onServer{
            fake_,
            RemoteCopyOperation::RemoteCopyOperationOptions{
                .entries = {
                    {.source = remote("/a"), .destination = remote("/b")},
                    {.source = remote("/c"), .destination = remote("/c")}
                },
            }
        };
        onServer.fileLine({.files = files_, .server = "server"});
        EXPECT_EQ(shown(onServer), (Uses{{"server/a", Read}, {"server/b", Write}, {"server/c", Read}}));

        const auto source = toLocal(localDirectory_.path() / "source");
        const auto destination = toLocal(localDirectory_.path() / "destination");
        for (const bool move : {false, true})
        {
            LocalCopyOperation locally{{.entries = {{.source = source, .destination = destination}}, .move = move}};
            EXPECT_EQ(shown(locally), (Uses{{source.toUtf8(), move ? Remove : Read}, {destination.toUtf8(), Write}}));
        }
    }
}
