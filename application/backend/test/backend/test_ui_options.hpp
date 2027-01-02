#pragma once

#include <persistence/state/ui_options.hpp>

#include <nlohmann/json.hpp>
#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

namespace Test
{
    TEST(UiOptionsTests, OutdatedDefaultIconPathsPointAtTheShippedIcons)
    {
        Persistence::UiOptions options{};
        options.fileGridExtensionIcons = {
            {".cpp", "icons/cpp.png"},
            {".py", "icons/Development/python.png"},
            {".js", "icons/masks/Development/noun-js-4921450.png"},
            {".log", "icons/masks/Development/noun-log-4921382.png"},
        };

        EXPECT_TRUE(Persistence::updateOutdatedExtensionIconPaths(options));
        EXPECT_EQ(options.fileGridExtensionIcons.at(".cpp"), "icons/file-types/cplusplus.svg");
        EXPECT_EQ(options.fileGridExtensionIcons.at(".py"), "icons/file-types/python.svg");
        EXPECT_EQ(options.fileGridExtensionIcons.at(".js"), "icons/file-types/javascript.svg");
        EXPECT_EQ(options.fileGridExtensionIcons.at(".log"), "icons/file.svg");
    }

    TEST(UiOptionsTests, OtherIconsOfTheRemovedBundleFallBackToTheGenericFileIcon)
    {
        Persistence::UiOptions options{};
        options.fileGridExtensionIcons = {
            {".md", "icons/masks/Office/noun-document.png"},
            {".blend", "icons/Applications/blender-logo.png"},
        };

        EXPECT_TRUE(Persistence::updateOutdatedExtensionIconPaths(options));
        EXPECT_EQ(options.fileGridExtensionIcons.at(".md"), "icons/file.svg");
        EXPECT_EQ(options.fileGridExtensionIcons.at(".blend"), "icons/Applications/blender-logo.png");
    }

    TEST(UiOptionsTests, CurrentAndCustomIconPathsAreKept)
    {
        Persistence::UiOptions options{};
        const auto defaults = options.fileGridExtensionIcons;
        options.fileGridExtensionIcons[".md"] = "icons/custom/markdown.svg";

        EXPECT_FALSE(Persistence::updateOutdatedExtensionIconPaths(options));
        EXPECT_EQ(options.fileGridExtensionIcons.at(".md"), "icons/custom/markdown.svg");
        options.fileGridExtensionIcons.erase(".md");
        EXPECT_EQ(options.fileGridExtensionIcons, defaults);
    }

    TEST(UiOptionsTests, AProfileWithoutATileSizeLoadsWithoutAMissingFieldWarning)
    {
        const auto json = nlohmann::json(Persistence::UiOptions{});
        ASSERT_FALSE(json.contains("fileGridTileSize"));

        const auto options = json.get<Persistence::UiOptions>();

        EXPECT_FALSE(options.fileGridTileSize.has_value());
        EXPECT_FALSE(std::ranges::contains(options.defaultedMissingMembers(), std::string{"fileGridTileSize"}));
    }

    TEST(UiOptionsTests, TheTileSizeIsWrittenAndReadByName)
    {
        Persistence::UiOptions options{};
        options.fileGridTileSize = SharedData::FileGridTileSize::Compact;

        const auto json = nlohmann::json(options);
        const auto readBack = json.get<Persistence::UiOptions>();

        EXPECT_EQ(json["fileGridTileSize"], "Compact");
        EXPECT_EQ(readBack.fileGridTileSize, SharedData::FileGridTileSize::Compact);
    }

    TEST(UiOptionsTests, AConfigBeforeTheOriginMenuShowsTheRemoteSideOnTheRightWithoutAWarning)
    {
        auto before = nlohmann::json(Persistence::UiOptions{});
        before.erase("fileGridRemoteOnLeft");

        auto options = before.get<Persistence::UiOptions>();

        EXPECT_FALSE(options.fileGridRemoteOnLeft);
        EXPECT_EQ(options.collectMissingMembers(options), std::vector<std::string>{});
    }

    TEST(UiOptionsTests, OtherMissingMembersAreStillReported)
    {
        auto before = nlohmann::json(Persistence::UiOptions{});
        before.erase("fileGridPathBarOnTop");

        auto options = before.get<Persistence::UiOptions>();

        EXPECT_EQ(options.collectMissingMembers(options), std::vector<std::string>{"fileGridPathBarOnTop"});
    }

    TEST(UiOptionsTests, TheRemoteSideOnTheLeftIsWrittenAndReadBack)
    {
        auto options = Persistence::UiOptions{};
        options.fileGridRemoteOnLeft = true;

        const auto written = nlohmann::json(options);
        auto read = written.get<Persistence::UiOptions>();

        EXPECT_EQ(written["fileGridRemoteOnLeft"], true);
        EXPECT_TRUE(read.fileGridRemoteOnLeft);
        EXPECT_EQ(read.collectMissingMembers(read), std::vector<std::string>{});
    }
}
