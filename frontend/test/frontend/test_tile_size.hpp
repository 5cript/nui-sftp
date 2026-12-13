#pragma once

#include <nui-file-explorer/texts.hpp>
#include <nui-file-explorer/tile_size.hpp>
#include <nui-file-explorer/tile_size_name.hpp>

#include <gtest/gtest.h>

#include <cstddef>

namespace NuiFileExplorer::Test
{
    TEST(TileSizeTests, MediumKeepsTheTileOfEarlierVersions)
    {
        const auto medium = tileMetrics(TileSize::Medium);

        ASSERT_TRUE(medium.has_value());
        EXPECT_EQ(medium->iconSize, 64u);
        EXPECT_EQ(medium->tileWidth, 112u);
        EXPECT_EQ(medium->verticalPadding, 12u);
        EXPECT_EQ(medium->fontSize, 13u);
        EXPECT_EQ(medium->borderRadius, 10u);
        EXPECT_EQ(medium->labelInset, 0u);
        EXPECT_EQ(SharedData::defaultFileGridTileSize, TileSize::Medium);
    }

    TEST(TileSizeTests, MoreSizesBelowTheDefaultThanAbove)
    {
        const auto defaultIndex = static_cast<std::size_t>(SharedData::defaultFileGridTileSize);
        const auto smallerCount = defaultIndex;
        const auto largerCount = tileSizeCount - defaultIndex - 1u;

        EXPECT_GT(smallerCount, largerCount);
    }

    TEST(TileSizeTests, IconsTilesAndNamesGrowWithEverySize)
    {
        for (std::size_t index = 1u; index < tileSizeCount; ++index)
        {
            const auto smaller = tileMetrics(static_cast<TileSize>(index - 1u));
            const auto larger = tileMetrics(static_cast<TileSize>(index));
            ASSERT_TRUE(smaller.has_value());
            ASSERT_TRUE(larger.has_value());
            EXPECT_LT(smaller->iconSize, larger->iconSize) << "at index " << index;
            EXPECT_LT(smaller->tileWidth, larger->tileWidth) << "at index " << index;
            EXPECT_LT(smaller->fontSize, larger->fontSize) << "at index " << index;
        }
    }

    TEST(TileSizeTests, EveryTileHasRoomBesideItsIcon)
    {
        for (std::size_t index = 0u; index < tileSizeCount; ++index)
        {
            const auto metrics = tileMetrics(static_cast<TileSize>(index));
            ASSERT_TRUE(metrics.has_value());
            EXPECT_GE(metrics->tileWidth, metrics->iconSize + 2u * metrics->labelInset + 32u) << "at index " << index;
        }
    }

    TEST(TileSizeTests, StepsGoOneSizeAndStopAtTheEnds)
    {
        EXPECT_EQ(smallerTileSize(TileSize::Medium), TileSize::Compact);
        EXPECT_EQ(largerTileSize(TileSize::Medium), TileSize::Large);
        EXPECT_EQ(largerTileSize(TileSize::Tiny), TileSize::Smaller);
        EXPECT_EQ(smallerTileSize(TileSize::Huge), TileSize::Large);
        EXPECT_FALSE(smallerTileSize(TileSize::Tiny).has_value());
        EXPECT_FALSE(largerTileSize(TileSize::Huge).has_value());
    }

    TEST(TileSizeTests, ValuesOutsideTheEnumHaveNoMetricsAndNoSteps)
    {
        const auto outside = static_cast<TileSize>(tileSizeCount);

        EXPECT_FALSE(tileMetrics(outside).has_value());
        EXPECT_FALSE(smallerTileSize(outside).has_value());
        EXPECT_FALSE(largerTileSize(outside).has_value());
    }

    TEST(TileSizeTests, EverySizeHasADefaultName)
    {
        const Texts texts{};

        for (auto const& name : texts.viewMenu.tileSizeNames)
            EXPECT_FALSE(name.empty());
        EXPECT_EQ(texts.viewMenu.tileSizeNames[static_cast<std::size_t>(TileSize::Compact)], "Compact");
    }

    TEST(TileSizeTests, OnlyTheDefaultSizeIsMarkedInItsName)
    {
        const Texts texts{};

        EXPECT_EQ(describedTileSizeName(texts.viewMenu, TileSize::Medium), "Medium (default)");
        EXPECT_EQ(describedTileSizeName(texts.viewMenu, TileSize::Compact), "Compact");
        EXPECT_EQ(tileSizeName(texts.viewMenu, TileSize::Medium), "Medium");
    }

    TEST(TileSizeTests, TilesViewTilesGrowWithEverySize)
    {
        for (std::size_t index = 1u; index < tileSizeCount; ++index)
        {
            const auto smaller = tilesViewMetrics(static_cast<TileSize>(index - 1u));
            const auto larger = tilesViewMetrics(static_cast<TileSize>(index));
            ASSERT_TRUE(smaller.has_value());
            ASSERT_TRUE(larger.has_value());
            EXPECT_LT(smaller->iconSize, larger->iconSize) << "at index " << index;
            EXPECT_LT(smaller->tileWidth, larger->tileWidth) << "at index " << index;
            EXPECT_LT(smaller->fontSize, larger->fontSize) << "at index " << index;
        }
    }

    TEST(TileSizeTests, TilesViewHasRoomForTheModificationTimeBesideTheIcon)
    {
        for (std::size_t index = 0u; index < tileSizeCount; ++index)
        {
            const auto metrics = tilesViewMetrics(static_cast<TileSize>(index));
            ASSERT_TRUE(metrics.has_value());
            const auto textWidth = metrics->tileWidth - metrics->iconSize - 3u * metrics->padding;
            // "2026-12-13 14:22:05" is 19 characters, about 0.55 em each.
            EXPECT_GE(textWidth, 11u * metrics->fontSize) << "at index " << index;
        }
    }

    TEST(TileSizeTests, TilesViewMediumHasTheIconOfWindowsTiles)
    {
        const auto medium = tilesViewMetrics(TileSize::Medium);

        ASSERT_TRUE(medium.has_value());
        EXPECT_EQ(medium->iconSize, 48u);
        EXPECT_EQ(medium->fontSize, 13u);
    }

    TEST(TileSizeTests, ValuesOutsideTheEnumHaveNoTilesViewMetrics)
    {
        EXPECT_FALSE(tilesViewMetrics(static_cast<TileSize>(tileSizeCount)).has_value());
    }

    TEST(TileSizeTests, ValuesOutsideTheEnumHaveNoName)
    {
        const Texts texts{};
        const auto outside = static_cast<TileSize>(tileSizeCount);

        EXPECT_FALSE(tileSizeName(texts.viewMenu, outside).has_value());
        EXPECT_FALSE(describedTileSizeName(texts.viewMenu, outside).has_value());
    }
}
