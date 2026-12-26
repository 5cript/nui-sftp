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

    TEST_F(SideColumnsTests, ASingleColumnHidesTheSideItShowedBefore)
    {
        for (const auto column : {Column::Left, Column::Right})
        {
            made_ = 0;
            auto columns = redAndBlue();
            columns.show(red, Column::Right);
            columns.showOnly(column);
            auto* const before = columns.shownIn(column);

            columns.show(blue, column);

            EXPECT_EQ(columns.partnerOf(*columns.shownIn(column)), before);
            columns.showBoth();
            EXPECT_EQ(shown(columns), column == Column::Left ? "blue2 red1" : "red3 blue2");
        }
    }

    TEST_F(SideColumnsTests, ASingleColumnPicksTheHiddenSideBeforeTheFirstOfItsKind)
    {
        auto columns = redAndBlue();
        columns.show(red, Column::Right);
        columns.show(blue, Column::Left);
        columns.showOnly(Column::Left);

        columns.show(red, Column::Left);

        EXPECT_EQ(shown(columns), "red3 -");
        columns.showBoth();
        EXPECT_EQ(shown(columns), "red3 blue2");
    }

    TEST_F(SideColumnsTests, PickingBackInASingleColumnShowsTheSideFromBefore)
    {
        auto columns = redAndBlue();
        columns.show(red, Column::Right);
        columns.showOnly(Column::Right);

        columns.show(blue, Column::Right);
        columns.show(red, Column::Right);

        EXPECT_EQ(shown(columns), "- red3");
        columns.showBoth();
        EXPECT_EQ(shown(columns), "blue2 red3");
    }

    TEST_F(SideColumnsTests, PickingTheShownKindInASingleColumnChangesNothing)
    {
        auto columns = redAndBlue();
        columns.show(red, Column::Right);
        columns.showOnly(Column::Left);

        columns.show(red, Column::Left);

        columns.showBoth();
        EXPECT_EQ(shown(columns), "red1 red3");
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

    TEST_F(SideColumnsTests, ItemsGoToTheSideInTheOtherColumn)
    {
        auto columns = redAndBlue();
        auto* const red1 = columns.shownIn(Column::Left);
        auto* const blue2 = columns.shownIn(Column::Right);
        EXPECT_EQ(columns.partnerOf(*red1), blue2);

        columns.show(red, Column::Right);
        EXPECT_EQ(columns.partnerOf(*red1), columns.shownIn(Column::Right));
        EXPECT_EQ(columns.partnerOf(*blue2), nullptr);
    }

    TEST_F(SideColumnsTests, ItemsOfASingleColumnGoToAHiddenSideOfAnotherKind)
    {
        auto columns = redAndBlue();
        auto* const blue2 = columns.shownIn(Column::Right);
        columns.showOnly(Column::Left);
        EXPECT_EQ(columns.partnerOf(*columns.shownIn(Column::Left)), blue2);

        columns.showBoth();
        columns.show(red, Column::Right);
        auto* const red3 = columns.shownIn(Column::Right);
        columns.showOnly(Column::Left);
        EXPECT_EQ(columns.partnerOf(*columns.shownIn(Column::Left)), blue2);

        // The side in the hidden column comes before the first one of its kind.
        columns.showBoth();
        columns.show(blue, Column::Left);
        columns.showOnly(Column::Left);
        EXPECT_EQ(columns.partnerOf(*blue2), red3);
    }

    TEST_F(SideColumnsTests, ItemsOfTheOnlyKindGoNowhere)
    {
        auto columns = redOnly();
        columns.showBoth();
        columns.showOnly(Column::Left);
        EXPECT_EQ(columns.partnerOf(*columns.shownIn(Column::Left)), nullptr);
    }

    TEST_F(SideColumnsTests, ColumnsFollowTheOrderOfTheKinds)
    {
        auto columns = redAndBlue();
        EXPECT_EQ(columns.isFirstKindOnRight(), false);
        EXPECT_FALSE(columns.showFirstKindOnRight(false));

        EXPECT_TRUE(columns.showFirstKindOnRight(true));
        EXPECT_EQ(shown(columns), "blue2 red1");
        EXPECT_EQ(columns.isFirstKindOnRight(), true);
    }

    TEST_F(SideColumnsTests, TwoSidesOfOneKindHaveNoOrderToFollow)
    {
        auto columns = redAndBlue();
        columns.show(red, Column::Right);
        EXPECT_EQ(columns.isFirstKindOnRight(), std::nullopt);
        EXPECT_FALSE(columns.showFirstKindOnRight(true));
        EXPECT_FALSE(columns.showFirstKindOnRight(false));
        EXPECT_EQ(shown(columns), "red1 red3");
    }

    TEST_F(SideColumnsTests, RevealingAShownKindChangesNothing)
    {
        auto columns = redAndBlue();
        EXPECT_EQ(columns.reveal(blue), columns.shownIn(Column::Right));
        EXPECT_EQ(shown(columns), "red1 blue2");
    }

    TEST_F(SideColumnsTests, RevealingAddsAColumnToASingleOne)
    {
        auto columns = redAndBlue();
        columns.showOnly(Column::Left);
        EXPECT_EQ(columns.reveal(blue)->identity().id.value(), "blue2");
        EXPECT_EQ(shown(columns), "red1 blue2");

        // Also when the hidden column has another side.
        columns.show(red, Column::Right);
        columns.showOnly(Column::Right);
        columns.reveal(blue);
        EXPECT_EQ(shown(columns), "blue2 red3");
    }

    TEST_F(SideColumnsTests, RevealingChangesTheRightOfTwoColumns)
    {
        auto columns = redAndBlue();
        columns.show(red, Column::Right);
        columns.reveal(blue);
        EXPECT_EQ(shown(columns), "red1 blue2");
    }

    TEST_F(SideColumnsTests, AKindThatCannotBeMadeIsNotRevealed)
    {
        auto columns = Columns{make(red), nullptr, {}};
        EXPECT_EQ(columns.reveal(blue), nullptr);
        EXPECT_EQ(shown(columns), "red1 -");
    }

    TEST_F(SideColumnsTests, ALayoutRestoresTheShownSidesAndMakesTheMissingOnes)
    {
        auto columns = redAndBlue();
        columns.show(red, Column::Right);
        columns.show(blue, Column::Left);
        EXPECT_EQ(shown(columns), "blue2 red3");

        made_ = 0;
        auto restored = redAndBlue();
        EXPECT_TRUE(restored.restore(columns.layout()));

        EXPECT_EQ(shown(restored), "blue2 red3");
        EXPECT_EQ(restored.all().size(), 3u);
    }

    TEST_F(SideColumnsTests, ALayoutRestoresASingleColumnAndTheHiddenOne)
    {
        auto columns = redAndBlue();
        columns.show(red, Column::Right);
        columns.showOnly(Column::Right);
        EXPECT_EQ(shown(columns), "- red3");

        made_ = 0;
        auto restored = redAndBlue();
        EXPECT_TRUE(restored.restore(columns.layout()));

        EXPECT_EQ(shown(restored), "- red3");
        restored.showBoth();
        EXPECT_EQ(shown(restored), "red1 red3");
        restored.show(blue, Column::Left);
        EXPECT_EQ(shown(restored), "blue2 red3");
    }

    TEST_F(SideColumnsTests, ALayoutRestoresASideThatNoColumnHolds)
    {
        auto columns = redAndBlue();
        columns.show(red, Column::Right);
        columns.show(blue, Column::Right);
        EXPECT_EQ(shown(columns), "red1 blue2");

        auto restored = redAndBlue();
        EXPECT_TRUE(restored.restore(columns.layout()));

        EXPECT_EQ(restored.all().size(), 3u);
    }

    TEST_F(SideColumnsTests, ALayoutRestoresASideThatNeverHadASecondColumn)
    {
        const auto columns = redOnly();

        made_ = 0;
        auto restored = redOnly();
        EXPECT_TRUE(restored.restore(columns.layout()));

        EXPECT_EQ(shown(restored), "red1 -");
        restored.showBoth();
        EXPECT_EQ(shown(restored), "red1 red2");
    }

    TEST_F(SideColumnsTests, ALayoutThatDoesNotFitChangesNothing)
    {
        auto columns = redAndBlue();
        const auto before = shown(columns);

        EXPECT_FALSE(columns.restore(redOnly().layout()));
        EXPECT_FALSE(columns.restore({.sides = {blue, red}, .left = 0, .right = 1}));
        EXPECT_FALSE(columns.restore({.sides = {red, blue}, .left = 2, .right = 1}));
        EXPECT_FALSE(columns.restore({.sides = {red, blue}, .left = 0, .right = 2}));
        EXPECT_FALSE(columns.restore({.sides = {red, blue}, .left = 1, .right = 1}));
        EXPECT_FALSE(columns.restore({.sides = {red, blue}, .left = 0}));
        EXPECT_FALSE(columns.restore({.sides = {red, blue}, .left = 0, .only = Column::Right}));

        EXPECT_EQ(shown(columns), before);
        EXPECT_EQ(columns.all().size(), 2u);
    }

    TEST_F(SideColumnsTests, ALayoutWithASideThatCannotBeMadeChangesNoColumn)
    {
        auto columns = Columns{make(red), nullptr, {}};

        EXPECT_FALSE(columns.restore({.sides = {red, red}, .left = 0, .right = 1}));

        EXPECT_EQ(shown(columns), "red1 -");
    }
}
