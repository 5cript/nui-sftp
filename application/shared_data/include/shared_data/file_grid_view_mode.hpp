#pragma once

#include <utility/describe.hpp>

namespace SharedData
{
    /**
     * @brief How a side of the file grid shows its items.
     */
    enum class FileGridViewMode
    {
        Icons,
        Table,
        /**
         * @brief Icon on the left, name, size and modification time beside it.
         */
        Tiles
    };
    BOOST_DESCRIBE_ENUM(FileGridViewMode, Icons, Table, Tiles);

    /**
     * @brief The view mode when the user has not picked one.
     */
    constexpr FileGridViewMode defaultFileGridViewMode = FileGridViewMode::Icons;
}
