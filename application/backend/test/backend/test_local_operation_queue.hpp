#pragma once

#include <backend/local_delete_guard.hpp>
#include <backend/local_operation_queue.hpp>
#include <paths/native.hpp>
#include <utility/localized_message.hpp>
#include <utility/temporary_directory.hpp>
#include "nui_env.hpp"

#include <boost/asio/post.hpp>
#include <boost/asio/strand.hpp>
#include <boost/asio/thread_pool.hpp>
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

extern std::filesystem::path temporaryRoot;

namespace Test
{
    class LocalOperationQueueTests : public ::testing::Test
    {
      public:
        void SetUp() override
        {
            if (!NuiEnv::instance().available())
                GTEST_SKIP() << "No display available; skipping LocalOperationQueue tests";
            auto& env = NuiEnv::instance();
            queue_ = std::make_shared<LocalOperationQueue>(
                pool_.get_executor(), strand_, *env.window, *env.hub, deletionPrevented_
            );
            queue_->setCompletionObserver(
                [this](SharedData::OperationCompleted const& completed)
                {
                    std::scoped_lock lock{completionsMutex_};
                    completions_.push_back(completed);
                }
            );
        }

        void TearDown() override
        {
            queue_.reset();
        }

        template <typename FunctionT>
        auto runOnStrand(FunctionT&& function) -> std::invoke_result_t<FunctionT>
        {
            using ResultT = std::invoke_result_t<FunctionT>;
            auto promise = std::make_shared<std::promise<ResultT>>();
            auto future = promise->get_future();
            boost::asio::post(
                *strand_,
                [promise, function = std::forward<FunctionT>(function)]() mutable
                {
                    if constexpr (std::is_void_v<ResultT>)
                    {
                        function();
                        promise->set_value();
                    }
                    else
                        promise->set_value(function());
                }
            );
            return future.get();
        }

        std::expected<void, Operation::Error> add(LocalOperationQueue::DeleteRequest request)
        {
            return runOnStrand(
                [this, &request]()
                {
                    return queue_->addDelete(std::move(request));
                }
            );
        }

        std::expected<void, std::string> deleteFromExplorer(std::vector<SharedData::LocalDeleteItem> items)
        {
            return runOnStrand(
                [this, request = SharedData::LocalDeleteRequest{.items = std::move(items)}]()
                {
                    return queue_->addExplorerDelete(Ids::generateOperationId(), request);
                }
            );
        }

        void pause(bool doPause)
        {
            runOnStrand(
                [&]()
                {
                    queue_->pause(doPause);
                }
            );
        }

        std::expected<void, std::string> addCopy(LocalOperationQueue::CopyRequest request)
        {
            return runOnStrand(
                [this, &request]()
                {
                    return queue_->addCopy(std::move(request));
                }
            );
        }

        /**
         * @brief The completions once @p expected arrived, the queue working on its own; fails after a while.
         */
        std::vector<SharedData::OperationCompleted> waitForCompletions(std::size_t expected)
        {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{20};
            while (std::chrono::steady_clock::now() < deadline)
            {
                if (auto finished = completions(); finished.size() >= expected)
                    return finished;
                std::this_thread::sleep_for(std::chrono::milliseconds{2});
            }
            ADD_FAILURE() << "Timed out waiting for " << expected << " completions";
            return completions();
        }

        /**
         * @brief The completions after the queue had time to finish what it may run.
         */
        std::vector<SharedData::OperationCompleted> completionsAfterSettling()
        {
            for (int cycle = 0; cycle < 20; ++cycle)
            {
                runOnStrand([]() {});
                std::this_thread::sleep_for(std::chrono::milliseconds{5});
            }
            return completions();
        }

        std::vector<SharedData::OperationCompleted> completions()
        {
            std::scoped_lock lock{completionsMutex_};
            return completions_;
        }

        static Paths::LocalPath local(std::filesystem::path const& path)
        {
            return Paths::LocalPath::make(path).value();
        }

        std::filesystem::path makeTree(std::string const& name)
        {
            const auto tree = root_.path() / name;
            std::filesystem::create_directories(tree / "inner");
            std::ofstream{tree / "inner" / "a.txt"} << "a";
            std::ofstream{tree / "b.txt"} << "b";
            return tree;
        }

