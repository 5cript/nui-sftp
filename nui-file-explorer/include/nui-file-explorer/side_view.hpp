#pragma once

#include <filesystem>
#include <vector>

namespace NuiFileExplorer
{
    /**
     * @brief What the user selected on a side and which of its items are on the screen.
     */
    struct SideView
    {
        std::vector<std::filesystem::path> selectedPaths{};
        int page{0};
        /**
         * @brief One for each element that scrolls the items.
         */
        std::vector<double> scrollPositions{};
    };
}
