#pragma once

#include <nui-file-explorer/flavor.hpp>
#include <nui-file-explorer/texts.hpp>
#include <nui-file-explorer/tile_size.hpp>

#include <functional>
#include <optional>
#include <string>

namespace NuiFileExplorer
{
    /**
     * @brief A warning about the machine a side shows, for something it cannot do that users would expect.
     */
    struct OriginWarning
    {
        /**
         * @brief A few words, shown below the user and host on top of Places.
         */
        std::string label;
        /**
         * @brief What the warning means for the user, shown when hovering the warning.
         */
        std::string description;
    };

    /**
     * @brief Shown in place of the items of a side that has none to show until the user does something about it.
     */
    struct SideNotice
    {
        std::string text;
        /** @brief What the button below the text says. */
        std::string actionLabel;
        /** @brief Called when the user presses the button. May replace or remove the notice. */
        std::function<void()> onAction;
    };

    struct SideSettings
    {
        bool pathBarOnTop = false;
        bool showHiddenFiles = false;
        std::function<void(bool)> onShowHiddenFilesChanged;

        Flavor flavor = SharedData::defaultFileGridViewMode;
        /**
         * @brief Called when the user picks a view in the View menu.
         */
        std::function<void(Flavor)> onFlavorChanged;

        TileSize tileSize = SharedData::defaultFileGridTileSize;
        /**
         * @brief Called when the user picks a tile size in the View menu.
         */
        std::function<void(TileSize)> onTileSizeChanged;

        // Items per page in the pagination footer. The footer hides itself when the
        // directory (or filtered match set) fits within one page.
        int pageSize = 500;

        // Texts the side renders, English unless translations are passed.
        Texts texts{};
    };
}
