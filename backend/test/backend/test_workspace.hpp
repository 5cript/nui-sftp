#pragma once

#include <backend/ftp/ftp_engine_context.hpp>
#include <backend/session_manager.hpp>
#include <backend/workspace.hpp>
#include <persistence/state_holder.hpp>
#include <utility/temporary_directory.hpp>
#include "nui_env.hpp"

#include <boost/asio/thread_pool.hpp>
#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <expected>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

extern std::filesystem::path temporaryRoot;

namespace Test
{
    class WorkspaceTests : public ::testing::Test
    {
      public:
        void SetUp() override
        {
            if (!NuiEnv::instance().available())
                GTEST_SKIP() << "No display available; skipping workspace tests";
            auto& env = NuiEnv::instance();
            workspaces_ = std::make_shared<Workspaces>(
                pool_.get_executor(),
                *env.window,
                *env.hub,
                std::make_shared<std::atomic_bool const>(false),
                std::make_shared<WrittenFiles>()
            );
        }

        void TearDown() override
        {
            workspaces_.reset();
            pool_.join();
        }

        std::shared_ptr<Workspace> openObserved(Workspaces& workspaces)
        {
            auto workspace = workspaces.open(Ids::generateWorkspaceId());
            workspace->localOperations().setCompletionObserver(
                [this](SharedData::OperationCompleted const& completed)
                {
                    {
                        const std::scoped_lock lock{completionsMutex_};
                        completions_.push_back(completed);
                    }
                    completionsChanged_.notify_all();
                }
            );
            return workspace;
        }

        /** @brief Queues the delete of a new directory @p name. */
        Ids::OperationId deleteIn(Workspace& workspace, std::string const& name)
        {
            const auto directory = root_.path() / name;
            std::filesystem::create_directories(directory);
            std::ofstream{directory / "file.txt"} << "text";
            const auto operationId = Ids::generateOperationId();
            EXPECT_TRUE(workspace.localOperations().addDelete({
                .operationId = operationId,
                .targets = {Paths::LocalPath::make(directory).value()},
                .recursive = true,
            }));
            return operationId;
        }

        /** @brief How @p operationId ended, nothing when it does not end in time. */
        std::optional<SharedData::OperationCompletionReason> waitForEnd(Ids::OperationId const& operationId)
        {
            std::unique_lock lock{completionsMutex_};
            const auto found = [this, &operationId]()
            {
                return std::ranges::find(completions_, operationId, &SharedData::OperationCompleted::operationId);
            };
            const auto ended = completionsChanged_.wait_for(
                lock,
                std::chrono::seconds{10},
                [this, &found]()
                {
                    return found() != completions_.end();
                }
            );
            return ended ? std::optional{found()->reason} : std::nullopt;
        }

        /** @brief Runs @p function on the strand of the workspaces and waits for it. */
        void runOnStrand(std::function<void()> const& function)
        {
            std::promise<void> done;
            workspaces_->within_strand_do_no_recurse(
                [&function, &done]()
                {
                    function();
                    done.set_value();
                }
            );
            done.get_future().wait();
        }

        std::size_t countLocalOperations()
        {
            std::promise<std::size_t> counted;
            workspaces_->countLocalOperations(
                [&counted](std::size_t count)
                {
                    counted.set_value(count);
                }
            );
            return counted.get_future().get();
        }

      protected:
        using Reason = SharedData::OperationCompletionReason;

        boost::asio::thread_pool pool_{3};
        std::shared_ptr<Workspaces> workspaces_{};
        std::mutex completionsMutex_{};
        std::condition_variable completionsChanged_{};
        std::vector<SharedData::OperationCompleted> completions_{};
        Utility::TemporaryDirectory root_{temporaryRoot, true};
    };

