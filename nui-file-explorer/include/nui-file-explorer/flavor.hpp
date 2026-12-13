#pragma once

#include <string>

namespace NuiFileExplorer
{
    enum class Flavor
    {
        Icons, // Customizable Size, size below certain size will flex wrap differently
        Table,
        /**
         * @brief Icon on the left, name, size and modification time beside it.
         */
        Tiles
    };

    std::string fileGridFlavorToString(Flavor value);
    Flavor fileGridFlavorFromString(std::string const& value);
}