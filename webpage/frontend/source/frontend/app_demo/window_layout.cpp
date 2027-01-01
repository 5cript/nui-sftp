#include <frontend/app_demo/window_layout.hpp>

#include <algorithm>
#include <array>

namespace NuiSftpPage::AppDemo
{
    namespace
    {
        // The first one is the size of the pictures of the real app.
        constexpr std::array layouts{
            WindowLayout{.name = "large", .width = 1900.0, .height = 1000.0, .explorerShare = 0.6},
            WindowLayout{.name = "medium", .width = 1580.0, .height = 780.0, .explorerShare = 0.692},
            WindowLayout{.name = "low", .width = 1580.0, .height = 660.0, .explorerShare = 0.692},
        };

        /** @brief The text of the app has 14 pixels, 12 are left of them. */
        constexpr double comfortableScale = 0.85;
        constexpr double smallestScale = 0.79;
        constexpr double largestScale = 1.0;
    }

    PlacedWindow placeWindow(double width, double height)
    {
        for (auto const& layout : layouts)
        {
            const auto scale = std::min({width / layout.width, height / layout.height, largestScale});
            if (scale >= comfortableScale)
                return {.layout = layout, .scale = scale};
        }
        auto const& lowest = layouts.back();
        const auto fitting = std::min(height / lowest.height, largestScale);
        return {.layout = lowest, .scale = std::min(width / lowest.width, std::max(fitting, smallestScale))};
    }
}