    TEST_F(WorkspaceTests, AWorkspaceIsFoundUntilItCloses)
    {
        const auto workspace = workspaces_->open(Ids::generateWorkspaceId());

        EXPECT_EQ(workspaces_->find(workspace->id()), workspace);
        EXPECT_EQ(workspaces_->open(workspace->id()), workspace);
        EXPECT_EQ(workspaces_->find(Ids::generateWorkspaceId()), nullptr);

        runOnStrand(
            [&]()
            {
                workspaces_->close(workspace->id());
            }
        );
        EXPECT_EQ(workspaces_->find(workspace->id()), nullptr);
    }

    TEST_F(WorkspaceTests, APauseHoldsTheLocalOperationsOfItsWorkspaceOnly)
    {
        const auto paused = openObserved(*workspaces_);
        const auto running = openObserved(*workspaces_);
        runOnStrand(
            [&]()
            {
                paused->localOperations().pause(true);
            }
        );
        const auto held = deleteIn(*paused, "held");
        const auto free = deleteIn(*running, "free");

        EXPECT_EQ(waitForEnd(free), Reason::Completed);
        EXPECT_EQ(countLocalOperations(), 1u);
        EXPECT_TRUE(std::filesystem::exists(root_.path() / "held" / "file.txt"));

        runOnStrand(
            [&]()
            {
                paused->localOperations().pause(false);
            }
        );
        EXPECT_EQ(waitForEnd(held), Reason::Completed);
    }

    TEST_F(WorkspaceTests, ACloseCancelsTheLocalOperationsOfItsWorkspaceOnly)
    {
        const auto closing = openObserved(*workspaces_);
        const auto staying = openObserved(*workspaces_);
        runOnStrand(
            [&]()
            {
                closing->localOperations().pause(true);
                staying->localOperations().pause(true);
            }
        );
        const auto canceled = deleteIn(*closing, "canceled");
        const auto kept = deleteIn(*staying, "kept");
        runOnStrand(
            [&]()
            {
                workspaces_->close(closing->id());
            }
        );

        EXPECT_EQ(waitForEnd(canceled), Reason::Canceled);
        EXPECT_TRUE(std::filesystem::exists(root_.path() / "canceled" / "file.txt"));
        runOnStrand(
            [&]()
            {
                staying->localOperations().pause(false);
            }
        );
        EXPECT_EQ(waitForEnd(kept), Reason::Completed);
    }

    TEST_F(WorkspaceTests, AShutdownCancelsWhatEveryWorkspaceHolds)
    {
        const auto first = openObserved(*workspaces_);
        const auto second = openObserved(*workspaces_);
        runOnStrand(
            [&]()
            {
                first->localOperations().pause(true);
                second->localOperations().pause(true);
            }
        );
        const auto inFirst = deleteIn(*first, "first");
        const auto inSecond = deleteIn(*second, "second");

        workspaces_->shutdown();

        EXPECT_EQ(waitForEnd(inFirst), Reason::Canceled);
        EXPECT_EQ(waitForEnd(inSecond), Reason::Canceled);
        EXPECT_EQ(countLocalOperations(), 0u);
    }

    TEST_F(WorkspaceTests, LocalOperationsGoOnAndEndWhileASessionConnects)
    {
        auto& env = NuiEnv::instance();
        FtpEngineContext ftpEngine{1u};
        Persistence::StateHolder stateHolder{};
        const auto manager = std::make_shared<SessionManager>(
            pool_.get_executor(), stateHolder, *env.window, *env.hub, ftpEngine
        );
        const auto workspace = openObserved(manager->workspaces());

        std::promise<void> connecting;
        std::promise<void> serverAnswers;
        std::promise<void> connected;
        manager->addSession(
            workspace,
            [&](std::function<void()>) -> std::expected<SessionConnection, std::string>
            {
                connecting.set_value();
                serverAnswers.get_future().wait();
                return std::unexpected("refused");
            },
            {},
            [&](std::optional<Ids::SessionId> const&, std::optional<std::string> const&)
            {
                connected.set_value();
            }
        );
        connecting.get_future().wait();

        EXPECT_EQ(waitForEnd(deleteIn(*workspace, "during-connect")), Reason::Completed);

        serverAnswers.set_value();
        connected.get_future().wait();
        manager->shutdown();
    }
}
