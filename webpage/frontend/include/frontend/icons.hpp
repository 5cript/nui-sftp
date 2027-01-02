#pragma once

#include <nui/frontend/element_renderer.hpp>

namespace NuiSftpPage
{
    enum class Icon
    {
        Windows,
        Linux,
        Apple,
        Github,
        Discord,
        Sun,
        Moon,
        Menu,
        Close,
        Check,
        Copy,
        Download,
    };

    /**
     * @brief Inline icon in the text colour of its parent, hidden from assistive technology.
     *
     * @param which The icon to draw.
     * @return An svg element without a size of its own.
     */
    Nui::ElementRenderer icon(Icon which);
}
