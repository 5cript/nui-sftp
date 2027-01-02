#pragma once

#include "test_shared_destinations.hpp"

#include <backend/sftp/local_copy_operation.hpp>
#include <backend/sftp/path_claims.hpp>
#include <backend/sftp/remote_copy_operation.hpp>
#include <backend/sftp/rename_operation.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifndef _WIN32
#    include <sys/stat.h>
#    include <unistd.h>
#endif

namespace Test
{
    class PathClaimsTests : public ::testing::Test
    {
      protected:
        using enum PathClaims::Purpose;
        using enum SharedData::AwaitedState;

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
                EXPECT_EQ(second->awaited().path, second->waits() ? earlier.path : std::string{});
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

        /**
         * @brief Ends an operation that got everything done. One that only goes failed.
         */
        static void complete(std::shared_ptr<PathClaims::Claim>& claim)
        {
            claim->complete();
            claim.reset();
        }

        std::shared_ptr<PathClaims> claims_{std::make_shared<PathClaims>()};
        std::vector<std::string> woken_{};
    };

    TEST_F(PathClaimsTests, WhatRemovesWaitsForEverybodyAndEverybodyForIt)
    {
        for (const auto purpose : {Read, Write, Remove, Move})
        {
            EXPECT_TRUE(waits(tree("/a", purpose), tree("/a", Move)));
            EXPECT_TRUE(waits(tree("/a", Move), file("/a/b/c", purpose)));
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
        EXPECT_EQ(third->awaited().path, "/a/x");
        complete(second);
        EXPECT_TRUE(third->waits());
        EXPECT_TRUE(woken_.empty());
        complete(first);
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

    TEST_F(PathClaimsTests, WhoDeletesWhatAFailedOneDidNotGetDoneStaysHeldUp)
    {
        for (const auto purpose : {Read, Move})
        {
            for (
                auto const& [source, deleted] : {
                    std::pair{tree("/a", purpose), tree("/a", Remove)},
                    std::pair{tree("/a", purpose), file("/a/b", Remove)},
                    std::pair{file("/a/b", purpose), tree("/a", Remove)},
                }
            )
            {
                auto failed = claim({tree("/other", Write), source});
                const auto waiting = claim({deleted}, "waiting");
                woken_.clear();
                failed.reset();
                EXPECT_TRUE(waiting->waits()) << source.path << deleted.path;
                EXPECT_EQ(waiting->awaited(), (PathClaims::Awaited{.path = source.path, .state = Failed}));
                EXPECT_EQ(woken_, std::vector<std::string>{"waiting"}) << "it has to tell the reason";
            }
        }
    }

    TEST_F(PathClaimsTests, WhoLosesNothingGoesOnAfterAFailure)
    {
        const auto goesOn = [this](PathClaims::Uses const& earlier, PathClaims::Use const& later)
        {
            auto failed = claim(earlier);
            const auto waiting = claim({later});
            EXPECT_TRUE(waiting->waits());
            failed.reset();
            return !waiting->waits();
        };
        EXPECT_TRUE(goesOn({tree("/a", Read), tree("/b", Write)}, tree("/b", Remove))) << "only where it wrote";
        EXPECT_TRUE(goesOn({tree("/a", Read)}, tree("/a", Move))) << "what is moved is not lost";
        EXPECT_TRUE(goesOn({tree("/a", Remove)}, tree("/a", Remove)));
        EXPECT_TRUE(goesOn({tree("/a", Remove)}, tree("/a", Write)));
        EXPECT_TRUE(goesOn({tree("/a", Write)}, tree("/a", Read)));
    }

    TEST_F(PathClaimsTests, WhoDeletesWhatWasMovedAfterAFailureStaysHeldUp)
    {
        auto failed = claim({tree("/a", Read), tree("/server", Write)});
        const auto moved = claim({tree("/a", Move), tree("/b", Write)});
        const auto movedAgain = claim({tree("/b", Move), tree("/c", Remove)});
        const auto elsewhere = claim({tree("/d", Move), tree("/e", Write)});
        const auto waiting = claim({tree("/c", Remove)}, "waiting");
        const auto unrelated = claim({tree("/e", Remove)});
        const auto reads = claim({tree("/c", Read)});
        failed.reset();
        EXPECT_FALSE(moved->waits());
        EXPECT_EQ(waiting->awaited(), (PathClaims::Awaited{.path = "/c", .state = Failed}));
        EXPECT_TRUE(std::ranges::contains(woken_, "waiting"));
        EXPECT_EQ(unrelated->awaited().state, Running);
        EXPECT_EQ(reads->awaited().state, Running);
        moved->complete();
        EXPECT_FALSE(movedAgain->waits());
        movedAgain->complete();
        EXPECT_TRUE(waiting->waits());
        EXPECT_FALSE(reads->waits());
    }

    TEST_F(PathClaimsTests, AnEntryThatIsDoneSaysNothingAboutTheWholeDirectory)
    {
        const auto tree = claim({this->tree("/a", Read)});
        const auto waiting = claim({this->tree("/a", Remove)});
        tree->drop({{"server", "/a"}});
        EXPECT_TRUE(waiting->waits());
        tree->complete();
        EXPECT_FALSE(waiting->waits());
    }

    TEST_F(PathClaimsTests, MovesInACircleEndTheSearchForDeletes)
    {
        auto failed = claim({tree("/a", Read)});
        const auto there = claim({tree("/a", Move), tree("/b", Remove)});
        const auto back = claim({tree("/b", Move), tree("/a", Remove)});
        const auto waiting = claim({tree("/a", Remove)});
        failed.reset();
        EXPECT_FALSE(there->waits());
        EXPECT_EQ(back->awaited().state, Failed) << "it replaces what is there";
        EXPECT_EQ(waiting->awaited().state, Failed);
    }

    TEST_F(PathClaimsTests, OneThatIsHeldUpByAFailureHoldsNobodyUp)
    {
        auto failed = claim({tree("/a", Read)});
        const auto stuck = claim({tree("/a", Remove)});
        const auto before = claim({tree("/a", Read)}, "before");
        EXPECT_TRUE(before->waits());
        failed.reset();
        EXPECT_FALSE(before->waits());
        EXPECT_TRUE(std::ranges::contains(woken_, "before"));
        stuck->goAheadOf(*before);
        EXPECT_FALSE(before->waits());
        EXPECT_FALSE(claim({tree("/a", Read)})->waits());
        EXPECT_TRUE(stuck->waits());
    }

    TEST_F(PathClaimsTests, TheOneThatMattersMostIsNamed)
    {
        const auto running = claim({tree("/a/1", Read)});
        const auto interrupted = claim({tree("/a/2", Read)});
        auto failed = claim({tree("/a/3", Read)});
        const auto waiting = claim({tree("/a", Remove)}, "waiting");
        EXPECT_EQ(waiting->awaited(), (PathClaims::Awaited{.path = "/a/1", .state = Running}));
        interrupted->interrupted(true);
        EXPECT_EQ(waiting->awaited(), (PathClaims::Awaited{.path = "/a/2", .state = Interrupted}));
        EXPECT_EQ(woken_, std::vector<std::string>{"waiting"});
        failed.reset();
        EXPECT_EQ(waiting->awaited(), (PathClaims::Awaited{.path = "/a/3", .state = Failed}));
        interrupted->interrupted(false);
        EXPECT_EQ(waiting->awaited().state, Failed);
    }

    TEST_F(PathClaimsTests, WhatIsDoneWithHoldsNobodyUp)
    {
        // The uses of either side may be the ones that are searched.
        for (const bool hasMany : {false, true})
        {
            woken_.clear();
            const auto bulk = claim({file("/a/1", Read), file("/a/2", Read), file("/a/3", Read)});
            PathClaims::Uses uses{file("/a/1", Remove), file("/a/3", Remove)};
            if (hasMany)
                uses.append_range(PathClaims::Uses{file("/b/1", Remove), file("/b/2", Remove)});
            const auto waiting = claim(uses, "waiting");
            const auto unrelated = claim({file("/a/2", Remove)}, "unrelated");
            bulk->drop({{"server", "/a/2"}});
            EXPECT_EQ(woken_, std::vector<std::string>{"unrelated"});
            EXPECT_EQ(waiting->awaited().path, "/a/1");
            bulk->drop({{"server", "/a/1"}});
            EXPECT_EQ(waiting->awaited().path, "/a/3");
            EXPECT_FALSE(claim({file("/a/1", Read)})->waits() && !waiting->waits());
            bulk->drop({{"server", "/a/3"}});
            EXPECT_FALSE(waiting->waits());
            EXPECT_EQ(woken_, (std::vector<std::string>{"unrelated", "waiting"}));
        }
    }

    TEST_F(PathClaimsTests, WhatIsUsedTwiceIsDoneWithOnceBothAre)
    {
        const auto bulk = claim({file("/a", Read), file("/a", Read)});
        const auto waiting = claim({file("/a", Remove)});
        bulk->drop({{"server", "/a"}});
        EXPECT_TRUE(waiting->waits());
        bulk->drop({{"server", "/a"}});
        EXPECT_FALSE(waiting->waits());
    }

    TEST_F(PathClaimsTests, OneThatGoesAheadIsWaitedFor)
    {
        const auto running = claim({tree("/a/x", Read)});
        const auto written = claim({tree("/a", Remove)}, "written");
        const auto read = claim({tree("/a/x", Write)}, "read");
        EXPECT_TRUE(read->waits());
        read->goAheadOf(*written);
        EXPECT_FALSE(read->waits());
        EXPECT_EQ(woken_, std::vector<std::string>{"read"});
        EXPECT_TRUE(written->waits());
        written->goAheadOf(*read);
        EXPECT_TRUE(read->waits());
        EXPECT_EQ(written->awaited().path, "/a/x");
    }

    TEST_F(PathClaimsTests, NobodyGoesAheadOfOneThatAThirdItWaitsForWaitsFor)
    {
        auto first = claim({tree("/a", Remove)});
        const auto third = claim({tree("/a/x", Read), tree("/b/x", Read)});
        const auto last = claim({tree("/b", Remove), tree("/a/y", Write)}, "last");
        last->goAheadOf(*first);
        EXPECT_FALSE(first->waits());
        EXPECT_TRUE(third->waits());
        EXPECT_TRUE(last->waits());
        first.reset();
        EXPECT_FALSE(third->waits());
        EXPECT_TRUE(last->waits());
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
                // It may be woken for a change before it is free.
                while (own->waits())
                {
                    woken->wait(false);
                    woken->store(false);
                }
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
            unfinishedOperations_ = std::make_shared<UnfinishedOperations>();
            if (!IsSkipped())
                fake_->addFile(remote("/home/test/folder/kept"), "kept");
        }

        OperationQueue& addSharingQueue(Persistence::SftpOptions options = {}, int parallelism = 2)
        {
            auto& queue = addQueue(std::move(options), parallelism);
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

        Ids::OperationId removeLocally(std::filesystem::path const& path)
        {
            const auto id = Ids::generateOperationId();
            EXPECT_TRUE(runOnStrand(
                [&]()
                {
                    return localQueue_->addDelete({.operationId = id, .targets = {toLocal(path)}, .recursive = true});
                }
            ).has_value());
            return id;
        }

        /**
         * @brief Expects that the delete of @p path is all that is left in the local queue.
         */
        void expectWaitsLocally(std::filesystem::path const& path)
        {
            // One that nothing holds up goes past it, so the queue looked at the first one meanwhile.
            const auto other = localDirectory_.path() / "goes past";
            std::filesystem::create_directory(other);
            waitForLocalEnd(removeLocally(other));
            EXPECT_TRUE(std::filesystem::exists(path));
            EXPECT_EQ(
                runOnStrand(
                    [this]()
                    {
                        return localQueue_->operationCount();
                    }
                ),
                1u
            );
        }

        /**
         * @brief Queues the upload of the files @p names into the directory @p directory of the server.
         */
        Ids::OperationId uploadBulk(
            OperationQueue& queue,
            std::vector<std::string> const& names,
            std::string const& directory = "/home/test/folder/",
            SharedData::OperationMode mode = SharedData::OperationMode::Queued
        )
        {
            SharedData::BulkUploadRequest request{.mode = mode};
            for (auto const& name : names)
                request.entries.push_back({
                    .source = writeLocal(name),
                    .destination = remote(directory + name),
                    .sizeBytes = contentOf(name).size(),
                });
            const auto bulk = Ids::generateOperationId();
            const auto count = runOnStrand(
                [&]()
                {
                    return queue.addBulkUploadOperation(
                        fake_,
                        request,
                        [](std::size_t)
                        {
                            return Ids::generateOperationId();
                        },
                        bulk
                    );
                }
            );
            EXPECT_GT(count, 0u);
            noteEnd(
                queue,
                bulk,
                []()
                {
                    return std::string{};
                }
            );
            return bulk;
        }

        /**
         * @brief Queues the upload of the local directory @p directory to one of the same name in /home/test.
         */
        Ids::OperationId uploadTree(OperationQueue& queue, std::filesystem::path const& directory)
        {
            const SharedData::BulkUploadRequest request{
                .entries = {
                    {.source = toLocal(directory),
                        .destination = remote("/home/test/" + directory.filename().string()),
                        .isDirectory = true}
                },
            };
            return addTree(
                queue,
                [&](auto const& idFor, Ids::OperationId const& bulk)
                {
                    return queue.addBulkUploadOperation(fake_, request, idFor, bulk);
                }
            );
        }

        /**
         * @brief Queues the download of the directory @p source to the local directory @p directory.
         */
        Ids::OperationId
        downloadTree(OperationQueue& queue, std::string const& source, std::filesystem::path const& directory)
        {
            const SharedData::BulkDownloadRequest request{
                .entries = {{.source = remote(source), .destination = toLocal(directory), .isDirectory = true}},
            };
            return addTree(
                queue,
                [&](auto const& idFor, Ids::OperationId const& bulk)
                {
                    return queue.addBulkDownloadOperation(fake_, request, idFor, bulk);
                }
            );
        }

        template <typename AddT>
        Ids::OperationId addTree(OperationQueue& queue, AddT const& add)
        {
            const auto bulk = Ids::generateOperationId();
            runOnStrand(
                [&]()
                {
                    return add(
                        [&bulk](std::size_t)
                        {
                            return bulk;
                        },
                        bulk
                    );
                }
            );
            noteEndOnly(queue, bulk);
            return bulk;
        }

        void noteEndOnly(OperationQueue& queue, Ids::OperationId const& id)
        {
            noteEnd(
                queue,
                id,
                []()
                {
                    return std::string{};
                }
            );
        }

        /**
         * @brief Loses the connection of @p queue and goes on with @p id if it had not ended.
         */
        void loseAndResume(OperationQueue& queue, Ids::OperationId const& id)
        {
            if (ended(id))
                return;
            loseConnection(queue);
            const auto resumed = runOnStrand(
                [&]()
                {
                    return queue.resumeInterrupted(fake_, id);
                }
            );
            EXPECT_TRUE(resumed.has_value()) << resumed.error().toString();
            noteEndOnly(queue, id);
        }

        std::vector<std::string> failedPaths(Ids::OperationId const& id) const
        {
            std::vector<std::string> paths{};
            if (!ended(id))
                return paths;
            for (auto const& [path, error] : ends_.at(id.value()).completed.failedEntries)
                paths.push_back(path);
            return paths;
        }

        void pauseQueue(OperationQueue& queue, bool pause)
        {
            runOnStrand(
                [&]()
                {
                    queue.paused(pause);
                }
            );
        }

        /**
         * @brief What the next one would wait for that deletes the local @p path.
         */
        SharedData::AwaitedState stateOfWhoUses(std::filesystem::path const& path)
        {
            const auto claim =
                files_->claims().claim({{.path = toLocal(path).toUtf8(), .purpose = PathClaims::Purpose::Remove}}, {});
            EXPECT_TRUE(claim->waits());
            return claim->awaited().state;
        }

        void copyLocally(std::vector<SharedData::LocalCopyEntry> entries, bool move = false)
        {
            const auto added = runOnStrand(
                [&]()
                {
                    return localQueue_->addCopy({
                        .operationId = Ids::generateOperationId(),
                        .request = {.entries = std::move(entries), .move = move},
                    });
                }
            );
            EXPECT_TRUE(added.has_value()) << added.error();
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

    TEST_F(HeldUpOperationTests, TheEndOfTheEarlierOneWakesTheQueueOfTheDelete)
    {
        auto& one = addSharingQueue();
        auto& other = addSharingQueue();
        upload(one, "content", "folder/target");
        const auto removed = removeOnServer(other, "/home/test/folder");
        work(other);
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
        work(one);
        runOnStrand([]() {});
        EXPECT_GT(*woken, 0);
        work(other);
        expectCompleted(removed);
    }

    TEST_F(HeldUpOperationTests, OneThatIsCanceledHoldsNobodyUp)
    {
        auto& one = addSharingQueue();
        auto& other = addSharingQueue();
        const auto uploaded = upload(one, "content", "folder/target");
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(one, "folder/target"));
        const auto removed = removeOnServer(other, "/home/test/folder");
        work(other);
        ASSERT_FALSE(ended(removed));
        cancel(one, uploaded);
        work(one);
        work(other);
        expectCompleted(removed);
    }

    TEST_F(HeldUpOperationTests, ADeleteWaitsForAnInterruptedUploadUntilThatGoesOnAndEnds)
    {
        auto& queue = addSharingQueue();
        auto& other = addSharingQueue();
        const auto uploaded = upload(queue, "content", "folder/target");
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(queue, "folder/target"));
        const auto source = localDirectory_.path() / "content";
        const auto removedLocally = removeLocally(source);
        const auto removedOnServer = removeOnServer(other, "/home/test/folder");
        loseConnection(queue);
        EXPECT_EQ(stateOfWhoUses(source), SharedData::AwaitedState::Interrupted);
        work(other);
        EXPECT_FALSE(ended(removedOnServer));
        expectWaitsLocally(source);

        resumeUpload(queue, uploaded, "folder/target");
        EXPECT_EQ(stateOfWhoUses(source), SharedData::AwaitedState::Running);
        work(other);
        EXPECT_FALSE(ended(removedOnServer));
        work(queue);
        expectArrived(uploaded, "content");
        work(other);
        expectCompleted(removedOnServer);
        waitForLocalEnd(removedLocally);
        EXPECT_FALSE(std::filesystem::exists(source));
    }

    TEST_F(HeldUpOperationTests, ACanceledUploadKeepsTheDeleteOfItsSourceWaiting)
    {
        auto& queue = addSharingQueue();
        const auto source = localDirectory_.path() / "content";
        const auto uploaded = upload(queue, "content", "folder/target");
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(queue, "folder/target"));
        removeLocally(source);
        cancel(queue, uploaded);
        work(queue);
        expectWaitsLocally(source);
    }

    TEST_F(HeldUpOperationTests, AnArchiveWithoutTheLinksKeepsTheDeleteOfItsSourceWaiting)
    {
        for (std::string const kind : {"link inside", "link selected", "pipe inside", "plain"})
        {
            const bool isIncomplete = kind != "plain";
            auto& queue = addSharingQueue();
            const auto directory = localDirectory_.path() / kind;
            std::filesystem::create_directory(directory);
            std::filesystem::rename(writeLocal("content").native(), directory / "content");
            std::error_code error{};
            if (kind.starts_with("link"))
                std::filesystem::create_symlink("content", directory / "link", error);
#ifndef _WIN32
            if (kind.starts_with("pipe"))
                ASSERT_EQ(::mkfifo((directory / "pipe").c_str(), 0600), 0);
#else
            if (kind.starts_with("pipe"))
                continue;
#endif
            if (error)
                GTEST_SKIP() << "Links cannot be created here: " << error.message();
            const auto id = Ids::generateOperationId();
            const auto added = runOnStrand(
                [&]()
                {
                    return queue.addArchiveUploadOperation(
                        fake_,
                        id,
                        kind == "link selected"
                            ? std::vector{toLocal(directory / "content"), toLocal(directory / "link")}
                            : std::vector{toLocal(directory)},
                        remote("/home/test/" + kind + ".tar"),
                        TarArchive::Compression::None,
                        TarArchive::CompressionOptions{},
                        false
                    );
                }
            );
            ASSERT_TRUE(added.has_value()) << added.error().toString();
            noteEnd(
                queue,
                id,
                []()
                {
                    return std::string{};
                }
            );
            workCycle(queue);
            const auto removed = removeLocally(directory);
            work(queue);
            expectCompleted(id);
            if (isIncomplete)
                expectWaitsLocally(directory);
            else
                waitForLocalEnd(removed);
            EXPECT_EQ(std::filesystem::exists(directory), isIncomplete);
            runOnStrand(
                [&]()
                {
                    localQueue_->cancel(removed);
                }
            );
        }
    }

    TEST_F(HeldUpOperationTests, AnArchiveDownloadWithoutTheLinksKeepsTheDeleteOnTheServerWaiting)
    {
        using SharedData::FileType;
        for (std::string const kind : {"link inside", "link selected", "plain"})
        {
            const bool hasLink = kind != "plain";
            auto& queue = addSharingQueue();
            const auto directory = "/home/test/" + kind;
            fake_->addFile(remote(directory + "/file"), "file");
            if (hasLink)
                fake_->addSymlink(remote(directory + "/link"), "file");
            using Root = SharedData::ArchiveDownloadRoot;
            const auto fileSize = std::string_view{"file"}.size();
            const std::vector<Root> all{
                {.path = remote(directory), .entry = {.name = kind, .type = FileType::Directory}},
            };
            const std::vector<Root> selected{
                {.path = remote(directory + "/file"),
                    .entry = {.name = "file", .type = FileType::Regular, .size = fileSize}},
                {.path = remote(directory + "/link"), .entry = {.name = "link", .type = FileType::Symlink}},
            };
            const auto id = Ids::generateOperationId();
            const auto added = runOnStrand(
                [&]()
                {
                    return queue.addArchiveDownloadOperation(
                        fake_,
                        id,
                        kind == "link selected" ? selected : all,
                        toLocal(localDirectory_.path() / (kind + ".tar")),
                        TarArchive::Compression::None,
                        {},
                        false
                    );
                }
            );
            ASSERT_TRUE(added.has_value()) << added.error().toString();
            noteEnd(
                queue,
                id,
                []()
                {
                    return std::string{};
                }
            );
            const auto removed = removeOnServer(queue, directory);
            work(queue);
            expectCompleted(id);
            EXPECT_EQ(ended(removed), !hasLink) << kind;
            EXPECT_EQ(fake_->exists(remote(directory)), hasLink) << kind;
        }
    }

    TEST_F(HeldUpOperationTests, AnInterruptedUploadThatIsCanceledKeepsTheDeleteWaiting)
    {
        for (
            const auto partialFiles :
            {SharedData::PartialFilesOnCancel::Kept, SharedData::PartialFilesOnCancel::Deleted}
        )
        {
            auto& queue = addSharingQueue();
            const auto uploaded = upload(queue, "content", "folder/target");
            ASSERT_NO_FATAL_FAILURE(workUntilWriting(queue, "folder/target"));
            const auto source = localDirectory_.path() / "content";
            const auto removed = removeLocally(source);
            loseConnection(queue);
            expectWaitsLocally(source);
            std::ignore = unfinishedOperations_->cancel(uploaded, partialFiles);
            expectWaitsLocally(source);
            runOnStrand(
                [&]()
                {
                    localQueue_->cancel(removed);
                }
            );
        }
    }

    TEST_F(HeldUpOperationTests, AnInterruptedArchiveUploadThatCannotGoOnKeepsTheDeleteWaiting)
    {
        auto& queue = addSharingQueue();
        const auto source = localDirectory_.path() / "content";
        const auto id = Ids::generateOperationId();
        const auto added = runOnStrand(
            [&]()
            {
                return queue.addArchiveUploadOperation(
                    fake_,
                    id,
                    {writeLocal("content")},
                    remote("/home/test/archive.tar"),
                    TarArchive::Compression::None,
                    TarArchive::CompressionOptions{},
                    false
                );
            }
        );
        ASSERT_TRUE(added.has_value()) << added.error().toString();
        workCycle(queue);
        removeLocally(source);
        expectWaitsLocally(source);
        loseConnection(queue);
        expectWaitsLocally(source);
        std::ignore = unfinishedOperations_->cancel(id, SharedData::PartialFilesOnCancel::Deleted);
        EXPECT_NE(unfinishedOperations_->state(id), SharedData::UnfinishedState::Interrupted);
        expectWaitsLocally(source);
    }

    TEST_F(HeldUpOperationTests, ADeleteWaitsForAnUploadThatHadNoTurnYet)
    {
        enum class Why
        {
            Paused,
            BehindPriorityWork,
            ConnectionLost,
        };
        for (const auto why : {Why::Paused, Why::BehindPriorityWork, Why::ConnectionLost})
        {
            auto& queue = addSharingQueue();
            const auto source = localDirectory_.path() / "content";
            std::optional<Ids::OperationId> first{};
            if (why == Why::BehindPriorityWork)
            {
                first = uploadBulk(queue, {"first"}, "/home/test/folder/", SharedData::OperationMode::PriorityQueued);
                ASSERT_NO_FATAL_FAILURE(workUntilWriting(queue, "folder/first"));
            }
            if (why == Why::Paused)
                pauseQueue(queue, true);
            const auto uploaded = upload(queue, "content");
            const auto removed = removeLocally(source);
            expectWaitsLocally(source);
            if (why == Why::ConnectionLost)
            {
                loseConnection(queue);
                EXPECT_EQ(stateOfWhoUses(source), SharedData::AwaitedState::Interrupted);
                expectWaitsLocally(source);
                resumeUpload(queue, uploaded);
            }
            pauseQueue(queue, false);
            work(queue);
            if (first)
                expectCompleted(*first);
            expectArrived(uploaded, "content");
            waitForLocalEnd(removed);
            EXPECT_FALSE(std::filesystem::exists(source));
            removeRemote("/home/test/target");
        }
    }

    TEST_F(HeldUpOperationTests, ADeleteWaitsForAPausedLocalCopy)
    {
        addSharingQueue();
        const auto source = writeLocal("content");
        setPaused(true);
        copyLocally({{.source = source, .destination = toLocal(localDirectory_.path() / "copied")}});
        EXPECT_EQ(stateOfWhoUses(source.native()), SharedData::AwaitedState::Running);
        setPaused(false);
    }

    TEST_F(HeldUpOperationTests, ADeleteAfterAFailedUploadAndAMoveStaysHeld)
    {
        auto& queue = addSharingQueue();
        const auto source = localDirectory_.path() / "content";
        const auto done = localDirectory_.path() / "done";
        std::filesystem::create_directory(done);
        const auto uploaded = upload(queue, "content");
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(queue));
        copyLocally({{.source = toLocal(source), .destination = toLocal(done / "content")}}, true);
        removeLocally(done);
        fake_->addFile(remote("/home/test/target"), "nobody allowed to replace it");
        work(queue);
        expectFailedWithFileExists(uploaded);
        expectWaitsLocally(done);
        EXPECT_TRUE(std::filesystem::exists(done / "content"));
        EXPECT_FALSE(std::filesystem::exists(source));
    }

