#pragma once

#include <nui-file-explorer/drop_handler.hpp>
#include <nui-file-explorer/side_drag_type.hpp>

#include <gtest/gtest.h>

#include <optional>

namespace NuiFileExplorer::Test
{
    TEST(DropHandlerTests, TheTargetHandlesItemsOfItsKind)
    {
        EXPECT_EQ(dropHandlerOf(SideKind{.name = "red"}, SideKind{.name = "red"}), DropHandler::TargetSide);
    }

    TEST(DropHandlerTests, TheSourceTransfersItsItemsToAnotherKind)
    {
        EXPECT_EQ(dropHandlerOf(SideKind{.name = "red"}, SideKind{.name = "blue"}), DropHandler::SourceSide);
        EXPECT_EQ(dropHandlerOf(SideKind{.name = "blue"}, SideKind{.name = "red"}), DropHandler::SourceSide);
    }

    TEST(SideDragTypeTests, TheSideOfADragIsFoundInItsTypes)
    {
        const auto id = SideId{"0b6e5a5c-6a53-4c7e-9a35-0c6f7d1f2a10"};
        EXPECT_EQ(sideOfDragTypes({"application/json", sideDragTypeOf(id)}), std::optional{id});
    }

    TEST(SideDragTypeTests, ADragFromElsewhereHasNoSide)
    {
        EXPECT_EQ(sideOfDragTypes({}), std::nullopt);
        EXPECT_EQ(sideOfDragTypes({"Files", "text/uri-list", "application/json"}), std::nullopt);
    }

    TEST(SideDragTypeTests, OnlyFilesFromElsewhereCountAsFiles)
    {
        EXPECT_TRUE(bringsFiles({"Files"}));
        EXPECT_TRUE(bringsFiles({"text/plain", "text/uri-list"}));
        EXPECT_FALSE(bringsFiles({"text/plain", "text/html"}));
        EXPECT_FALSE(bringsFiles({}));
    }
}
