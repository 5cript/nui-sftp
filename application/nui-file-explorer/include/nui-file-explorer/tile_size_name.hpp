#pragma once

#include <nui-file-explorer/texts.hpp>
#include <nui-file-explorer/tile_size.hpp>

#include <fmt/format.h>

#include <cstddef>
#include <optional>
#include <string>

namespace NuiFileExplorer
{
    /**
     * @brief The name of @p size in @p texts, nothing for a value outside the enum.
     */
    inline std::optional<std::string> tileSizeName(Texts::ViewMenu const& texts, TileSize size)
    {
        const auto index = static_cast<std::size_t>(size);
        if (index >= texts.tileSizeNames.size())
            return std::nullopt;
        return texts.tileSizeNames[index];
    }

    /**
     * @brief The name of @p size with the default size marked, as lists, tooltips and screen readers show it. Nothing
     * for a value outside the enum.
     */
    inline std::optional<std::string> describedTileSizeName(Texts::ViewMenu const& texts, TileSize size)
    {
        return tileSizeName(texts, size).transform(
            [&texts, size](std::string name)
            {
                if (size != SharedData::defaultFileGridTileSize)
                    return name;
                return fmt::format("{} ({})", name, texts.defaultTileSize);
            }
        );
    }
}
