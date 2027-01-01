#pragma once

#include <frontend/app_demo/window_layout.hpp>

#include <gtest/gtest.h>

#include <string>

namespace NuiSftpPage::AppDemo::Test
{
    TEST(WindowLayoutTest, ALargePageShowsTheLayoutOfTheRealPictures)
    {
        const auto placed = placeWindow(2510.0, 1200.0);
        EXPECT_EQ(placed.layout.width, 1900.0);
        EXPECT_EQ(placed.scale, 1.0);
    }

    TEST(WindowLayoutTest, ASmallerPageGetsALayoutThatStaysReadable)
    {
        const auto placed = placeWindow(1390.0, 690.0);
        EXPECT_LT(placed.layout.width, 1900.0);
        EXPECT_GE(placed.scale, 0.85);
        EXPECT_LE(placed.layout.height * placed.scale, 690.0);
    }

    TEST(WindowLayoutTest, ALowPageStaysWithinItsWidth)
    {
        const auto placed = placeWindow(1230.0, 300.0);
        EXPECT_LE(placed.layout.width * placed.scale, 1230.0);
        EXPECT_GT(placed.layout.height * placed.scale, 300.0);
    }

    TEST(WindowLayoutTest, AColumnHasRoomForThreeTiles)
    {
        constexpr double placesAndThreeTiles = 180.0 + 3.0 * 116.0;
        for (const auto height : {300.0, 690.0, 1200.0})
        {
            const auto layout = placeWindow(1900.0, height).layout;
            EXPECT_GT(layout.width * layout.explorerShare / 2.0, placesAndThreeTiles);
        }
    }
}
