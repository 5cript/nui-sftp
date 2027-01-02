#pragma once

#include <remote_io/transfer_rate_limiter.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <memory>
#include <utility>

namespace RemoteIo::Test
{
    namespace TransferRateLimiterTestDetail
    {
        using Clock = TransferRateLimiter::Clock;
        using namespace std::chrono_literals;

        inline constexpr std::size_t kibibyte = 1024u;

        /** @brief A time the tests count from, the clock itself is never read. */
        inline Clock::time_point start()
        {
            return Clock::time_point{} + 1h;
        }

        inline std::shared_ptr<TransferRateLimiter> limiterWith(TransferRateLimits const& limits)
        {
            auto limiter = TransferRateLimiter::create();
            limiter->set(limits, start());
            return limiter;
        }

        /**
         * @brief The time a transfer that moves every turn at once needs for @p total bytes in pieces of
         *        @p piece: when its last piece may move.
         */
        inline Clock::duration timeToMove(TransferThrottle& throttle, std::size_t total, std::size_t piece)
        {
            auto now = start();
            std::size_t left = total;
            while (left > 0)
            {
                const auto permitted = throttle.permit(std::min(left, piece), now);
                if (permitted == 0)
                {
                    now = throttle.readyAt();
                    continue;
                }
                throttle.moved(permitted);
                left -= permitted;
            }
            return now - start();
        }
    }

    TEST(TransferRateLimiterTests, WithoutALimitATurnIsAllThatWasWantedAtOnce)
    {
        using namespace TransferRateLimiterTestDetail;

        const auto limiter = TransferRateLimiter::create();
        const auto turn = limiter->reserve(TransferDirection::Download, 64u * kibibyte, start());

        EXPECT_EQ(turn.bytes, 64u * kibibyte);
        EXPECT_EQ(turn.readyAt, start());
        EXPECT_FALSE(turn.limited);
    }

    TEST(TransferRateLimiterTests, ATurnHoldsATenthOfASecondOfContent)
    {
        using namespace TransferRateLimiterTestDetail;

        const auto limiter = limiterWith({.downloadBytesPerSecond = 1000u * kibibyte});
        const auto turn = limiter->reserve(TransferDirection::Download, 1000u * kibibyte, start());

        EXPECT_EQ(turn.bytes, 100u * kibibyte);
        EXPECT_TRUE(turn.limited);
    }

    TEST(TransferRateLimiterTests, ATurnAtALowRateIsStillWorthARequest)
    {
        using namespace TransferRateLimiterTestDetail;

        const auto limiter = limiterWith({.downloadBytesPerSecond = 10u * kibibyte});
        const auto turn = limiter->reserve(TransferDirection::Download, 64u * kibibyte, start());

        EXPECT_EQ(turn.bytes, TransferRateLimiter::smallestTurn);
    }

    TEST(TransferRateLimiterTests, ATurnIsNoLargerThanWhatWasWanted)
    {
        using namespace TransferRateLimiterTestDetail;

        const auto limiter = limiterWith({.downloadBytesPerSecond = 1000u * kibibyte});
        const auto turn = limiter->reserve(TransferDirection::Download, 10u * kibibyte, start());

        EXPECT_EQ(turn.bytes, 10u * kibibyte);
    }

    TEST(TransferRateLimiterTests, TheTurnsOfADirectionFollowEachOther)
    {
        using namespace TransferRateLimiterTestDetail;

        const auto limiter = limiterWith({.downloadBytesPerSecond = 100u * kibibyte});
        const auto first = limiter->reserve(TransferDirection::Download, 10u * kibibyte, start());
        const auto second = limiter->reserve(TransferDirection::Download, 10u * kibibyte, start());
        const auto third = limiter->reserve(TransferDirection::Download, 10u * kibibyte, start());

        EXPECT_EQ(first.readyAt, start());
        EXPECT_EQ(second.readyAt, start() + 100ms);
        EXPECT_EQ(third.readyAt, start() + 200ms);
    }

    TEST(TransferRateLimiterTests, TheDirectionsDoNotHoldEachOtherBack)
    {
        using namespace TransferRateLimiterTestDetail;

        const auto limiter = limiterWith({
            .downloadBytesPerSecond = 100u * kibibyte,
            .uploadBytesPerSecond = 100u * kibibyte,
        });
        limiter->reserve(TransferDirection::Download, 10u * kibibyte, start());
        const auto upload = limiter->reserve(TransferDirection::Upload, 10u * kibibyte, start());

        EXPECT_EQ(upload.readyAt, start());
    }

