#pragma once

#include <backend/connection_cuts.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <thread>

namespace Test
{
    /**
     * @brief Counts its cuts, a cut can be held until the test lets it end.
     */
    class CountedConnection : public RemoteIo::IConnection
    {
      public:
        void start() override
        {}

        void cutOff() noexcept override
        {
            entered.set_value();
            if (holdCut)
                released.wait(false);
            ++cuts;
        }

        std::future<std::expected<std::weak_ptr<RemoteIo::IRemoteFileSystem>, RemoteIo::RemoteError>>
        createFileSystem() override
        {
            return {};
        }

        std::shared_ptr<RemoteIo::TransferRateLimiter> rateLimiter() const override
        {
            return nullptr;
        }

        std::atomic_int cuts{0};
        bool holdCut{false};
        std::atomic_bool released{false};
        std::promise<void> entered{};
    };

    TEST(ConnectionCutsTests, ACutReachesTheConnectionsAddedAndNotForgotten)
    {
        ConnectionCuts cuts{};
        CountedConnection kept{};
        CountedConnection forgotten{};
        cuts.add(kept);
        cuts.add(forgotten);
        cuts.forget(forgotten);

        cuts.cutAll();

        EXPECT_EQ(kept.cuts, 1);
        EXPECT_EQ(forgotten.cuts, 0);
    }

    TEST(ConnectionCutsTests, AForgetWaitsForTheCutUnderWay)
    {
        ConnectionCuts cuts{};
        CountedConnection connection{};
        connection.holdCut = true;
        cuts.add(connection);
        auto entered = connection.entered.get_future();
        std::thread cutter{[&cuts]()
            {
                cuts.cutAll();
            }};
        ASSERT_EQ(entered.wait_for(std::chrono::seconds{5}), std::future_status::ready);

        auto forgotten = std::async(
            std::launch::async,
            [&cuts, &connection]()
            {
                cuts.forget(connection);
                return connection.cuts.load();
            }
        );
        connection.released = true;
        connection.released.notify_all();

        EXPECT_EQ(forgotten.get(), 1);
        cutter.join();
    }
}