    TEST_F(HeldUpOperationTests, AnArchiveUploadThatWaitedAtTheLossStillHoldsUpTheDelete)
    {
        auto& queue = addSharingQueue();
        const auto source = localDirectory_.path() / "content";
        const auto blocker = files_->claims().claim(
            {{.server = "server", .path = "/home/test", .purpose = PathClaims::Purpose::Remove}}, {}
        );
        const auto id = Ids::generateOperationId();
        const auto added = runOnStrand(
            [&]()
            {
                return queue.addArchiveUploadOperation(
                    fake_,
                    id,
                    {writeLocal("content")},
                    remote("/home/test/archive.tar"),
                    TarArchive::Compression::None,
                    TarArchive::CompressionOptions{},
                    false
                );
            }
        );
        ASSERT_TRUE(added.has_value()) << added.error().toString();
        workCycle(queue);
        removeLocally(source);
        loseConnection(queue);
        expectWaitsLocally(source);
    }

    TEST_F(HeldUpOperationTests, ALocalCopyThatFailedKeepsTheDeleteOfItsSourceWaiting)
    {
        const auto copied = toLocal(localDirectory_.path() / "copied");
        const auto taken = writeLocal("taken");
        for (const bool isPartial : {false, true})
        {
            addSharingQueue();
            const auto source = writeLocal("content");
            setPaused(true);
            std::vector<SharedData::LocalCopyEntry> entries{{.source = source, .destination = taken}};
            if (isPartial)
                entries.push_back({.source = writeLocal("other"), .destination = copied});
            copyLocally(std::move(entries));
            const auto removed = removeLocally(source.native());
            setPaused(false);
            expectWaitsLocally(source.native());
            EXPECT_EQ(std::filesystem::exists(copied.native()), isPartial);
            runOnStrand(
                [&]()
                {
                    localQueue_->cancel(removed);
                }
            );
        }
    }