    TEST(TransferRateLimiterTests, ADirectionWithoutALimitIsFreeNextToALimitedOne)
    {
        using namespace TransferRateLimiterTestDetail;

        const auto limiter = limiterWith({.downloadBytesPerSecond = 100u * kibibyte});
        const auto upload = limiter->reserve(TransferDirection::Upload, 512u * kibibyte, start());

        EXPECT_EQ(upload.bytes, 512u * kibibyte);
        EXPECT_FALSE(upload.limited);
    }

    TEST(TransferRateLimiterTests, AQuietDirectionMayMoveAQuarterSecondAtOnceAndNoMore)
    {
        using namespace TransferRateLimiterTestDetail;

        const auto limiter = limiterWith({.downloadBytesPerSecond = 100u * kibibyte});
        const auto later = start() + 10s;
        const auto first = limiter->reserve(TransferDirection::Download, 10u * kibibyte, later);
        const auto second = limiter->reserve(TransferDirection::Download, 10u * kibibyte, later);
        const auto third = limiter->reserve(TransferDirection::Download, 10u * kibibyte, later);
        const auto fourth = limiter->reserve(TransferDirection::Download, 10u * kibibyte, later);

        EXPECT_EQ(first.readyAt, later);
        EXPECT_EQ(second.readyAt, later);
        EXPECT_EQ(third.readyAt, later);
        EXPECT_EQ(fourth.readyAt, later + 50ms);
    }

    TEST(TransferRateLimiterTests, AChangeOfTheLimitsStartsANewEpoch)
    {
        using namespace TransferRateLimiterTestDetail;

        const auto limiter = limiterWith({.downloadBytesPerSecond = 100u * kibibyte});
        const auto before = limiter->reserve(TransferDirection::Download, 10u * kibibyte, start());
        limiter->set({.downloadBytesPerSecond = 200u * kibibyte}, start() + 1s);
        const auto after = limiter->reserve(TransferDirection::Download, 10u * kibibyte, start() + 1s);

        EXPECT_NE(before.epoch, after.epoch);
        EXPECT_EQ(after.epoch, limiter->epoch());
        EXPECT_EQ(limiter->limits(), (TransferRateLimits{.downloadBytesPerSecond = 200u * kibibyte}));
    }

    TEST(TransferRateLimiterTests, ANewLimitCountsFromItsChangeNotFromTurnsReservedBefore)
    {
        using namespace TransferRateLimiterTestDetail;

        const auto limiter = limiterWith({.downloadBytesPerSecond = 10u * kibibyte});
        for (int turn = 0; turn < 20; ++turn)
            limiter->reserve(TransferDirection::Download, 4u * kibibyte, start());
        limiter->set({.downloadBytesPerSecond = 1000u * kibibyte}, start() + 1s);
        const auto after = limiter->reserve(TransferDirection::Download, 10u * kibibyte, start() + 1s);

        EXPECT_EQ(after.readyAt, start() + 1s);
    }

    TEST(TransferRateLimiterTests, AChangeOfTheLimitsCallsItsListeners)
    {
        using namespace TransferRateLimiterTestDetail;

        const auto limiter = TransferRateLimiter::create();
        int calls = 0;
        const auto listener = limiter->onChange([&calls]() {
            ++calls;
        });
        limiter->set({.downloadBytesPerSecond = 100u * kibibyte}, start());
        limiter->set({}, start());

        EXPECT_EQ(calls, 2);
    }

    TEST(TransferRateLimiterTests, AnEndedListenerIsNotCalled)
    {
        using namespace TransferRateLimiterTestDetail;

        const auto limiter = TransferRateLimiter::create();
        int calls = 0;
        {
            const auto listener = limiter->onChange([&calls]() {
                ++calls;
            });
        }
        limiter->set({.downloadBytesPerSecond = 100u * kibibyte}, start());

        EXPECT_EQ(calls, 0);
    }

    TEST(TransferRateLimiterTests, AListenerMayOutliveItsLimiter)
    {
        using namespace TransferRateLimiterTestDetail;

        auto limiter = TransferRateLimiter::create();
        auto listener = limiter->onChange([]() {});
        limiter.reset();

        SUCCEED();
    }

    TEST(TransferThrottleTests, AThrottleWaitsForItsTurn)
    {
        using namespace TransferRateLimiterTestDetail;

        const auto limiter = limiterWith({.downloadBytesPerSecond = 100u * kibibyte});
        TransferThrottle first{limiter, TransferDirection::Download};
        TransferThrottle second{limiter, TransferDirection::Download};

        EXPECT_EQ(first.permit(10u * kibibyte, start()), 10u * kibibyte);
        EXPECT_EQ(second.permit(10u * kibibyte, start()), 0u);
        EXPECT_EQ(second.readyAt(), start() + 100ms);
        EXPECT_EQ(second.permit(10u * kibibyte, start() + 99ms), 0u);
        EXPECT_EQ(second.permit(10u * kibibyte, start() + 100ms), 10u * kibibyte);
    }

