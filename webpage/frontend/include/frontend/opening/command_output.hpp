#pragma once

#include <frontend/opening/terminal_screen.hpp>

#include <vector>

/**
 * @brief What commands answer that are in more than one excerpt.
 */
namespace NuiSftpPage::Opening::CommandOutput
{
    std::vector<TerminalLine> diskSpace();
    std::vector<TerminalLine> uptime();
    std::vector<TerminalLine> lastRequests();
}