    TEST_F(HeldUpOperationTests, ADeleteAfterALocalCopyRuns)
    {
        addSharingQueue();
        const auto source = writeLocal("content");
        const auto copied = localDirectory_.path() / "copied";
        setPaused(true);
        copyLocally({{.source = source, .destination = toLocal(copied)}});
        const auto removed = removeLocally(source.native());
        EXPECT_EQ(stateOfWhoUses(source.native()), SharedData::AwaitedState::Running);
        setPaused(false);
        waitForLocalEnd(removed);
        EXPECT_FALSE(std::filesystem::exists(source.native()));
        EXPECT_TRUE(std::filesystem::exists(copied));
    }

    TEST_F(HeldUpOperationTests, AnUploadWhoseFileWasGoneKeepsTheDeleteWaiting)
    {
        auto& queue = addSharingQueue();
        const auto directory = localDirectory_.path() / "tree";
        std::filesystem::create_directory(directory);
        std::filesystem::rename(writeLocal("gone").native(), directory / "gone");
        const auto id = Ids::generateOperationId();
        const auto added = runOnStrand(
            [&]()
            {
                return queue.addUploadOperation(
                    fake_,
                    id,
                    toLocal(directory / "gone"),
                    remote("/home/test/gone"),
                    /*allowOverwrite=*/false,
                    /*isBigFile=*/true,
                    /*insertRefresh=*/true,
                    /*createMissingDirectories=*/false,
                    SharedData::OperationMode::Queued,
                    /*sourceMayVanish=*/true
                );
            }
        );
        ASSERT_TRUE(added.has_value()) << added.error().toString();
        noteEnd(
            queue,
            id,
            []()
            {
                return std::string{};
            }
        );
        std::filesystem::remove(directory / "gone");
        removeLocally(directory);
        work(queue);
        ASSERT_TRUE(ended(id));
        EXPECT_EQ(ends_.at(id.value()).completed.reason, SharedData::OperationCompletionReason::Canceled);
        expectWaitsLocally(directory);
    }

