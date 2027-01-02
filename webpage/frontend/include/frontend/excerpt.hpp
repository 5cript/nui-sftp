#pragma once

#include <nui/event_system/observed_value.hpp>
#include <nui/frontend/element_renderer.hpp>

#include <string>

namespace NuiSftpPage
{
    /**
     * @brief A cut-out of a real picture of the app, in assets/excerpts as <name>-dark.webp and <name>-light.webp.
     */
    struct Excerpt
    {
        std::string name;
        /**
         * @brief The size in the file. The pictures have two pixels for one of the app.
         */
        int width;
        int height;
        std::string description;
    };

    /**
     * @brief Shows the cut-out in the colour mode of the page. The browser only loads that one.
     *
     * @param isWanted The picture is not loaded before this is true. Outlives the picture. Unset for one that is shown
     *        from the start.
     */
    Nui::ElementRenderer excerptPicture(Excerpt const& excerpt, Nui::Observed<bool> const* isWanted = nullptr);
}
