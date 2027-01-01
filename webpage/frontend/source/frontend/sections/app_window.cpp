#include <frontend/sections/app_window.hpp>

#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/val.hpp>

namespace NuiSftpPage::Sections
{
    namespace
    {
        // The showcase is in static/source/showcase. The page works without it.
        void mountShowcase(Nui::val stage)
        {
            auto const showcase = Nui::val::global("nuiSftpShowcase");
            if (!showcase.isUndefined())
                showcase.call<void>("mount", stage);
        }
    }

    Nui::ElementRenderer appWindow()
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;
        using Nui::Elements::section;

        // clang-format off
        return section{class_ = "pulled-apart", id = "app-window"}(
            div{class_ = "pulled-apart__held"}(
                div{class_ = "pulled-apart__words"}(
                    h2{}("The application window"),
                    p{}(
                        "A session holds terminals, an operation queue and a file explorer with two columns. The panels "
                        "can be moved and closed, and layouts can be saved."
                    )
                ),
                div{class_ = "pulled-apart__stage", reference.onMaterialize(mountShowcase)}()
            )
        );
        // clang-format on
    }
}
