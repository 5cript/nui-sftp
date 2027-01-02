#pragma once

#include <backend/cancels_at_close.hpp>

#include <boost/asio/io_context.hpp>
#include <gtest/gtest.h>

#include <chrono>
#include <future>
#include <optional>
#include <thread>
#include <vector>

namespace Test
{
    class CancelsAtCloseTests : public ::testing::Test
    {
      protected:
        boost::asio::io_context ioContext{};
        std::vector<bool> ends{};

        CancelsAtClose::OnEnd recordEnd()
        {
            return [this](bool allReported)
            {
                ends.push_back(allReported);
            };
        }
    };

    TEST_F(CancelsAtCloseTests, WithoutQueuesItEndsAtOnce)
    {
        std::ignore = CancelsAtClose::start(ioContext.get_executor(), 0u, std::chrono::hours{1}, recordEnd());
        EXPECT_EQ(ends, std::vector<bool>{true});
    }

    TEST_F(CancelsAtCloseTests, ItEndsOnceEveryQueueReportedAndNotAgain)
    {
        const auto waiting =
            CancelsAtClose::start(ioContext.get_executor(), 2u, std::chrono::milliseconds{20}, recordEnd());
        waiting->reported();
        EXPECT_TRUE(ends.empty());
        waiting->reported();
        EXPECT_EQ(ends, std::vector<bool>{true});

        // The timer runs out without a second end.
        ioContext.run_for(std::chrono::seconds{5});
        waiting->reported();
        EXPECT_EQ(ends, std::vector<bool>{true});
    }

    TEST_F(CancelsAtCloseTests, AQueueThatDoesNotReportEndsItAfterTheLimit)
    {
        const auto limit = std::chrono::milliseconds{50};
        std::optional<std::chrono::steady_clock::duration> waited{};
        const auto started = std::chrono::steady_clock::now();
        const auto waiting = CancelsAtClose::start(
            ioContext.get_executor(),
            2u,
            limit,
            [this, &waited, started](bool allReported)
            {
                waited = std::chrono::steady_clock::now() - started;
                ends.push_back(allReported);
            }
        );
        waiting->reported();
        ioContext.run_for(std::chrono::seconds{5});

        EXPECT_EQ(ends, std::vector<bool>{false});
        ASSERT_TRUE(waited.has_value());
        EXPECT_GE(*waited, limit);
        waiting->reported();
        EXPECT_EQ(ends, std::vector<bool>{false});
    }

    TEST_F(CancelsAtCloseTests, ItEndsAfterTheLimitThoughNoOneHoldsIt)
    {
        std::ignore = CancelsAtClose::start(ioContext.get_executor(), 1u, std::chrono::milliseconds{20}, recordEnd());
        ioContext.run_for(std::chrono::seconds{5});
        EXPECT_EQ(ends, std::vector<bool>{false});
    }

    TEST_F(CancelsAtCloseTests, TheLimitEndsItWhileTheThreadOfTheQueuesIsBusy)
    {
        std::promise<bool> ended{};
        auto endedFuture = ended.get_future();
        const auto waiting = CancelsAtClose::start(
            ioContext.get_executor(),
            1u,
            std::chrono::milliseconds{20},
            [&ended](bool allReported)
            {
                ended.set_value(allReported);
            }
        );
        std::thread timerThread{[this]()
            {
                ioContext.run_for(std::chrono::seconds{5});
            }};

        // This thread stands for the strand that cancels, busy until the limit ended the wait.
        ASSERT_EQ(endedFuture.wait_for(std::chrono::seconds{5}), std::future_status::ready);
        EXPECT_FALSE(endedFuture.get());
        waiting->reported();
        timerThread.join();
    }

    TEST_F(CancelsAtCloseTests, ReportsFromSeveralThreadsEndItOnce)
    {
        constexpr std::size_t queues = 8u;
        const auto waiting =
            CancelsAtClose::start(ioContext.get_executor(), queues, std::chrono::hours{1}, recordEnd());
        std::vector<std::thread> reporters{};
        for (std::size_t index = 0; index < queues; ++index)
        {
            reporters.emplace_back(
                [&waiting]()
                {
                    waiting->reported();
                }
            );
        }
        for (auto& reporter : reporters)
            reporter.join();
        EXPECT_EQ(ends, std::vector<bool>{true});
    }
}
