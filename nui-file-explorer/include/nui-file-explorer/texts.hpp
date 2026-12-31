#pragma once

#include <nui-file-explorer/tile_size.hpp>

#include <array>
#include <string>

namespace NuiFileExplorer
{
    /**
     * @brief Every text the file explorer renders itself. The defaults are English; pass translations through
     * SideSettings::texts or FileGrid::texts to localize.
     */
    struct Texts
    {
        struct Toolbar
        {
            std::string newMenu{"New"};
            std::string sortMenu{"Sort"};
            std::string viewMenu{"View"};
            std::string searchPlaceholder{"Search"};
            /**
             * @brief Hides the other column.
             */
            std::string onlyThisSide{"Only This Side"};
            /**
             * @brief Shows the other column again.
             */
            std::string twoSides{"Two Sides"};
        };

        struct NewMenu
        {
            std::string file{"File"};
            std::string folder{"Folder"};
        };

        struct SortMenu
        {
            std::string nameAscending{"Name Ascending"};
            std::string nameDescending{"Name Descending"};
            std::string sizeAscending{"Size Ascending"};
            std::string sizeDescending{"Size Descending"};
            std::string infoAscending{"Info Ascending"};
            std::string infoDescending{"Info Descending"};
            std::string modificationTimeAscending{"Modification Time Ascending"};
            std::string modificationTimeDescending{"Modification Time Descending"};
        };

        struct ViewMenu
        {
            /**
             * @brief Section header above the icon, tiles and table views.
             */
            std::string style{"Style"};
            std::string icons{"Icons"};
            std::string tiles{"Tiles"};
            std::string table{"Table"};
            /**
             * @brief Caption of the tile size row, followed by the name of the current size.
             */
            std::string tileSize{"Tile size"};
            std::string smallerTiles{"Smaller tiles"};
            std::string largerTiles{"Larger tiles"};
            /**
             * @brief Added in brackets to the name of the default size.
             */
            std::string defaultTileSize{"default"};
            /**
             * @brief Indexed by TileSize. Built with std::to_array, so a missing or extra name does not compile.
             */
            std::array<std::string, tileSizeCount> tileSizeNames = std::to_array<std::string>({
                "Tiny",
                "Smaller",
                "Small",
                "Compact",
                "Medium",
                "Large",
                "Huge",
            });
        };

        struct Columns
        {
            std::string name{"Name"};
            std::string size{"Size"};
            std::string info{"Info"};
            std::string lastModified{"Last Modified"};
        };

        struct Places
        {
            std::string places{"Places"};
            std::string favorites{"Favorites"};
            std::string devices{"Devices"};
            std::string drives{"Drives"};
            std::string root{"Root"};
        };

        struct ContextMenu
        {
            std::string cut{"Cut"};
            std::string copy{"Copy"};
            std::string paste{"Paste"};
            std::string copyToOtherSide{"Copy to Other Side"};
            std::string moveToOtherSide{"Move to Other Side"};
            std::string sameDirectoryOnBothSides{"Both sides show the same directory."};
        };

        struct Origin
        {
            std::string showOnThisSide{"Show on this side"};
            std::string swapSides{"Swap Sides"};
        };

        Toolbar toolbar{};
        NewMenu newMenu{};
        SortMenu sortMenu{};
        ViewMenu viewMenu{};
        Columns columns{};
        Places places{};
        ContextMenu contextMenu{};
        Origin origin{};
    };
}