    TEST_F(HeldUpOperationTests, OneThatBeganGoesOnWhenAnotherIsMovedAheadOfIt)
    {
        auto& queue = addSharingQueue();
        const auto uploaded = upload(queue, "content", "folder/target");
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(queue, "folder/target"));
        const auto removed = removeOnServer(queue, "/home/test/folder");
        workCycle(queue);
        ASSERT_FALSE(ended(uploaded));
        runOnStrand(
            [&]()
            {
                queue.paused(true);
                queue.moveOperation(removed, 0u);
                queue.paused(false);
            }
        );
        work(queue);
        expectArrived(uploaded, "content");
        expectCompleted(removed);
    }

    TEST_F(HeldUpOperationTests, ADirectoryIsHeldUntilAllOfItIsUploaded)
    {
        auto& queue = addSharingQueue();
        auto& other = addSharingQueue();
        const auto directory = localDirectory_.path() / "tree";
        std::filesystem::create_directory(directory);
        for (auto const* const name : {"first", "second"})
            std::filesystem::rename(writeLocal(name).native(), directory / name);
        const SharedData::BulkUploadRequest request{
            .entries = {{.source = toLocal(directory), .destination = remote("/home/test/tree"), .isDirectory = true}},
        };
        const auto bulk = Ids::generateOperationId();
        runOnStrand(
            [&]()
            {
                return queue.addBulkUploadOperation(
                    fake_,
                    request,
                    [&bulk](std::size_t)
                    {
                        return bulk;
                    },
                    bulk
                );
            }
        );
        noteEnd(
            queue,
            bulk,
            []()
            {
                return std::string{};
            }
        );
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(queue, "tree/first"));
        const auto removed = removeOnServer(other, "/home/test/tree");
        work(other);
        EXPECT_FALSE(ended(removed));
        work(queue);
        expectCompleted(bulk);
        work(other);
        expectCompleted(removed);
    }

    TEST_F(HeldUpOperationTests, AllOfAFolderIsUploadedBeforeItIsDeletedWheneverTheConnectionIsLost)
    {
        constexpr int fileCount = 6;
        for (int lostAfter = 0; lostAfter < 16; ++lostAfter)
        {
            auto& queue = addSharingQueue();
            const auto directory = localDirectory_.path() / "tree";
            std::filesystem::create_directories(directory / "deeper");
            for (int index = 0; index < fileCount; ++index)
                std::filesystem::rename(
                    writeLocal(std::to_string(index)).native(),
                    directory / (index % 2 == 0 ? "." : "deeper") / std::to_string(index)
                );
            const auto uploaded = uploadTree(queue, directory);
            const auto removed = removeLocally(directory);
            for (int cycle = 0; cycle < lostAfter; ++cycle)
                workCycle(queue);
            loseAndResume(queue, uploaded);
            for (int cycle = 0; cycle < 100 && !ended(uploaded); ++cycle)
            {
                ASSERT_TRUE(std::filesystem::exists(directory)) << "lost after " << lostAfter;
                workCycle(queue);
            }
            expectCompleted(uploaded);
            for (int index = 0; index < fileCount; ++index)
                EXPECT_EQ(
                    fake_->contentOf(remote(
                        "/home/test/tree/" + std::string{index % 2 == 0 ? "" : "deeper/"} + std::to_string(index)
                    )),
                    contentOf(std::to_string(index))
                ) << "lost after "
                  << lostAfter;
            waitForLocalEnd(removed);
            EXPECT_FALSE(std::filesystem::exists(directory));
            const auto cleared = removeOnServer(queue, "/home/test/tree");
            work(queue);
            expectCompleted(cleared);
        }
    }

    TEST_F(HeldUpOperationTests, AllOfAFolderIsDownloadedBeforeItIsDeletedWheneverTheConnectionIsLost)
    {
        constexpr int fileCount = 6;
        for (int lostAfter = 0; lostAfter < 16; ++lostAfter)
        {
            auto& queue = addSharingQueue();
            auto& other = addSharingQueue();
            const auto source = "/home/test/source " + std::to_string(lostAfter);
            const auto directory = localDirectory_.path() / ("copy " + std::to_string(lostAfter));
            for (int index = 0; index < fileCount; ++index)
                fake_->addFile(remote(source + "/" + std::to_string(index)), contentOf(std::to_string(index)));
            const auto downloaded = downloadTree(queue, source, directory);
            const auto removed = removeOnServer(other, source);
            for (int cycle = 0; cycle < lostAfter; ++cycle)
                workCycle(queue);
            loseAndResume(queue, downloaded);
            for (int cycle = 0; cycle < 100 && !ended(downloaded); ++cycle)
            {
                workCycle(other);
                ASSERT_TRUE(fake_->exists(remote(source))) << "lost after " << lostAfter;
                workCycle(queue);
            }
            expectCompleted(downloaded);
            for (int index = 0; index < fileCount; ++index)
                EXPECT_EQ(
                    readLocal((directory.filename() / std::to_string(index)).generic_string()),
                    contentOf(std::to_string(index))
                ) << "lost after "
                  << lostAfter;
            work(other);
            expectCompleted(removed);
            EXPECT_FALSE(fake_->exists(remote(source)));
        }
    }

    TEST_F(HeldUpOperationTests, WhatCannotBeDownloadedIsListedWheneverTheConnectionIsLost)
    {
        for (int lostAfter = 0; lostAfter < 12; ++lostAfter)
        {
            auto& queue = addSharingQueue();
            auto& other = addSharingQueue();
            const auto source = "/home/test/source " + std::to_string(lostAfter);
            for (auto const* const name : {"first", "unknown", "z last"})
                fake_->addFile(remote(source + "/" + name), contentOf(name));
            fake_->setType(remote(source + "/unknown"), SharedData::FileType::Unknown);
            const auto downloaded =
                downloadTree(queue, source, localDirectory_.path() / ("copy " + std::to_string(lostAfter)));
            const auto removed = removeOnServer(other, source);
            for (int cycle = 0; cycle < lostAfter; ++cycle)
                workCycle(queue);
            loseAndResume(queue, downloaded);
            work(queue);
            EXPECT_EQ(failedPaths(downloaded), std::vector{source + "/unknown"}) << "lost after " << lostAfter;
            work(other);
            EXPECT_FALSE(ended(removed));
            EXPECT_TRUE(fake_->exists(remote(source + "/unknown")));
        }
    }

