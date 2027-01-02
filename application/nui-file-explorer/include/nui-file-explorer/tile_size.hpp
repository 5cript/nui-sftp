#pragma once

#include <shared_data/file_grid_tile_size.hpp>
#include <utility/describe.hpp>

#include <array>
#include <cstddef>
#include <optional>

namespace NuiFileExplorer
{
    using TileSize = SharedData::FileGridTileSize;

    /**
     * @brief Pixel sizes of one tile in the icon view.
     */
    struct TileMetrics
    {
        /**
         * @brief Width and height of the icon.
         */
        unsigned int iconSize;
        /**
         * @brief Width of the tile, which is the width of a grid column.
         */
        unsigned int tileWidth;
        /**
         * @brief Space above the icon and below the name.
         */
        unsigned int verticalPadding;
        /**
         * @brief Font size of the name, one per tile size.
         */
        unsigned int fontSize;
        unsigned int borderRadius;
        /**
         * @brief Space between the name and the left and right edge of the tile.
         */
        unsigned int labelInset;
    };

    constexpr std::size_t tileSizeCount = boost::mp11::mp_size<boost::describe::describe_enumerators<TileSize>>::value;

    /**
     * @brief The metrics of each tile size, indexed by its enum value. Medium is the size of the tiles before they
     * could be changed. Built with std::to_array, so a missing or extra entry does not compile.
     */
    constexpr std::array<TileMetrics, tileSizeCount> tileMetricsTable = std::to_array<TileMetrics>({
        {.iconSize = 24u, .tileWidth = 64u, .verticalPadding = 6u, .fontSize = 9u, .borderRadius = 6u, .labelInset = 2u},
        {.iconSize = 32u, .tileWidth = 76u, .verticalPadding = 8u, .fontSize = 10u, .borderRadius = 7u, .labelInset = 2u},
        {.iconSize = 40u, .tileWidth = 84u, .verticalPadding = 8u, .fontSize = 11u, .borderRadius = 8u, .labelInset = 2u},
        {.iconSize = 48u, .tileWidth = 96u, .verticalPadding = 10u, .fontSize = 12u, .borderRadius = 9u, .labelInset = 2u},
        {.iconSize = 64u, .tileWidth = 112u, .verticalPadding = 12u, .fontSize = 13u, .borderRadius = 10u, .labelInset = 0u},
        {.iconSize = 80u, .tileWidth = 132u, .verticalPadding = 12u, .fontSize = 14u, .borderRadius = 10u, .labelInset = 0u},
        {.iconSize = 96u, .tileWidth = 152u, .verticalPadding = 14u, .fontSize = 15u, .borderRadius = 10u, .labelInset = 0u},
    });
    static_assert(static_cast<std::size_t>(TileSize::Tiny) == 0u);
    static_assert(static_cast<std::size_t>(TileSize::Medium) == 4u);
    static_assert(static_cast<std::size_t>(TileSize::Huge) == tileSizeCount - 1u);

    /**
     * @brief The metrics of @p size, nothing for a value outside the enum.
     */
    constexpr std::optional<TileMetrics> tileMetrics(TileSize size)
    {
        const auto index = static_cast<std::size_t>(size);
        if (index >= tileMetricsTable.size())
            return std::nullopt;
        return tileMetricsTable[index];
    }

    /**
     * @brief Pixel sizes of one tile in the tiles view, where the name, size and modification time sit beside the
     * icon.
     */
    struct TilesViewMetrics
    {
        unsigned int iconSize;
        /**
         * @brief Width of the tile, which is the width of a grid column.
         */
        unsigned int tileWidth;
        /**
         * @brief Space around the icon and the text, and between them.
         */
        unsigned int padding;
        /**
         * @brief Font size of the name. Size and modification time are one pixel smaller.
         */
        unsigned int fontSize;
        unsigned int borderRadius;
    };

    /**
     * @brief The tiles view metrics of @p size, derived from its icon view metrics: three quarters of the icon, and
     * room for about seventeen characters of the name beside it. Nothing for a value outside the enum.
     */
    constexpr std::optional<TilesViewMetrics> tilesViewMetrics(TileSize size)
    {
        return tileMetrics(size).transform(
            [](TileMetrics const& metrics)
            {
                const auto iconSize = metrics.iconSize * 3u / 4u;
                return TilesViewMetrics{
                    .iconSize = iconSize,
                    .tileWidth = iconSize + 17u * metrics.fontSize,
                    .padding = metrics.verticalPadding / 2u,
                    .fontSize = metrics.fontSize,
                    .borderRadius = metrics.borderRadius,
                };
            }
        );
    }

    /**
     * @brief The next smaller size, nothing at the smallest.
     */
    constexpr std::optional<TileSize> smallerTileSize(TileSize size)
    {
        const auto index = static_cast<std::size_t>(size);
        if (index == 0u || index >= tileSizeCount)
            return std::nullopt;
        return static_cast<TileSize>(index - 1u);
    }

    /**
     * @brief The next larger size, nothing at the largest.
     */
    constexpr std::optional<TileSize> largerTileSize(TileSize size)
    {
        const auto index = static_cast<std::size_t>(size);
        if (index + 1u >= tileSizeCount)
            return std::nullopt;
        return static_cast<TileSize>(index + 1u);
    }
}
