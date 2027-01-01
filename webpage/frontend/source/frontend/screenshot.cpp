#include <frontend/screenshot.hpp>

#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>

#include <fmt/format.h>

namespace NuiSftpPage
{
    namespace
    {
        // Set by the webpage's CMakeLists.txt.
        constexpr char const* screenshotBase = NUI_SFTP_WEBPAGE_SCREENSHOT_BASE;

        constexpr int pixelWidth = 2400;
        constexpr int pixelHeight = 1263;

        Nui::ElementRenderer picture(std::string const& name, std::string const& mode, std::string const& description)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;

            return img{
                class_ = fmt::format("screenshot__image screenshot__image--{}", mode),
                // Before src, or the browser loads the hidden picture as well.
                "loading"_attr = "lazy",
                src = fmt::format("{}/{}-{}.webp", screenshotBase, name, mode),
                alt = description,
                width = pixelWidth,
                height = pixelHeight,
                "decoding"_attr = "async",
                "draggable"_attr = "false",
            }();
        }
    }

    Nui::ElementRenderer screenshot(std::string const& name, std::string const& description)
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::span;

        return span{class_ = "screenshot"}(picture(name, "dark", description), picture(name, "light", description));
    }
}
