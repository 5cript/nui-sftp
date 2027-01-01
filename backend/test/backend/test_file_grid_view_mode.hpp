#pragma once

#include <persistence/state/ui_options.hpp>

#include <nlohmann/json.hpp>
#include <gtest/gtest.h>


namespace Test
{
    TEST(FileGridViewModeTests, AProfileWithoutViewModesLoadsWithoutAMissingFieldWarning)
    {
        const auto json = nlohmann::json(Persistence::UiOptions{});
        ASSERT_FALSE(json.contains("fileGridLeftSideViewMode"));
        ASSERT_FALSE(json.contains("fileGridRightSideViewMode"));
        ASSERT_FALSE(json.contains("fileGridSecondLocalSideViewMode"));
        ASSERT_FALSE(json.contains("showHiddenFilesOnSecondLocalSide"));
        ASSERT_FALSE(json.contains("fileGridSecondRemoteSideViewMode"));
        ASSERT_FALSE(json.contains("showHiddenFilesOnSecondRemoteSide"));

        const auto options = json.get<Persistence::UiOptions>();

        EXPECT_FALSE(options.fileGridLeftSideViewMode.has_value());
        EXPECT_FALSE(options.fileGridRightSideViewMode.has_value());
        EXPECT_FALSE(options.fileGridSecondLocalSideViewMode.has_value());
        EXPECT_FALSE(options.showHiddenFilesOnSecondLocalSide.has_value());
        EXPECT_FALSE(options.fileGridSecondRemoteSideViewMode.has_value());
        EXPECT_FALSE(options.showHiddenFilesOnSecondRemoteSide.has_value());
        EXPECT_TRUE(options.defaultedMissingMembers().empty());
    }

    TEST(FileGridViewModeTests, TheViewModesOfBothSidesAreWrittenAndReadByName)
    {
        Persistence::UiOptions options{};
        options.fileGridLeftSideViewMode = SharedData::FileGridViewMode::Tiles;
        options.fileGridRightSideViewMode = SharedData::FileGridViewMode::Table;

        const auto json = nlohmann::json(options);
        const auto readBack = json.get<Persistence::UiOptions>();

        EXPECT_EQ(json["fileGridLeftSideViewMode"], "Tiles");
        EXPECT_EQ(json["fileGridRightSideViewMode"], "Table");
        EXPECT_EQ(readBack.fileGridLeftSideViewMode, SharedData::FileGridViewMode::Tiles);
        EXPECT_EQ(readBack.fileGridRightSideViewMode, SharedData::FileGridViewMode::Table);
    }

    TEST(FileGridViewModeTests, TheSettingsOfTheSecondLocalSideAreWrittenAndRead)
    {
        Persistence::UiOptions options{};
        options.fileGridSecondLocalSideViewMode = SharedData::FileGridViewMode::Table;
        options.showHiddenFilesOnSecondLocalSide = false;

        const auto json = nlohmann::json(options);
        const auto readBack = json.get<Persistence::UiOptions>();

        EXPECT_EQ(json["fileGridSecondLocalSideViewMode"], "Table");
        EXPECT_EQ(readBack.fileGridSecondLocalSideViewMode, SharedData::FileGridViewMode::Table);
        EXPECT_EQ(readBack.showHiddenFilesOnSecondLocalSide, false);
        EXPECT_FALSE(readBack.fileGridSecondRemoteSideViewMode.has_value());
    }

    TEST(FileGridViewModeTests, TheSettingsOfTheSecondRemoteSideAreWrittenAndRead)
    {
        Persistence::UiOptions options{};
        options.fileGridSecondRemoteSideViewMode = SharedData::FileGridViewMode::Tiles;
        options.showHiddenFilesOnSecondRemoteSide = true;

        const auto json = nlohmann::json(options);
        const auto readBack = json.get<Persistence::UiOptions>();

        EXPECT_EQ(json["fileGridSecondRemoteSideViewMode"], "Tiles");
        EXPECT_EQ(readBack.fileGridSecondRemoteSideViewMode, SharedData::FileGridViewMode::Tiles);
        EXPECT_EQ(readBack.showHiddenFilesOnSecondRemoteSide, true);
        EXPECT_FALSE(readBack.showHiddenFilesOnSecondLocalSide.has_value());
    }
}
