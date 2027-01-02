#include <frontend/file_explorer/file_explorer_texts.hpp>
#include <utility/language.hpp>

#include <fmt/format.h>

#include <array>
#include <string>

NuiFileExplorer::Texts::ViewMenu fileExplorerViewMenuTexts()
{
    return {
        .style = language->get("fileExplorer", "viewMenu", "style"),
        .icons = language->get("fileExplorer", "viewMenu", "icons"),
        .tiles = language->get("fileExplorer", "viewMenu", "tiles"),
        .table = language->get("fileExplorer", "viewMenu", "table"),
        .tileSize = language->get("fileExplorer", "viewMenu", "tileSize"),
        .smallerTiles = language->get("fileExplorer", "viewMenu", "smallerTiles"),
        .largerTiles = language->get("fileExplorer", "viewMenu", "largerTiles"),
        .defaultTileSize = language->get("fileExplorer", "viewMenu", "defaultTileSize"),
        .tileSizeNames = std::to_array<std::string>({
            language->get("fileExplorer", "viewMenu", "tileSizeNames", "tiny"),
            language->get("fileExplorer", "viewMenu", "tileSizeNames", "smaller"),
            language->get("fileExplorer", "viewMenu", "tileSizeNames", "small"),
            language->get("fileExplorer", "viewMenu", "tileSizeNames", "compact"),
            language->get("fileExplorer", "viewMenu", "tileSizeNames", "medium"),
            language->get("fileExplorer", "viewMenu", "tileSizeNames", "large"),
            language->get("fileExplorer", "viewMenu", "tileSizeNames", "huge"),
        }),
    };
}

std::optional<std::string> fileGridViewModeName(SharedData::FileGridViewMode mode)
{
    switch (mode)
    {
        case SharedData::FileGridViewMode::Icons:
            return language->get("fileExplorer", "viewMenu", "icons");
        case SharedData::FileGridViewMode::Table:
            return language->get("fileExplorer", "viewMenu", "table");
        case SharedData::FileGridViewMode::Tiles:
            return language->get("fileExplorer", "viewMenu", "tiles");
    }
    return std::nullopt;
}

NuiFileExplorer::Texts fileExplorerTexts()
{
    return {
        .toolbar =
            {
                .newMenu = language->get("fileExplorer", "toolbar", "newMenu"),
                .sortMenu = language->get("fileExplorer", "toolbar", "sortMenu"),
                .viewMenu = language->get("fileExplorer", "toolbar", "viewMenu"),
                .searchPlaceholder = language->get("fileExplorer", "toolbar", "searchPlaceholder"),
                .onlyThisSide = language->get("fileExplorer", "toolbar", "onlyThisSide"),
                .twoSides = language->get("fileExplorer", "toolbar", "twoSides"),
            },
        .newMenu =
            {
                .file = language->get("fileExplorer", "newMenu", "file"),
                .folder = language->get("fileExplorer", "newMenu", "folder"),
            },
        .sortMenu =
            {
                .nameAscending = language->get("fileExplorer", "sortMenu", "nameAscending"),
                .nameDescending = language->get("fileExplorer", "sortMenu", "nameDescending"),
                .sizeAscending = language->get("fileExplorer", "sortMenu", "sizeAscending"),
                .sizeDescending = language->get("fileExplorer", "sortMenu", "sizeDescending"),
                .infoAscending = language->get("fileExplorer", "sortMenu", "infoAscending"),
                .infoDescending = language->get("fileExplorer", "sortMenu", "infoDescending"),
                .modificationTimeAscending = language->get("fileExplorer", "sortMenu", "modificationTimeAscending"),
                .modificationTimeDescending = language->get("fileExplorer", "sortMenu", "modificationTimeDescending"),
            },
        .viewMenu = fileExplorerViewMenuTexts(),
        .columns =
            {
                .name = language->get("fileExplorer", "columns", "name"),
                .size = language->get("fileExplorer", "columns", "size"),
                .info = language->get("fileExplorer", "columns", "info"),
                .lastModified = language->get("fileExplorer", "columns", "lastModified"),
            },
        .places =
            {
                .places = language->get("fileExplorer", "places", "places"),
                .favorites = language->get("fileExplorer", "places", "favorites"),
                .devices = language->get("fileExplorer", "places", "devices"),
                .drives = language->get("fileExplorer", "places", "drives"),
                .root = language->get("fileExplorer", "places", "root"),
            },
        .contextMenu =
            {
                .cut = language->get("fileExplorer", "contextMenu", "cut"),
                .copy = language->get("fileExplorer", "contextMenu", "copy"),
                .paste = language->get("fileExplorer", "contextMenu", "paste"),
                .copyToOtherSide = language->get("fileExplorer", "contextMenu", "copyToOtherSide"),
                .moveToOtherSide = language->get("fileExplorer", "contextMenu", "moveToOtherSide"),
                .sameDirectoryOnBothSides = language->get("fileExplorer", "contextMenu", "sameDirectoryOnBothSides"),
            },
        .origin = {
            .showOnThisSide = language->get("fileExplorer", "origin", "showOnThisSide"),
            .swapSides = language->get("fileExplorer", "origin", "swapSides"),
        },
    };
}

std::string sideOriginLabel(SideOrigin origin)
{
    return language->get("fileExplorer", "origin", origin == SideOrigin::Local ? "local" : "remote");
}

std::string fileExplorerErrorText(NuiFileExplorer::Error const& error)
{
    using enum NuiFileExplorer::ErrorCode;
    switch (error.code)
    {
        case DropOnSameSide:
            return language->get("fileExplorer", "errors", "dropOnSameSide");
        case DropDataUnreadable:
            return fmt::format(fmt::runtime(language->get("fileExplorer", "errors", "dropDataUnreadable")), error.detail);
        case DropTargetNameInvalid:
            return fmt::format(
                fmt::runtime(language->get("fileExplorer", "errors", "dropTargetNameInvalid")), error.detail
            );
    }
    return error.detail;
}
