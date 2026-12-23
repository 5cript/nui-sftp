#pragma once

#include <nui-file-explorer/drop_handler.hpp>
#include <nui-file-explorer/side_drag_type.hpp>

#include <gtest/gtest.h>

#include <optional>

namespace NuiFileExplorer::Test
{
    TEST(DropHandlerTests, ASideHandlesItsOwnItems)
    {
        const auto side = SideIdentity{.id = SideId{"a"}, .kind = {.name = "red"}};
        EXPECT_EQ(dropHandlerOf(side, side), DropHandler::TargetSide);
    }

    TEST(DropHandlerTests, TheTargetHandlesItemsOfAnotherSideOfItsKind)
    {
        const auto source = SideIdentity{.id = SideId{"a"}, .kind = {.name = "red"}};
        const auto target = SideIdentity{.id = SideId{"b"}, .kind = {.name = "red"}};
        EXPECT_EQ(dropHandlerOf(source, target), DropHandler::TargetSide);
    }

    TEST(DropHandlerTests, TheSourceTransfersItsItemsToAnotherKind)
    {
        const auto red = SideIdentity{.id = SideId{"a"}, .kind = {.name = "red"}};
        const auto blue = SideIdentity{.id = SideId{"b"}, .kind = {.name = "blue"}};
        EXPECT_EQ(dropHandlerOf(red, blue), DropHandler::SourceSide);
        EXPECT_EQ(dropHandlerOf(blue, red), DropHandler::SourceSide);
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
}
