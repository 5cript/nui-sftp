#pragma once

#include <frontend/opening/file_entry.hpp>

#include <nui/frontend/element_renderer.hpp>

namespace NuiSftpPage::Opening
{
    /**
     * @brief The icons of the app for a kind of file.
     */
    Nui::ElementRenderer fileIcon(FileKind kind);
}
