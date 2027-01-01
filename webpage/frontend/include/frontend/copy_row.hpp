#pragma once

#include <nui/frontend/element_renderer.hpp>

#include <string>

namespace NuiSftpPage
{
    /**
     * @brief A command that is copied to the clipboard on a click.
     *
     * @param command The text to show and to copy.
     * @param source Where the command comes from, for example Flathub. May be empty.
     */
    Nui::ElementRenderer copyRow(std::string command, std::string source = {});
}