      protected:
        boost::asio::thread_pool pool_{2};
        std::shared_ptr<boost::asio::strand<boost::asio::any_io_executor>> strand_{
            std::make_shared<boost::asio::strand<boost::asio::any_io_executor>>(pool_.get_executor())
        };
        std::shared_ptr<std::atomic_bool> deletionPrevented_{std::make_shared<std::atomic_bool>(false)};
        std::shared_ptr<LocalOperationQueue> queue_{};
        std::mutex completionsMutex_{};
        std::vector<SharedData::OperationCompleted> completions_{};
        Utility::TemporaryDirectory root_{temporaryRoot, true};
    };

    TEST_F(LocalOperationQueueTests, AFlatDeleteRemovesExactlyItsTargets)
    {
        const auto root = root_.path() / "flat";
        std::filesystem::create_directories(root / "directory" / "inner");
        std::ofstream{root / "directory" / "listed.txt"} << "listed";
        std::ofstream{root / "directory" / "inner" / "unlisted.txt"} << "unlisted";
        std::ofstream{root / "file.txt"} << "file";
        std::ofstream{root / "keep.txt"} << "keep";

        const auto remove = Ids::generateOperationId();
        ASSERT_TRUE(add({
                            .operationId = remove,
                            .targets =
                                {local(root / "directory"),
                                    local(root / "directory" / "inner"),
                                    local(root / "directory" / "listed.txt"),
                                    local(root / "file.txt")},
                        })
                .has_value());

        const auto finished = waitForCompletions(1);
        ASSERT_EQ(finished.size(), 1u);
        EXPECT_EQ(finished.front().operationId, remove);
        EXPECT_EQ(finished.front().reason, SharedData::OperationCompletionReason::Completed);
        EXPECT_EQ(finished.front().failedEntries.size(), 2u) << "inner and directory are not empty";
        EXPECT_TRUE(std::filesystem::exists(root / "directory" / "inner" / "unlisted.txt"));
        EXPECT_FALSE(std::filesystem::exists(root / "directory" / "listed.txt"));
        EXPECT_FALSE(std::filesystem::exists(root / "file.txt"));
        EXPECT_TRUE(std::filesystem::exists(root / "keep.txt"));
    }

#ifndef _WIN32
    TEST_F(LocalOperationQueueTests, ARecursiveDeleteRemovesTheTreeWithoutFollowingLinks)
    {
        const auto outside = root_.path() / "outside";
        std::filesystem::create_directories(outside);
        std::ofstream{outside / "keep.txt"} << "keep";
        const auto tree = makeTree("recursive");
        std::filesystem::create_directory_symlink(outside, tree / "inner" / "out");

        ASSERT_TRUE(
            add({.operationId = Ids::generateOperationId(), .targets = {local(tree)}, .recursive = true}).has_value()
        );

        const auto finished = waitForCompletions(1);
        ASSERT_EQ(finished.size(), 1u);
        EXPECT_EQ(finished.front().reason, SharedData::OperationCompletionReason::Completed);
        EXPECT_TRUE(finished.front().failedEntries.empty());
        EXPECT_FALSE(std::filesystem::exists(tree));
        EXPECT_TRUE(std::filesystem::exists(outside / "keep.txt"));
    }
#endif

    TEST_F(LocalOperationQueueTests, APausedQueueHoldsItsDeletesInTheirOrder)
    {
        const auto first = makeTree("first");
        const auto second = makeTree("second");
        const auto firstId = Ids::generateOperationId();
        const auto secondId = Ids::generateOperationId();
        pause(true);
        ASSERT_TRUE(add({.operationId = firstId, .targets = {local(first)}, .recursive = true}));
        ASSERT_TRUE(add({.operationId = secondId, .targets = {local(second)}, .recursive = true}));

        runOnStrand(
            [this]()
            {
                queue_->pause(false);
                queue_->pause(true);
            }
        );
        EXPECT_TRUE(completionsAfterSettling().empty());
        EXPECT_TRUE(std::filesystem::exists(first / "b.txt"));

        pause(false);
        const auto finished = waitForCompletions(2);
        ASSERT_EQ(finished.size(), 2u);
        EXPECT_EQ(finished[0].operationId, firstId);
        EXPECT_FALSE(std::filesystem::exists(second));
    }

