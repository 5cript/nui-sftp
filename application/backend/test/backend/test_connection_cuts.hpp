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
    class CountedTarget : public ConnectionCuts::Target
    {
      public:
        void cutOff() noexcept override
        {
            entered.set_value();
            if (holdCut)
                released.wait(false);
            ++cuts;
        }

        std::atomic_int cuts{0};
        bool holdCut{false};
        std::atomic_bool released{false};
        std::promise<void> entered{};
    };

    TEST(ConnectionCutsTests, ACutOfAllReachesTheTargetsAddedAndNotForgotten)
    {
        ConnectionCuts cuts{};
        CountedTarget kept{};
        CountedTarget forgotten{};
        cuts.add(Ids::makeSessionId("kept"), kept);
        cuts.add(Ids::makeSessionId("forgotten"), forgotten);
        cuts.forget(forgotten);

        cuts.cutAll();

        EXPECT_EQ(kept.cuts, 1);
        EXPECT_EQ(forgotten.cuts, 0);
    }

    TEST(ConnectionCutsTests, ACutOfASessionReachesOnlyItsTarget)
    {
        ConnectionCuts cuts{};
        CountedTarget closing{};
        CountedTarget other{};
        cuts.add(Ids::makeSessionId("closing"), closing);
        cuts.add(Ids::makeSessionId("other"), other);

        cuts.cut(Ids::makeSessionId("closing"));

        EXPECT_EQ(closing.cuts, 1);
        EXPECT_EQ(other.cuts, 0);
    }

    TEST(ConnectionCutsTests, ACutOfAForgottenSessionReachesNothing)
    {
        ConnectionCuts cuts{};
        CountedTarget forgotten{};
        cuts.add(Ids::makeSessionId("forgotten"), forgotten);
        cuts.forget(forgotten);

        cuts.cut(Ids::makeSessionId("forgotten"));

        EXPECT_EQ(forgotten.cuts, 0);
    }

    TEST(ConnectionCutsTests, AForgetWaitsForTheCutUnderWay)
    {
        ConnectionCuts cuts{};
        CountedTarget connection{};
        connection.holdCut = true;
        cuts.add(Ids::makeSessionId("session"), connection);
        auto entered = connection.entered.get_future();
        std::thread cutter{[&cuts]()
            {
                cuts.cut(Ids::makeSessionId("session"));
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
