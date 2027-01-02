#include <frontend/sections/open_source.hpp>

#include <frontend/copy_row.hpp>
#include <frontend/icons.hpp>
#include <frontend/links.hpp>
#include <frontend/tube/turning_logo.hpp>

#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>

#include <fmt/format.h>

namespace NuiSftpPage::Sections
{
    struct OpenSource::Implementation
    {
        Tube::TurningLogo logo;
    };

    OpenSource::OpenSource(Nui::Observed<bool>& isDark)
        : impl_{new Implementation{.logo = Tube::TurningLogo{isDark}}}
    {}
    OpenSource::~OpenSource() = default;

    void OpenSource::start()
    {
        impl_->logo.start();
    }

    Nui::ElementRenderer OpenSource::operator()()
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;
        using Nui::Elements::section;
        using Nui::Elements::span;

        // clang-format off
        return section{class_ = "section open-source", id = "open-source"}(
            div{class_ = "open-source__words"}(
                h2{}("Open source"),
                p{}(
                    "The full source is on GitHub under the MIT license. The app is built on libssh and the NuiCpp UI "
                    "framework. Bugs and ideas are collected there as issues."
                ),
                copyRow(fmt::format("git clone --recurse-submodules {}", Links::repository)),
                div{class_ = "open-source__actions"}(
                    a{class_ = "button button--action", href = Links::repository}(
                        icon(Icon::Github),
                        span{}("5cript/nui-sftp")
                    ),
                    a{class_ = "button button--glass", href = Links::contributing}("How to build it"),
                    a{class_ = "button button--glass", href = Links::issues}("Report an issue"),
                    a{class_ = "button button--glass", href = Links::discord}(
                        icon(Icon::Discord),
                        span{}("Discord")
                    )
                )
            ),
            impl_->logo()
        );
        // clang-format on
    }
}