    TEST_F(LocalOperationQueueTests, AClosedQueueCancelsWhatItHoldsAndWhatComesLater)
    {
        const auto held = makeTree("held");
        const auto late = makeTree("late");
        const auto heldId = Ids::generateOperationId();
        const auto lateId = Ids::generateOperationId();
        pause(true);
        ASSERT_TRUE(add({.operationId = heldId, .targets = {local(held)}, .recursive = true}));
        runOnStrand(
            [this]()
            {
                queue_->close();
            }
        );
        // From another thread, as a synchronization does.
        ASSERT_TRUE(queue_->addDelete({.operationId = lateId, .targets = {local(late)}, .recursive = true}));

        const auto finished = waitForCompletions(2);
        ASSERT_EQ(finished.size(), 2u);
        EXPECT_EQ(finished[0].operationId, heldId);
        EXPECT_EQ(finished[1].operationId, lateId);
        for (auto const& completed : finished)
            EXPECT_EQ(completed.reason, SharedData::OperationCompletionReason::Canceled);
        EXPECT_TRUE(std::filesystem::exists(held / "b.txt"));
        EXPECT_TRUE(std::filesystem::exists(late / "b.txt"));
    }

    TEST_F(LocalOperationQueueTests, ARunningCopyIsCanceledWithItsQueue)
    {
        const auto source = makeTree("source");
        const auto target = root_.path() / "target";
        std::filesystem::create_directories(target);
        // More than one work step copies.
        std::filesystem::resize_file(source / "inner" / "a.txt", 256u * 1024u * 1024u);
        const auto copyId = Ids::generateOperationId();
        runOnStrand(
            [&]()
            {
                EXPECT_TRUE(queue_->addCopy({
                    .operationId = copyId,
                    .request = {.entries = {{.source = local(source), .destination = local(target / "source")}}},
                }));
                EXPECT_TRUE(queue_->work());
                queue_->close();
            }
        );

        const auto finished = completionsAfterSettling();
        ASSERT_EQ(finished.size(), 1u);
        EXPECT_EQ(finished.front().operationId, copyId);
        EXPECT_EQ(finished.front().reason, SharedData::OperationCompletionReason::Canceled);
        EXPECT_TRUE(std::filesystem::exists(source / "inner" / "a.txt"));
    }

    TEST_F(LocalOperationQueueTests, APriorityDeleteIsNeverHeldAndRunsFirst)
    {
        const auto queued = makeTree("queued");
        const auto priority = makeTree("priority");
        const auto queuedId = Ids::generateOperationId();
        const auto priorityId = Ids::generateOperationId();
        pause(true);
        runOnStrand(
            [&]()
            {
                EXPECT_TRUE(queue_->addDelete({.operationId = queuedId, .targets = {local(queued)}, .recursive = true})
                        .has_value());
                EXPECT_TRUE(queue_
                        ->addDelete({
                            .operationId = priorityId,
                            .targets = {local(priority)},
                            .recursive = true,
                            .mode = SharedData::OperationMode::PriorityQueued,
                        })
                        .has_value());
            }
        );

        auto finished = waitForCompletions(1);
        ASSERT_EQ(finished.size(), 1u);
        EXPECT_EQ(finished[0].operationId, priorityId);
        EXPECT_TRUE(std::filesystem::exists(queued));

        pause(false);
        finished = waitForCompletions(2);
        ASSERT_EQ(finished.size(), 2u);
        EXPECT_EQ(finished[1].operationId, queuedId);
    }

    TEST_F(LocalOperationQueueTests, ACanceledDeleteEndsAsCanceledAndKeepsWhatIsLeft)
    {
        const auto tree = makeTree("canceled");
        const auto remove = Ids::generateOperationId();
        pause(true);
        ASSERT_TRUE(add({.operationId = remove, .targets = {local(tree)}, .recursive = true}));
        runOnStrand(
            [&]()
            {
                queue_->cancel(remove);
                queue_->cancel(remove);
            }
        );

        const auto finished = completionsAfterSettling();
        ASSERT_EQ(finished.size(), 1u);
        EXPECT_EQ(finished.front().operationId, remove);
        EXPECT_EQ(finished.front().reason, SharedData::OperationCompletionReason::Canceled);
        EXPECT_TRUE(std::filesystem::exists(tree / "b.txt"));
    }

