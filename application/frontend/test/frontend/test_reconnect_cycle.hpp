#pragma once

#include <frontend/reconnect_cycle.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

class ReconnectCycleTests : public ::testing::Test
{
  protected:
    using Limits = ReconnectCycle::Limits;

    struct Waiting
    {
        std::chrono::milliseconds due{};
        std::function<void()> callback{};
        std::weak_ptr<void> timer{};
    };

    /**
     * @brief Runs the timers that are due within @p duration, in the order of their time.
     */
    void pass(std::chrono::milliseconds duration)
    {
        const auto end = now_ + duration;
        while (runNext(end))
        {}
        now_ = end;
    }

    bool runNext(std::chrono::milliseconds end)
    {
        std::erase_if(
            waiting_,
            [](Waiting const& candidate)
            {
                return candidate.timer.expired();
            }
        );
        const auto next = std::ranges::min_element(waiting_, {}, &Waiting::due);
        if (next == waiting_.end() || next->due > end)
            return false;
        now_ = next->due;
        const auto callback = std::move(next->callback);
        waiting_.erase(next);
        callback();
        return true;
    }

    std::chrono::milliseconds now_{0};
    std::vector<Waiting> waiting_{};
    int attempts_{0};
    int dropped_{0};
    int givenUp_{0};
    std::vector<std::pair<int, std::chrono::seconds>> progress_{};
    ReconnectCycle cycle_{{
        .startTimer =
            [this](std::chrono::milliseconds delay, std::function<void()> callback)
        {
            auto timer = std::make_shared<int>(0);
            waiting_.push_back({.due = now_ + delay, .callback = std::move(callback), .timer = timer});
            return ReconnectCycle::Timer{std::move(timer)};
        },
        .startAttempt =
            [this]()
        {
            ++attempts_;
        },
        .dropAttempt =
            [this]()
        {
            ++dropped_;
        },
        .onProgress =
            [this](int attempt, std::chrono::seconds wait)
        {
            progress_.emplace_back(attempt, wait);
        },
        .onGivenUp =
            [this]()
        {
            ++givenUp_;
        },
    }};
};

TEST_F(ReconnectCycleTests, StartsTheFirstAttemptAtOnce)
{
    cycle_.start();
    EXPECT_TRUE(cycle_.isActive());
    EXPECT_EQ(attempts_, 1);
    EXPECT_EQ(progress_.back(), std::pair(1, std::chrono::seconds{0}));
}

TEST_F(ReconnectCycleTests, StartingAgainDoesNotStartASecondAttempt)
{
    cycle_.start();
    cycle_.start();
    EXPECT_EQ(attempts_, 1);
}

TEST_F(ReconnectCycleTests, WaitsTwiceAsLongAfterEachFailure)
{
    using namespace std::chrono_literals;
    EXPECT_EQ(ReconnectCycle::waitAfter(1, 16s), 1s);
    EXPECT_EQ(ReconnectCycle::waitAfter(2, 16s), 2s);
    EXPECT_EQ(ReconnectCycle::waitAfter(5, 16s), 16s);
    EXPECT_EQ(ReconnectCycle::waitAfter(6, 16s), 16s);
    EXPECT_EQ(ReconnectCycle::waitAfter(1000, 16s), 16s);
    EXPECT_EQ(ReconnectCycle::waitAfter(1, 200ms), 200ms);
}

TEST_F(ReconnectCycleTests, TriesAgainOnceTheWaitIsOver)
{
    using namespace std::chrono_literals;
    cycle_.start();
    cycle_.failed({});
    pass(999ms);
    EXPECT_EQ(attempts_, 1);
    pass(1ms);
    EXPECT_EQ(attempts_, 2);
    cycle_.failed({});
    pass(1999ms);
    EXPECT_EQ(attempts_, 2);
    pass(1ms);
    EXPECT_EQ(attempts_, 3);
}

TEST_F(ReconnectCycleTests, CountsTheSecondsDownForTheNextAttempt)
{
    using namespace std::chrono_literals;
    cycle_.start();
    cycle_.failed({});
    pass(1s);
    progress_.clear();
    cycle_.failed({});
    EXPECT_EQ(progress_.back(), std::pair(3, std::chrono::seconds{2}));
    pass(1s);
    EXPECT_EQ(progress_.back(), std::pair(3, std::chrono::seconds{1}));
}

TEST_F(ReconnectCycleTests, GivesUpAfterTheLastAttempt)
{
    using namespace std::chrono_literals;
    const Limits limits{.maximumAttempts = 2};
    cycle_.start();
    EXPECT_FALSE(cycle_.isLastAttempt(limits));
    cycle_.failed(limits);
    pass(1s);
    EXPECT_TRUE(cycle_.isLastAttempt(limits));
    cycle_.failed(limits);
    EXPECT_EQ(givenUp_, 1);
    EXPECT_FALSE(cycle_.isActive());
    pass(1min);
    EXPECT_EQ(attempts_, 2);
}

TEST_F(ReconnectCycleTests, TryingNowSkipsTheWaitAndItsTimers)
{
    using namespace std::chrono_literals;
    cycle_.start();
    cycle_.failed({});
    cycle_.tryNow();
    EXPECT_EQ(attempts_, 2);
    pass(1min);
    EXPECT_EQ(attempts_, 2);
}

TEST_F(ReconnectCycleTests, StoppingDropsTheAttemptAndTheTimers)
{
    using namespace std::chrono_literals;
    cycle_.start();
    cycle_.failed({});
    cycle_.stop();
    EXPECT_EQ(givenUp_, 1);
    EXPECT_GE(dropped_, 1);
    pass(1min);
    EXPECT_EQ(attempts_, 1);
}

TEST_F(ReconnectCycleTests, AFailureAfterStoppingDoesNothing)
{
    using namespace std::chrono_literals;
    cycle_.start();
    cycle_.stop();
    cycle_.failed({});
    pass(1min);
    EXPECT_EQ(attempts_, 1);
    EXPECT_EQ(givenUp_, 1);
}

TEST_F(ReconnectCycleTests, SuccessEndsTheCycleWithoutGivingUp)
{
    cycle_.start();
    cycle_.succeeded();
    EXPECT_FALSE(cycle_.isActive());
    EXPECT_EQ(givenUp_, 0);
    EXPECT_EQ(dropped_, 0);
}

TEST_F(ReconnectCycleTests, ANewCycleCountsFromOne)
{
    using namespace std::chrono_literals;
    cycle_.start();
    cycle_.failed({});
    pass(1s);
    cycle_.stop();
    cycle_.start();
    EXPECT_EQ(progress_.back(), std::pair(1, std::chrono::seconds{0}));
}
