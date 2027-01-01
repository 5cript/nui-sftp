#pragma once

#include <nui/frontend/element_renderer.hpp>

#include <vector>

namespace NuiSftpPage::Illustrations
{
    enum class Side
    {
        Local,
        Remote,
    };

    /**
     * @brief The icons of the app's file explorer.
     */
    enum class FileKind
    {
        Folder,
        File,
    };

    /**
     * @brief A tile of the app's file explorer.
     *
     * @param kind Decides the icon.
     * @param name The text below the icon.
     */
    Nui::ElementRenderer fileTile(FileKind kind, Nui::ElementRenderer name);

    /**
     * @brief A piece of the app's file explorer with the name of its side above the tiles.
     *
     * @param side The side the tiles are on.
     * @param tiles One or more tiles.
     */
    Nui::ElementRenderer explorerPatch(Side side, std::vector<Nui::ElementRenderer> tiles);
}