    TEST_F(LocalOperationQueueTests, ACancelAllCountsAndEndsEveryOperationHeldOrNot)
    {
        const auto heldTree = makeTree("held");
        const auto freeTree = makeTree("free");
        const auto held = Ids::generateOperationId();
        const auto free = Ids::generateOperationId();
        LocalOperationQueue::DeleteRequest heldDelete{
            .operationId = held,
            .targets = {local(heldTree)},
            .recursive = true,
        };
        LocalOperationQueue::DeleteRequest freeDelete{
            .operationId = free,
            .targets = {local(freeTree)},
            .recursive = true,
            .mode = SharedData::OperationMode::PriorityQueued,
        };
        pause(true);
        const auto counted = runOnStrand(
            [&]()
            {
                EXPECT_TRUE(queue_->addDelete(std::move(heldDelete)).has_value());
                // Not worked yet: its first step is posted behind this.
                EXPECT_TRUE(queue_->addDelete(std::move(freeDelete)).has_value());
                const auto before = queue_->operationCount();
                queue_->cancelAll();
                return std::pair{before, queue_->operationCount()};
            }
        );

        EXPECT_EQ(counted, (std::pair<std::size_t, std::size_t>{2u, 0u}));
        const auto finished = completionsAfterSettling();
        ASSERT_EQ(finished.size(), 2u);
        EXPECT_EQ(finished[0].operationId, free);
        EXPECT_EQ(finished[1].operationId, held);
        for (auto const& completed : finished)
            EXPECT_EQ(completed.reason, SharedData::OperationCompletionReason::Canceled);
        EXPECT_TRUE(std::filesystem::exists(heldTree / "b.txt"));
        EXPECT_TRUE(std::filesystem::exists(freeTree / "b.txt"));
    }

    TEST_F(LocalOperationQueueTests, ADeleteOfARootOrTheHomeDirectoryIsRefused)
    {
        const auto file = root_.path() / "survivor.txt";
        std::ofstream{file} << "survivor";
        const auto root = local(std::filesystem::path{file}.root_path());
        const auto homes = localHomeDirectories();
        ASSERT_FALSE(homes.empty());

        for (auto const& target : {root, homes.front()})
        {
            const auto result = add({.operationId = Ids::generateOperationId(), .targets = {local(file), target}});
            ASSERT_FALSE(result.has_value()) << target.toUtf8();
            EXPECT_EQ(result.error().type, Operation::ErrorType::InvalidPath);
        }
        EXPECT_FALSE(add({.operationId = Ids::generateOperationId()}).has_value()) << "no targets";
        EXPECT_TRUE(completionsAfterSettling().empty());
        EXPECT_TRUE(std::filesystem::exists(file));
    }

    TEST_F(LocalOperationQueueTests, AnExplorerDeleteGoesWithTheContentUnlessRefused)
    {
        const auto tree = makeTree("explorer");
        const auto explorerDelete = [this](std::vector<SharedData::LocalDeleteItem> const& items)
        {
            return deleteFromExplorer(items);
        };

        deletionPrevented_->store(true);
        const auto prevented = explorerDelete({{Paths::nativeToUtf8(tree), true}});
        ASSERT_FALSE(prevented.has_value());
        EXPECT_EQ(prevented.error(), "backend.rpcFilesystem.deletionPrevented");
        deletionPrevented_->store(false);

        const auto relative = explorerDelete({{Paths::nativeToUtf8(tree), true}, {"relative/path", false}});
        ASSERT_FALSE(relative.has_value());
        EXPECT_EQ(Utility::parseLocalizedMessage(relative.error()).key, "backend.rpcFilesystem.removeRefused");
        EXPECT_TRUE(completionsAfterSettling().empty());
        EXPECT_TRUE(std::filesystem::exists(tree / "inner" / "a.txt"));

        ASSERT_TRUE(explorerDelete({{Paths::nativeToUtf8(tree), true}}).has_value());
        const auto finished = waitForCompletions(1);
        ASSERT_EQ(finished.size(), 1u);
        EXPECT_EQ(finished.front().reason, SharedData::OperationCompletionReason::Completed);
        EXPECT_FALSE(std::filesystem::exists(tree));
    }

