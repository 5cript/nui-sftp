#pragma once

#include <nui-file-explorer/flavor.hpp>

#include <gtest/gtest.h>

namespace NuiFileExplorer::Test
{
    TEST(FlavorTests, EveryFlavorKeepsItsNameThroughTheSessionLayout)
    {
        for (const auto flavor : {Flavor::Icons, Flavor::Table, Flavor::Tiles})
            EXPECT_EQ(fileGridFlavorFromString(fileGridFlavorToString(flavor)), flavor);
    }

    TEST(FlavorTests, SavedNamesOfEarlierVersionsStayTheSame)
    {
        EXPECT_EQ(fileGridFlavorToString(Flavor::Icons), "icons");
        EXPECT_EQ(fileGridFlavorToString(Flavor::Table), "table");
        EXPECT_EQ(fileGridFlavorToString(Flavor::Tiles), "tiles");
    }

    TEST(FlavorTests, UnknownNamesShowIcons)
    {
        EXPECT_EQ(fileGridFlavorFromString("details"), Flavor::Icons);
        EXPECT_EQ(fileGridFlavorFromString(""), Flavor::Icons);
    }
}
