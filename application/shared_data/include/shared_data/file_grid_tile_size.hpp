#pragma once

#include <utility/describe.hpp>

namespace SharedData
{
    /**
     * @brief Size of the tiles in the icon view of the file grid, smallest first.
     */
    enum class FileGridTileSize
    {
        Tiny,
        Smaller,
        Small,
        Compact,
        Medium,
        Large,
        Huge
    };
    BOOST_DESCRIBE_ENUM(FileGridTileSize, Tiny, Smaller, Small, Compact, Medium, Large, Huge);

    /**
     * @brief The tile size when the user has not picked one.
     */
    constexpr FileGridTileSize defaultFileGridTileSize = FileGridTileSize::Medium;
}