    TEST_F(LocalOperationQueueTests, AListedFileThatIsADirectoryByNowStays)
    {
        const auto tree = root_.path() / "tree";
        std::filesystem::create_directories(tree);
        std::ofstream{tree / "keep.txt"} << "keep";
        std::filesystem::create_directories(root_.path() / "other");

        ASSERT_TRUE(deleteFromExplorer({{Paths::nativeToUtf8(tree), false}}).has_value());
        const auto alone = waitForCompletions(1);
        ASSERT_EQ(alone.size(), 1u);
        EXPECT_EQ(alone.front().reason, SharedData::OperationCompletionReason::Failed);
        EXPECT_TRUE(std::filesystem::exists(tree / "keep.txt"));

        // Together with a directory it goes the way of directories.
        ASSERT_TRUE(deleteFromExplorer(
            {{Paths::nativeToUtf8(tree), false}, {Paths::nativeToUtf8(root_.path() / "other"), true}}
        ).has_value());
        const auto together = waitForCompletions(2);
        ASSERT_EQ(together.size(), 2u);
        EXPECT_EQ(together.back().failedEntries.size(), 1u);
        EXPECT_TRUE(std::filesystem::exists(tree / "keep.txt"));
        EXPECT_FALSE(std::filesystem::exists(root_.path() / "other"));
    }

    TEST_F(LocalOperationQueueTests, AListedDirectoryThatIsAFileByNowStays)
    {
        std::ofstream{root_.path() / "item"} << "keep";
        ASSERT_TRUE(deleteFromExplorer({{Paths::nativeToUtf8(root_.path() / "item"), true}}).has_value());
        const auto completions = waitForCompletions(1);
        ASSERT_EQ(completions.size(), 1u);
        EXPECT_EQ(completions.front().reason, SharedData::OperationCompletionReason::Failed);
        EXPECT_TRUE(std::filesystem::exists(root_.path() / "item"));
    }

    TEST_F(LocalOperationQueueTests, FilesAreDeletedWhilePausedAndDirectoriesWait)
    {
        std::ofstream{root_.path() / "file.txt"} << "file";
        std::filesystem::create_directories(root_.path() / "directory");
        pause(true);
        ASSERT_TRUE(deleteFromExplorer({{Paths::nativeToUtf8(root_.path() / "directory"), true}}).has_value());
        ASSERT_TRUE(deleteFromExplorer({{Paths::nativeToUtf8(root_.path() / "file.txt"), false}}).has_value());

        EXPECT_EQ(waitForCompletions(1).size(), 1u);
        EXPECT_FALSE(std::filesystem::exists(root_.path() / "file.txt"));
        EXPECT_TRUE(std::filesystem::exists(root_.path() / "directory"));

        pause(false);
        EXPECT_EQ(waitForCompletions(2).size(), 2u);
        EXPECT_FALSE(std::filesystem::exists(root_.path() / "directory"));
    }

    TEST_F(LocalOperationQueueTests, WhatIsWrittenWhileItsDeleteWaitsStays)
    {
        const auto file = root_.path() / "file.txt";
        const auto directory = root_.path() / "directory";
        std::ofstream{file} << "old";
        std::filesystem::create_directories(directory);
        pause(true);
        ASSERT_TRUE(
            deleteFromExplorer({{Paths::nativeToUtf8(directory), true}, {Paths::nativeToUtf8(file), false}}).has_value()
        );
        std::ofstream{file} << "newer content";
        pause(false);

        const auto finished = waitForCompletions(1);
        ASSERT_EQ(finished.size(), 1u);
        EXPECT_EQ(finished.front().failedEntries.size(), 1u);
        EXPECT_TRUE(std::filesystem::exists(file));
        EXPECT_FALSE(std::filesystem::exists(directory));
    }