    TEST(TransferThrottleTests, ContentThatDidNotMoveStaysPermitted)
    {
        using namespace TransferRateLimiterTestDetail;

        const auto limiter = limiterWith({.downloadBytesPerSecond = 100u * kibibyte});
        TransferThrottle throttle{limiter, TransferDirection::Download};

        ASSERT_EQ(throttle.permit(10u * kibibyte, start()), 10u * kibibyte);
        throttle.moved(4u * kibibyte);

        EXPECT_EQ(throttle.permit(10u * kibibyte, start()), 6u * kibibyte);
        EXPECT_EQ(limiter->reserve(TransferDirection::Download, kibibyte, start()).readyAt, start() + 100ms);
    }

    TEST(TransferThrottleTests, ARestBelowTheSmallestPieceGoesWithTheNextTurn)
    {
        using namespace TransferRateLimiterTestDetail;

        const auto limiter = limiterWith({.downloadBytesPerSecond = 100u * kibibyte});
        TransferThrottle throttle{limiter, TransferDirection::Download, 4u * kibibyte};
        ASSERT_EQ(throttle.permit(10u * kibibyte, start()), 10u * kibibyte);
        throttle.moved(9u * kibibyte);

        EXPECT_EQ(throttle.permit(10u * kibibyte, start()), 0u);
        EXPECT_EQ(throttle.readyAt(), start() + 100ms);
        EXPECT_EQ(throttle.permit(10u * kibibyte, start() + 100ms), 10u * kibibyte);
    }

    TEST(TransferThrottleTests, ARestThatCoversWhatIsWantedMovesAtOnce)
    {
        using namespace TransferRateLimiterTestDetail;

        const auto limiter = limiterWith({.downloadBytesPerSecond = 100u * kibibyte});
        TransferThrottle throttle{limiter, TransferDirection::Download, 4u * kibibyte};
        ASSERT_EQ(throttle.permit(10u * kibibyte, start()), 10u * kibibyte);
        throttle.moved(9u * kibibyte);

        EXPECT_EQ(throttle.permit(kibibyte, start()), kibibyte);
    }

    TEST(TransferThrottleTests, AThrottleAsksAgainAfterAChangeOfTheLimits)
    {
        using namespace TransferRateLimiterTestDetail;

        const auto limiter = limiterWith({.downloadBytesPerSecond = 10u * kibibyte});
        TransferThrottle first{limiter, TransferDirection::Download};
        TransferThrottle second{limiter, TransferDirection::Download};
        ASSERT_EQ(first.permit(4u * kibibyte, start()), 4u * kibibyte);
        ASSERT_EQ(second.permit(4u * kibibyte, start()), 0u);
        ASSERT_EQ(second.readyAt(), start() + 400ms);

        limiter->set({}, start() + 10ms);

        EXPECT_EQ(second.permit(64u * kibibyte, start() + 10ms), 64u * kibibyte);
    }

    TEST(TransferThrottleTests, ATransferTakesAsLongAsItsContentAtTheRate)
    {
        using namespace TransferRateLimiterTestDetail;

        const auto limiter = limiterWith({.downloadBytesPerSecond = 32u * kibibyte});
        TransferThrottle throttle{limiter, TransferDirection::Download};

        // The last turn is not waited out: 60 KiB at 32 KiB/s.
        EXPECT_EQ(timeToMove(throttle, 64u * kibibyte, 32u * kibibyte), 1875ms);
    }

    TEST(TransferThrottleTests, ParallelTransfersShareTheRate)
    {
        using namespace TransferRateLimiterTestDetail;

        const auto limiter = limiterWith({.uploadBytesPerSecond = 40u * kibibyte});
        TransferThrottle first{limiter, TransferDirection::Upload};
        TransferThrottle second{limiter, TransferDirection::Upload};

        auto now = start();
        std::size_t firstMoved = 0;
        std::size_t secondMoved = 0;
        const auto step = [&now](TransferThrottle& throttle, std::size_t& moved) {
            const auto permitted = throttle.permit(32u * kibibyte, now);
            throttle.moved(permitted);
            moved += permitted;
        };
        for (int tick = 0; tick <= 100; ++tick)
        {
            step(first, firstMoved);
            step(second, secondMoved);
            now += 100ms;
        }

        // Ten seconds at 40 KiB/s, one turn of each more or less.
        EXPECT_NEAR(static_cast<double>(firstMoved + secondMoved), 400.0 * kibibyte, 8.0 * kibibyte);
        EXPECT_NEAR(static_cast<double>(firstMoved), static_cast<double>(secondMoved), 4.0 * kibibyte);
    }
}
