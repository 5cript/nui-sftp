#pragma once

#include <backend/cancels_at_close.hpp>

#include <boost/asio/io_context.hpp>
#include <gtest/gtest.h>

#include <chrono>
#include <optional>
#include <vector>

namespace Test
{
    class CancelsAtCloseTests : public ::testing::Test
    {
      protected:
        boost::asio::io_context ioc{};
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
        std::ignore = CancelsAtClose::start(ioc.get_executor(), 0u, std::chrono::hours{1}, recordEnd());
        EXPECT_EQ(ends, std::vector<bool>{true});
    }

    TEST_F(CancelsAtCloseTests, ItEndsOnceEveryQueueReportedAndNotAgain)
    {
        const auto waiting = CancelsAtClose::start(ioc.get_executor(), 2u, std::chrono::milliseconds{20}, recordEnd());
        waiting->reported();
        EXPECT_TRUE(ends.empty());
        waiting->reported();
        EXPECT_EQ(ends, std::vector<bool>{true});

        // The cancelled timer runs out without a second end.
        ioc.run_for(std::chrono::seconds{5});
        waiting->reported();
        EXPECT_EQ(ends, std::vector<bool>{true});
    }

    TEST_F(CancelsAtCloseTests, AQueueThatDoesNotReportEndsItAfterTheLimit)
    {
        const auto limit = std::chrono::milliseconds{50};
        std::optional<std::chrono::steady_clock::duration> waited{};
        const auto started = std::chrono::steady_clock::now();
        const auto waiting = CancelsAtClose::start(
            ioc.get_executor(),
            2u,
            limit,
            [this, &waited, started](bool allReported)
            {
                waited = std::chrono::steady_clock::now() - started;
                ends.push_back(allReported);
            }
        );
        waiting->reported();
        ioc.run_for(std::chrono::seconds{5});

        EXPECT_EQ(ends, std::vector<bool>{false});
        ASSERT_TRUE(waited.has_value());
        EXPECT_GE(*waited, limit);
        waiting->reported();
        EXPECT_EQ(ends, std::vector<bool>{false});
    }

    TEST_F(CancelsAtCloseTests, ItEndsAfterTheLimitThoughNoOneHoldsIt)
    {
        std::ignore = CancelsAtClose::start(ioc.get_executor(), 1u, std::chrono::milliseconds{20}, recordEnd());
        ioc.run_for(std::chrono::seconds{5});
        EXPECT_EQ(ends, std::vector<bool>{false});
    }
}