    TEST_F(LocalOperationQueueTests, ACopyAndAMoveRunAfterThePauseEnds)
    {
        const auto copied = makeTree("copied");
        const auto moved = makeTree("moved");
        const auto target = root_.path() / "target";
        std::filesystem::create_directories(target);

        const auto copyId = Ids::generateOperationId();
        pause(true);
        ASSERT_TRUE(addCopy({
                                .operationId = copyId,
                                .request = {.entries = {{.source = local(copied), .destination = local(target / "copied")}}},
                            })
                        .has_value());
        const auto moveId = Ids::generateOperationId();
        ASSERT_TRUE(addCopy({
                                .operationId = moveId,
                                .request =
                                    {.entries = {{.source = local(moved), .destination = local(target / "moved")}},
                                     .move = true},
                            })
                        .has_value());

        EXPECT_TRUE(completionsAfterSettling().empty());
        EXPECT_TRUE(std::filesystem::is_empty(target));

        runOnStrand(
            [this]()
            {
                queue_->pause(false);
            }
        );
        const auto finished = waitForCompletions(2);
        ASSERT_EQ(finished.size(), 2u);
        EXPECT_EQ(finished[0].operationId, copyId);
        EXPECT_EQ(finished[0].reason, SharedData::OperationCompletionReason::Completed);
        EXPECT_EQ(finished[1].operationId, moveId);
        EXPECT_EQ(finished[1].reason, SharedData::OperationCompletionReason::Completed);
        for (auto const& completed : finished)
        {
            ASSERT_TRUE(completed.entryCount.has_value());
            EXPECT_GT(completed.entryCount->arrived, 0u);
            EXPECT_EQ(completed.entryCount->arrived, completed.entryCount->total);
        }
        EXPECT_FALSE(std::filesystem::exists(moved));
        EXPECT_TRUE(std::filesystem::exists(target / "moved" / "inner" / "a.txt"));
        EXPECT_TRUE(std::filesystem::exists(copied / "inner" / "a.txt"));
        EXPECT_TRUE(std::filesystem::exists(target / "copied" / "inner" / "a.txt"));
    }

    TEST_F(LocalOperationQueueTests, AMoveOfARootAndAnEmptyRequestAreRefused)
    {
        const auto rootDirectory = local(std::filesystem::path{root_.path()}.root_path());
        const auto refused = addCopy({
            .operationId = Ids::generateOperationId(),
            .request = {.entries = {{.source = rootDirectory, .destination = local(root_.path() / "root")}}, .move = true},
        });
        ASSERT_FALSE(refused.has_value());
        EXPECT_NE(refused.error().find("backend.localCopy.moveRefused"), std::string::npos) << refused.error();
        EXPECT_FALSE(addCopy({.operationId = Ids::generateOperationId()}).has_value()) << "nothing to copy";
        EXPECT_TRUE(completionsAfterSettling().empty());
    }

    TEST_F(LocalOperationQueueTests, MovesAndReplacingCopiesAreRefusedWhileDeletionIsPrevented)
    {
        const auto tree = makeTree("tree");
        const auto target = root_.path() / "target";
        std::filesystem::create_directories(target);
        const auto request = [&](bool move, bool mayOverwrite)
        {
            return addCopy({
                .operationId = Ids::generateOperationId(),
                .request =
                    {.entries = {{.source = local(tree), .destination = local(target / "tree"), .mayOverwrite = mayOverwrite}},
                     .move = move},
            });
        };

        deletionPrevented_->store(true);
        const auto move = request(true, false);
        ASSERT_FALSE(move.has_value());
        EXPECT_EQ(move.error(), "backend.rpcFilesystem.deletionPrevented");
        EXPECT_FALSE(request(false, true).has_value()) << "replacing a destination deletes it";
        EXPECT_TRUE(completionsAfterSettling().empty());
        EXPECT_TRUE(std::filesystem::exists(tree / "inner" / "a.txt"));

        EXPECT_TRUE(request(false, false).has_value()) << "a plain copy deletes nothing";
        deletionPrevented_->store(false);
        const auto finished = waitForCompletions(1);
        ASSERT_EQ(finished.size(), 1u);
        EXPECT_TRUE(std::filesystem::exists(target / "tree" / "inner" / "a.txt"));
    }
}