#ifndef _WIN32
    TEST_F(HeldUpOperationTests, WhatCannotBeUploadedIsListedWheneverTheConnectionIsLost)
    {
        for (int lostAfter = 0; lostAfter < 12; ++lostAfter)
        {
            auto& queue = addSharingQueue();
            const auto directory = localDirectory_.path() / ("tree " + std::to_string(lostAfter));
            const auto unreadable = directory / "unreadable";
            std::filesystem::create_directories(unreadable);
            for (auto const* const name : {"first", "second"})
                std::filesystem::rename(writeLocal(name).native(), directory / name);
            ASSERT_EQ(::mkfifo((directory / "pipe").c_str(), 0600), 0);
            std::filesystem::permissions(unreadable, std::filesystem::perms::none);
            const bool isRefused = ::access(unreadable.c_str(), R_OK) != 0;
            const auto uploaded = uploadTree(queue, directory);
            for (int cycle = 0; cycle < lostAfter; ++cycle)
                workCycle(queue);
            const auto removed = removeLocally(directory);
            const bool hadEnded = ended(uploaded);
            loseAndResume(queue, uploaded);
            work(queue);
            std::filesystem::permissions(unreadable, std::filesystem::perms::owner_all);
            auto failed = failedPaths(uploaded);
            std::ranges::sort(failed);
            std::vector expected{toLocal(directory / "pipe").toUtf8()};
            if (isRefused)
                expected.push_back(toLocal(unreadable).toUtf8());
            EXPECT_EQ(failed, expected) << "lost after " << lostAfter;
            if (!hadEnded)
                expectWaitsLocally(directory);
            runOnStrand(
                [&]()
                {
                    localQueue_->cancel(removed);
                }
            );
            waitForLocalEnd(removed);
        }
    }
