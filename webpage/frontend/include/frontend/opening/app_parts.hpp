#pragma once

#include <frontend/opening/file_entry.hpp>

#include <nui/frontend/element_renderer.hpp>

#include <string>
#include <vector>

/**
 * @brief Parts of the window of the app that several excerpts have.
 *
 * They have the elements and the class names of the app, so that its own style sheets draw them, see
 * styles/app_parts.css. They only show something: none of them is a control.
 */
namespace NuiSftpPage::Opening::AppParts
{
    /**
     * @brief The icons the app draws itself, frontend/components/svg.
     */
    enum class LineIcon
    {
        Upload,
        Download,
        Arrow,
        Cancel,
        Delete,
        Pause,
        Play,
        Gauge,
    };

    Nui::ElementRenderer lineIcon(LineIcon which);

    /**
     * @brief The tabs above a panel. The first one is in front.
     */
    Nui::ElementRenderer tabBar(std::vector<std::string> titles);

    /**
     * @brief A button with an icon.
     */
    Nui::ElementRenderer iconButton(Nui::ElementRenderer icon);

    /**
     * @brief A button with a text that opens a menu.
     */
    Nui::ElementRenderer menuButton(std::string const& label);

    /**
     * @brief The side of a file explorer and the directory it shows.
     *
     * @param path The content of the field, which may change.
     */
    Nui::ElementRenderer pathBar(Side side, Nui::ElementRenderer path);

    /**
     * @brief A text with the icon of the side before it and an arrow behind it.
     */
    std::vector<Nui::ElementRenderer> originLabel(Side side);

    /**
     * @brief The strip above a terminal.
     */
    Nui::ElementRenderer terminalToolbar();
}
