#pragma once

#include <backend/app_close.hpp>

#include <gtest/gtest.h>

#include <chrono>

namespace Test
{
    class AppCloseTests : public ::testing::Test
    {
      protected:
        int asked = 0;
        int terminated = 0;
        AppClose appClose{{
            .askFrontend =
                [this]()
            {
                ++asked;
            },
            .terminate =
                [this]()
            {
                ++terminated;
            },
        }};
        const AppClose::Clock::time_point start{};
    };

    TEST_F(AppCloseTests, WithoutAFrontendTheWindowClosesWithoutAsking)
    {
        EXPECT_TRUE(appClose.closeRequested(start));
        EXPECT_EQ(asked, 0);
    }

    TEST_F(AppCloseTests, AnAttachedFrontendIsAskedAndTheWindowStays)
    {
        appClose.attach();
        EXPECT_FALSE(appClose.closeRequested(start));
        EXPECT_EQ(asked, 1);
        EXPECT_EQ(terminated, 0);
    }

    TEST_F(AppCloseTests, TheFrontendsCloseEndsTheApp)
    {
        appClose.attach();
        EXPECT_FALSE(appClose.closeRequested(start));
        appClose.asking();
        appClose.close();
        EXPECT_EQ(terminated, 1);
    }

    TEST_F(AppCloseTests, AnsweredRequestsKeepAskingHoweverLongTheQuestionTakes)
    {
        appClose.attach();
        EXPECT_FALSE(appClose.closeRequested(start));
        appClose.asking();
        const auto later = start + AppClose::unansweredLimit * 10;
        EXPECT_FALSE(appClose.closeRequested(later));
        appClose.asking();
        EXPECT_FALSE(appClose.closeRequested(later + AppClose::unansweredLimit));
        EXPECT_EQ(asked, 3);
    }

    TEST_F(AppCloseTests, AnUnansweredRequestClosesTheWindowAtTheNextRequestAfterTheLimit)
    {
        appClose.attach();
        EXPECT_FALSE(appClose.closeRequested(start));
        EXPECT_FALSE(appClose.closeRequested(start + AppClose::unansweredLimit - std::chrono::milliseconds{1}));
        EXPECT_TRUE(appClose.closeRequested(start + AppClose::unansweredLimit));
        EXPECT_EQ(asked, 2);
        EXPECT_EQ(terminated, 0);
    }

    TEST_F(AppCloseTests, TheLimitCountsFromTheOldestUnansweredRequest)
    {
        appClose.attach();
        EXPECT_FALSE(appClose.closeRequested(start));
        EXPECT_FALSE(appClose.closeRequested(start + std::chrono::seconds{2}));
        EXPECT_TRUE(appClose.closeRequested(start + AppClose::unansweredLimit));
    }

    TEST_F(AppCloseTests, AReloadedFrontendForgetsTheRequestOfTheEarlierOne)
    {
        appClose.attach();
        EXPECT_FALSE(appClose.closeRequested(start));
        appClose.attach();
        EXPECT_FALSE(appClose.closeRequested(start + AppClose::unansweredLimit));
        EXPECT_EQ(asked, 2);
    }

    TEST_F(AppCloseTests, TheFrontendsCloseEndsTheAppWithoutARequest)
    {
        appClose.attach();
        appClose.close();
        EXPECT_EQ(terminated, 1);
        EXPECT_EQ(asked, 0);
    }

    TEST_F(AppCloseTests, AskingBeforeAttachingLeavesTheWindowClosingWithoutAsking)
    {
        appClose.asking();
        EXPECT_TRUE(appClose.closeRequested(start));
        EXPECT_EQ(asked, 0);
    }

    TEST_F(AppCloseTests, AfterTheLimitEveryRequestClosesUntilTheFrontendAnswers)
    {
        appClose.attach();
        EXPECT_FALSE(appClose.closeRequested(start));
        EXPECT_TRUE(appClose.closeRequested(start + AppClose::unansweredLimit));
        EXPECT_TRUE(appClose.closeRequested(start + AppClose::unansweredLimit * 2));
        appClose.asking();
        EXPECT_FALSE(appClose.closeRequested(start + AppClose::unansweredLimit * 3));
        EXPECT_EQ(asked, 2);
    }
}
