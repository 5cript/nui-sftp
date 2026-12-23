#pragma once

#include <nui-file-explorer/drop_handler.hpp>
#include <nui-file-explorer/side_drag_type.hpp>

#include <fmt/format.h>
#include <gtest/gtest.h>

#include <optional>

namespace NuiFileExplorer::Test
{
    namespace DropHandlerTestDetail
    {
        inline SideIdentity sideOf(SideOrigin origin)
        {
            static int count = 0;
            return {.id = SideId{fmt::format("side-{}", ++count)}, .origin = origin};
        }
    }

    TEST(DropHandlerTests, TheSameSideHandlesItsOwnItems)
    {
        using namespace DropHandlerTestDetail;
        for (const auto origin : {SideOrigin::Local, SideOrigin::Remote})
        {
            const auto side = sideOf(origin);
            EXPECT_EQ(dropHandlerOf(side.id, side, sideOf(SideOrigin::Local)), DropHandler::TargetSide);
            EXPECT_EQ(dropHandlerOf(side.id, side, sideOf(SideOrigin::Remote)), DropHandler::TargetSide);
            EXPECT_EQ(dropHandlerOf(side.id, side, std::nullopt), DropHandler::TargetSide);
        }
    }

    TEST(DropHandlerTests, TheTargetHandlesItemsOfAnotherSideOfItsKind)
    {
        using namespace DropHandlerTestDetail;
        for (const auto origin : {SideOrigin::Local, SideOrigin::Remote})
        {
            const auto source = sideOf(origin);
            EXPECT_EQ(dropHandlerOf(source.id, sideOf(origin), source), DropHandler::TargetSide);
        }
    }

    TEST(DropHandlerTests, TheSourceTransfersItsItemsToTheOtherKind)
    {
        using namespace DropHandlerTestDetail;
        const auto local = sideOf(SideOrigin::Local);
        const auto remote = sideOf(SideOrigin::Remote);
        EXPECT_EQ(dropHandlerOf(local.id, remote, local), DropHandler::SourceSide);
        EXPECT_EQ(dropHandlerOf(remote.id, local, remote), DropHandler::SourceSide);
    }

    TEST(DropHandlerTests, ALocalSideTakesItemsFromTheDesktopItself)
    {
        using namespace DropHandlerTestDetail;
        const auto local = sideOf(SideOrigin::Local);
        EXPECT_EQ(dropHandlerOf(std::nullopt, local, sideOf(SideOrigin::Remote)), DropHandler::TargetSide);
        EXPECT_EQ(dropHandlerOf(std::nullopt, local, sideOf(SideOrigin::Local)), DropHandler::TargetSide);
        EXPECT_EQ(dropHandlerOf(std::nullopt, local, std::nullopt), DropHandler::TargetSide);
    }

    TEST(DropHandlerTests, ItemsFromTheDesktopAreUploadedToARemoteSide)
    {
        using namespace DropHandlerTestDetail;
        const auto remote = sideOf(SideOrigin::Remote);
        EXPECT_EQ(dropHandlerOf(std::nullopt, remote, sideOf(SideOrigin::Local)), DropHandler::UploadToTarget);
        EXPECT_EQ(dropHandlerOf(std::nullopt, remote, sideOf(SideOrigin::Remote)), DropHandler::UploadToTarget);
        EXPECT_EQ(dropHandlerOf(std::nullopt, remote, std::nullopt), DropHandler::UploadToTarget);
    }

    TEST(DropHandlerTests, NobodyHandlesItemsOfAnotherFileExplorer)
    {
        using namespace DropHandlerTestDetail;
        const auto foreign = SideId{"foreign"};
        for (const auto origin : {SideOrigin::Local, SideOrigin::Remote})
        {
            EXPECT_EQ(dropHandlerOf(foreign, sideOf(origin), sideOf(SideOrigin::Local)), DropHandler::Nobody);
            EXPECT_EQ(dropHandlerOf(foreign, sideOf(origin), sideOf(SideOrigin::Remote)), DropHandler::Nobody);
            EXPECT_EQ(dropHandlerOf(foreign, sideOf(origin), std::nullopt), DropHandler::Nobody);
        }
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
