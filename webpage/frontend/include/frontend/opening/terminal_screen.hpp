#pragma once

#include <nui/event_system/observed_value.hpp>
#include <nui/frontend/element_renderer.hpp>

#include <string>
#include <vector>

namespace NuiSftpPage::Opening
{
    /**
     * @brief Where a command is typed.
     */
    struct Prompt
    {
        std::string account;
        std::string directory;
    };

    /**
     * @brief One line in a terminal: a command behind its prompt, or output, in which a name can have a colour.
     */
    struct TerminalLine
    {
        std::string text;
        bool isCommand = false;
        /**
         * @brief The name of a directory behind the text, in the colour of ls.
         */
        std::string directoryName = {};
    };

    /**
     * @brief The content of a terminal, the newest line is at the bottom of it. Without controls.
     *
     * @param lines All of it. Has to outlive the element, like typed.
     * @param typed What stands behind the last prompt, before the cursor.
     */
    Nui::ElementRenderer terminalScreen(
        Prompt const& prompt,
        Nui::Observed<std::vector<TerminalLine>>& lines,
        Nui::Observed<std::string>& typed
    );
}
