#pragma once

#include <nui-file-explorer/side_columns.hpp>

#include <gtest/gtest.h>

#include <fmt/format.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace NuiFileExplorer::Test
{
    class SideColumnsTests : public ::testing::Test
    {
      protected:
        struct FakeSide
        {
            SideIdentity itsIdentity;

            SideIdentity identity() const
            {
                return itsIdentity;
            }
        };
        using Columns = SideColumns<FakeSide>;

        inline static const SideKind red{.name = "red"};
        inline static const SideKind blue{.name = "blue"};

        std::shared_ptr<FakeSide> make(SideKind const& kind)
        {
            return std::make_shared<FakeSide>(
                SideIdentity{.id = SideId{fmt::format("{}{}", kind.name, ++made_)}, .kind = kind}
            );
        }

        Columns redOnly()
        {
            return Columns{make(red), nullptr, std::bind_front(&SideColumnsTests::make, this)};
        }

        Columns redAndBlue()
        {
            return Columns{make(red), make(blue), std::bind_front(&SideColumnsTests::make, this)};
        }

        /**
         * @brief The ids of the shown sides from left to right.
         */
        static std::string shown(Columns const& columns)
        {
            const auto idIn = [&columns](Column column)
            {
                auto const* const side = columns.shownIn(column);
                return side ? side->identity().id.value() : std::string{"-"};
            };
            return fmt::format("{} {}", idIn(Column::Left), idIn(Column::Right));
        }

        int made_{0};
    };

    TEST_F(SideColumnsTests, OneSideStartsAlone)
    {
        const auto columns = redOnly();
        EXPECT_FALSE(columns.hasTwoColumns());
        EXPECT_EQ(shown(columns), "red1 -");
    }

    TEST_F(SideColumnsTests, TwoSidesStartNextToEachOther)
    {
        const auto columns = redAndBlue();
        EXPECT_TRUE(columns.hasTwoColumns());
        EXPECT_EQ(shown(columns), "red1 blue2");
    }

    TEST_F(SideColumnsTests, TheSecondSideOfAKindIsMadeOnceAndKept)
    {
        auto columns = redOnly();
        columns.showBoth();
        EXPECT_EQ(shown(columns), "red1 red2");
        columns.showOnly(Column::Left);
        EXPECT_EQ(shown(columns), "red1 -");
        columns.showBoth();
        EXPECT_EQ(shown(columns), "red1 red2");
        EXPECT_EQ(columns.all().size(), 2u);
    }

    TEST_F(SideColumnsTests, TheRightColumnCanStayAlone)
    {
        auto columns = redOnly();
        columns.showBoth();
        columns.showOnly(Column::Right);
        EXPECT_EQ(shown(columns), "- red2");
        columns.showOnly(Column::Left);
        EXPECT_EQ(shown(columns), "- red2");
        columns.showBoth();
        EXPECT_EQ(shown(columns), "red1 red2");
    }

    TEST_F(SideColumnsTests, WithoutASecondSideThereIsNoSecondColumn)
    {
        auto columns = Columns{make(red), nullptr, {}};
        columns.showBoth();
        EXPECT_FALSE(columns.hasTwoColumns());
        EXPECT_EQ(shown(columns), "red1 -");
    }

    TEST_F(SideColumnsTests, SwappedSidesSwapBack)
    {
        auto columns = redAndBlue();
        columns.swap();
        EXPECT_EQ(shown(columns), "blue2 red1");
        columns.swap();
        EXPECT_EQ(shown(columns), "red1 blue2");
    }

    TEST_F(SideColumnsTests, ASwapKeepsTheShownSideShown)
    {
        auto columns = redAndBlue();
        columns.showOnly(Column::Left);
        columns.swap();
        EXPECT_EQ(shown(columns), "- red1");
    }

    TEST_F(SideColumnsTests, PickingTheKindOfTheOtherColumnShowsASecondSideOfIt)
    {
        auto columns = redAndBlue();
        columns.show(red, Column::Right);
        EXPECT_EQ(shown(columns), "red1 red3");
    }

    TEST_F(SideColumnsTests, PickingBackShowsTheSidesFromBefore)
    {
        auto columns = redAndBlue();
        columns.show(red, Column::Right);
        columns.show(blue, Column::Right);
        EXPECT_EQ(shown(columns), "red1 blue2");
        columns.show(red, Column::Right);
        EXPECT_EQ(shown(columns), "red1 red3");
        EXPECT_EQ(columns.all().size(), 3u);
    }

    TEST_F(SideColumnsTests, PickingTheShownKindChangesNothing)
    {
        auto columns = redAndBlue();
        columns.show(red, Column::Right);
        columns.show(blue, Column::Left);
        columns.show(red, Column::Right);
        EXPECT_EQ(shown(columns), "blue2 red3");
    }

    TEST_F(SideColumnsTests, ASingleColumnPicksTheHiddenSide)
    {
        auto columns = redAndBlue();
        columns.showOnly(Column::Left);
        columns.show(blue, Column::Left);
        EXPECT_EQ(shown(columns), "blue2 -");
        columns.showBoth();
        EXPECT_EQ(shown(columns), "blue2 red1");
    }

    TEST_F(SideColumnsTests, AHiddenColumnPicksNothing)
    {
        auto columns = redAndBlue();
        columns.showOnly(Column::Left);
        columns.show(red, Column::Right);
        columns.showBoth();
        EXPECT_EQ(shown(columns), "red1 blue2");
    }

    TEST_F(SideColumnsTests, ASideIsFoundByItsIdAlsoWhileItIsHidden)
    {
        auto columns = redAndBlue();
        columns.showOnly(Column::Left);
        EXPECT_EQ(columns.find(SideId{"red1"}), columns.shownIn(Column::Left));
        auto const* const hidden = columns.find(SideId{"blue2"});
        ASSERT_NE(hidden, nullptr);
        EXPECT_EQ(hidden, columns.firstOf(blue));
        EXPECT_EQ(columns.columnOf(*hidden), std::nullopt);
        EXPECT_EQ(columns.find(SideId{"red3"}), nullptr);
        EXPECT_EQ(columns.find(SideId{}), nullptr);
    }

    TEST_F(SideColumnsTests, OnlyShownSidesAreNextToEachOther)
    {
        auto columns = redAndBlue();
        auto& redSide = *columns.firstOf(red);
        auto& blueSide = *columns.firstOf(blue);
        EXPECT_EQ(columns.shownNextTo(redSide), &blueSide);
        EXPECT_EQ(columns.shownNextTo(blueSide), &redSide);
        columns.showOnly(Column::Right);
        EXPECT_EQ(columns.shownNextTo(blueSide), nullptr);
        EXPECT_EQ(columns.shownNextTo(redSide), nullptr);
    }
}
