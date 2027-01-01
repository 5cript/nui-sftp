#pragma once

#include <nui/frontend/element_renderer.hpp>

#include <string>

namespace NuiSftpPage
{
    /**
     * @brief A picture of the app, in the colour mode of the page.
     *
     * Both modes are in the document, the stylesheet hides one and the browser only loads the one it shows.
     *
     * @param name The scene without mode and extension, for example session.
     * @param description The text alternative.
     * @return An element with both pictures.
     */
    Nui::ElementRenderer screenshot(std::string const& name, std::string const& description);
}
