#include <frontend/sections/footer.hpp>

#include <frontend/brand_mark.hpp>
#include <frontend/links.hpp>

#include <version.hpp>

#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>

#include <fmt/format.h>

namespace NuiSftpPage::Sections
{
    Nui::ElementRenderer footer()
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;

        // clang-format off
        return Nui::Elements::footer{class_ = "footer"}(
            div{class_ = "footer__brand"}(
                brandMarkSvg(),
                p{}("An SFTP, FTP and SSH client for Windows, Linux and macOS."),
                p{}(fmt::format("Version {}, MIT license", VERSION_NON_DIRTY))
            ),
            nav{class_ = "footer__links", "aria-label"_attr = "Footer"}(
                a{href = "#server-copy"}("Features"),
                a{href = "#download"}("Download"),
                a{href = Links::documentation}("Documentation"),
                a{href = Links::releases}("Changelog"),
                a{href = Links::repository}("GitHub"),
                a{href = Links::issues}("Issues"),
                a{href = Links::discussions}("Discussions"),
                a{href = Links::discord}("Discord"),
                a{href = Links::contributing}("Contributing"),
                a{href = Links::license}("License"),
                a{href = "assets/licenses.txt"}("Third-party licenses")
            )
        );
        // clang-format on
    }
}