#endif

    TEST_F(HeldUpOperationTests, LinksThatAreSkippedKeepTheDeleteOfTheirFolderWaiting)
    {
        using Persistence::SymlinkHandling;
        Persistence::SftpOptions options{};
        options.uploadOptions = Persistence::UploadOptions{};
        options.uploadOptions->symlinkHandling = SymlinkHandling::SkipSymlink;
        options.downloadOptions = Persistence::DownloadOptions{};
        options.downloadOptions->symlinkHandling = SymlinkHandling::SkipSymlink;
        for (int lostAfter = 0; lostAfter < 12; ++lostAfter)
        {
            const auto number = std::to_string(lostAfter);
            // One after the other, so that the link is done while the file is not.
            auto& queue = addSharingQueue(options, 1);
            auto& other = addSharingQueue();
            const auto source = "/home/test/source " + number;
            fake_->addFile(remote(source + "/z file"), "file");
            fake_->addSymlink(remote(source + "/link"), "z file");
            const auto downloaded = downloadTree(queue, source, localDirectory_.path() / ("copy " + number));
            const auto removed = removeOnServer(other, source);
            for (int cycle = 0; cycle < lostAfter; ++cycle)
                workCycle(queue);
            loseAndResume(queue, downloaded);
            work(queue);
            expectCompleted(downloaded);
            work(other);
            EXPECT_FALSE(ended(removed)) << "lost after " << lostAfter;
            EXPECT_TRUE(fake_->exists(remote(source + "/link")));
        }
        for (int lostAfter = 0; lostAfter < 12; ++lostAfter)
        {
            auto& queue = addSharingQueue(options, 1);
            const auto directory = localDirectory_.path() / ("tree " + std::to_string(lostAfter));
            std::filesystem::create_directory(directory);
            std::filesystem::rename(writeLocal("content").native(), directory / "z file");
            std::error_code error{};
            std::filesystem::create_symlink("z file", directory / "link", error);
            if (error)
                GTEST_SKIP() << "Links cannot be created here: " << error.message();
            const auto uploaded = uploadTree(queue, directory);
            const auto removed = removeLocally(directory);
            for (int cycle = 0; cycle < lostAfter; ++cycle)
                workCycle(queue);
            loseAndResume(queue, uploaded);
            work(queue);
#ifdef _WIN32
            // Links are never uploaded from Windows, the end lists them.
            EXPECT_EQ(failedPaths(uploaded), std::vector<std::string>{Paths::nativeToUtf8(directory / "link")});
#else
            expectCompleted(uploaded);
#endif
            expectWaitsLocally(directory);
            runOnStrand(
                [&]()
                {
                    localQueue_->cancel(removed);
                }
            );
            waitForLocalEnd(removed);
        }
    }

    TEST_F(HeldUpOperationTests, AnUploadThatFailedKeepsTheDeleteOfItsSourceWaiting)
    {
        auto& queue = addSharingQueue();
        const auto source = localDirectory_.path() / "content";
        const auto uploaded = upload(queue, "content");
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(queue));
        const auto removed = removeLocally(source);
        fake_->addFile(remote("/home/test/target"), "nobody allowed to replace it");
        work(queue);
        expectFailedWithFileExists(uploaded);
        expectWaitsLocally(source);

        // The next try needs the file as well.
        removeRemote("/home/test/target");
        const auto again = upload(queue, "content");
        work(queue);
        expectArrived(again, "content");
        expectWaitsLocally(source);

        // Asked for anew it goes on.
        runOnStrand(
            [&]()
            {
                localQueue_->cancel(removed);
            }
        );
        waitForLocalEnd(removed);
        EXPECT_TRUE(std::filesystem::exists(source));
        waitForLocalEnd(removeLocally(source));
        EXPECT_FALSE(std::filesystem::exists(source));
    }

    TEST_F(HeldUpOperationTests, ManyQueuedOperationsAllClaim)
    {
        auto& queue = addSharingQueue({}, 1);
        auto& other = addSharingQueue();
        fake_->addDirectory(remote("/home/test/other"));
        for (int index = 0; index < 250; ++index)
            download(queue, "folder/source " + std::to_string(index), "target " + std::to_string(index));
        const auto last = upload(queue, "content", "other/target");
        const auto removed = removeOnServer(other, "/home/test/other");
        work(other);
        EXPECT_FALSE(ended(last));
        EXPECT_FALSE(ended(removed)) << "its turn is far away, but it was asked for before";
    }

    TEST_F(HeldUpOperationTests, ADeleteOnTheServerWaitsForADownloadThatFailed)
    {
        // The delete has no turn before the download ended.
        auto& queue = addSharingQueue({}, 1);
        const auto downloaded = download(queue, "folder/source", "missing/target");
        const auto removed = removeOnServer(queue, "/home/test/folder");
        work(queue);
        ASSERT_TRUE(ended(downloaded));
        ASSERT_EQ(ends_.at(downloaded.value()).completed.reason, SharedData::OperationCompletionReason::Failed);
        EXPECT_FALSE(ended(removed));
        EXPECT_TRUE(fake_->exists(remote("/home/test/folder/source")));
        EXPECT_FALSE(workCycle(queue)) << "one that waits must not keep the queue busy";
    }

    TEST_F(HeldUpOperationTests, OnlyWhatABulkDidNotGetDoneStays)
    {
        auto& queue = addSharingQueue();
        // A directory of that name cannot be replaced by the file.
        fake_->addDirectory(remote("/home/test/folder/refused"));
        const auto bulk = uploadBulk(queue, {"arrives", "refused"});
        workCycle(queue);
        const auto arrives = localDirectory_.path() / "arrives";
        const auto refused = localDirectory_.path() / "refused";
        const auto removed = removeLocally(arrives);
        removeLocally(refused);
        work(queue);
        ASSERT_TRUE(ended(bulk));
        EXPECT_EQ(ends_.at(bulk.value()).completed.failedEntries.size(), 1u);
        waitForLocalEnd(removed);
        EXPECT_FALSE(std::filesystem::exists(arrives));
        expectWaitsLocally(refused);
    }

    TEST_F(HeldUpOperationTests, AFileThatArrivedNeedNotWaitForTheRestOfItsBulk)
    {
        auto& queue = addSharingQueue({}, 1);
        auto& other = addSharingQueue();
        const auto bulk = uploadBulk(queue, {"first", "second", "third"});
        ASSERT_NO_FATAL_FAILURE(workUntilWriting(queue, "folder/second"));
        const auto arrived = removeOnServer(other, "/home/test/folder/first");
        const auto pending = removeOnServer(other, "/home/test/folder/third");
        work(other);
        ASSERT_FALSE(ended(bulk));
        expectCompleted(arrived);
        EXPECT_FALSE(ended(pending));
        work(queue);
        work(other);
        expectCompleted(pending);
    }

    TEST_F(HeldUpOperationTests, AMovedOperationGoesFirst)
    {
        for (const bool deleteFirst : {true, false})
        {
            auto& queue = addSharingQueue();
            fake_->addDirectory(remote("/home/test/folder/inner"));
            // Both wait for something else.
            auto blocker = files_->claims().claim(
                {{.server = "server", .path = "/home/test/folder", .purpose = PathClaims::Purpose::Move}}, {}
            );

            Ids::OperationId removed{};
            Ids::OperationId uploaded{};
            if (deleteFirst)
            {
                uploaded = upload(queue, "content", "folder/inner/other target");
                removed = removeOnServer(queue, "/home/test/folder");
            }
            else
            {
                removed = removeOnServer(queue, "/home/test/folder");
                uploaded = upload(queue, "content", "folder/inner/target");
            }
            for (int cycle = 0; cycle < 10; ++cycle)
                workCycle(queue);
            ASSERT_FALSE(ended(uploaded));
            ASSERT_FALSE(ended(removed));
            setPaused(true);
            runOnStrand(
                [&]()
                {
                    queue.paused(true);
                    queue.moveOperation(deleteFirst ? removed : uploaded, 0u);
                    queue.paused(false);
                }
            );
            setPaused(false);
            blocker->complete();

            std::vector<std::string> order;
            for (int cycle = 0; cycle < 200 && order.size() < 2u; ++cycle)
            {
                workCycle(queue);
                if (ended(removed) && !std::ranges::contains(order, "delete"))
                {
                    order.push_back("delete");
                    fake_->addDirectory(remote("/home/test/folder/inner"));
                }
                if (ended(uploaded) && !std::ranges::contains(order, "upload"))
                    order.push_back("upload");
            }
            EXPECT_EQ(
                order,
                deleteFirst ? (std::vector<std::string>{"delete", "upload"})
                            : (std::vector<std::string>{"upload", "delete"})
            );
            expectCompleted(removed);
            expectArrived(uploaded, "content");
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
        const auto bulk = uploadBulk(one, {"first", "second", "third"});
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

        RenameOperation rename{
            fake_, RenameOperation::RenameOperationOptions{.sourcePath = remote("/a"), .destinationPath = remote("/b")}
        };
        rename.fileLine({.files = files_, .server = "server"});
        EXPECT_EQ(shown(rename), (Uses{{"server/a", Move}, {"server/b", Remove}}));

        const auto source = toLocal(localDirectory_.path() / "source");
        const auto destination = toLocal(localDirectory_.path() / "destination");
        for (const bool move : {false, true})
        {
            LocalCopyOperation locally{{.entries = {{.source = source, .destination = destination}}, .move = move}};
            EXPECT_EQ(shown(locally), (Uses{{source.toUtf8(), move ? Move : Read}, {destination.toUtf8(), Write}}));
        }

        // Only a directory is copied with its content.
        for (const bool isDirectory : {false, true})
        {
            if (isDirectory)
                std::filesystem::create_directory(source.native());
            LocalCopyOperation locally{{.entries = {{.source = source, .destination = destination}}}};
            for (auto const& use : locally.uses())
                EXPECT_EQ(use.withContent, isDirectory) << use.path;
        }
    }
}
