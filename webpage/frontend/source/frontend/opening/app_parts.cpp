#include <frontend/opening/app_parts.hpp>

#include <ui5-sap-icons/icons/copy.hpp>
#include <ui5-sap-icons/icons/document-text.hpp>
#include <ui5-sap-icons/icons/favorite.hpp>
#include <ui5-sap-icons/icons/it-host.hpp>
#include <ui5-sap-icons/icons/laptop.hpp>
#include <ui5-sap-icons/icons/refresh.hpp>
#include <ui5-sap-icons/icons/save.hpp>
#include <ui5-sap-icons/icons/slim-arrow-down.hpp>

#include <nui/event_system/range.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/svg_attributes.hpp>
#include <nui/frontend/svg_elements.hpp>

#include <utility>

namespace NuiSftpPage::Opening::AppParts
{
    namespace
    {
        constexpr char const* pathOf(LineIcon which)
        {
            switch (which)
            {
                case LineIcon::Upload:
                    return "M12 21V11m0 0 4 4m-4-4-4 4M19 3H5";
                case LineIcon::Download:
                    return "M12 3v10m0 0 4-4m-4 4-4-4M5 21h14";
                case LineIcon::Arrow:
                    return "M4 12h16m-6-6 6 6-6 6";
                case LineIcon::Cancel:
                    return "M12 3a9 9 0 1 0 0 18a9 9 0 1 0 0-18M9 9l6 6M15 9l-6 6";
                case LineIcon::Delete:
                    return "M3 6h18M8 6V4h8v2M6 6l1 14h10l1-14M10 11v6M14 11v6";
                case LineIcon::Pause:
                    return "M6 5h4v14H6zM14 5h4v14h-4z";
                case LineIcon::Play:
                    return "M8 5v14l11-7L8 5z";
                case LineIcon::Gauge:
                    return "M5 18a8.5 8.5 0 1 1 14 0M12 14l4-5";
            }
            return "";
        }

        constexpr char const* strokeWidthOf(LineIcon which)
        {
            switch (which)
            {
                case LineIcon::Cancel:
                    return "1.8";
                case LineIcon::Gauge:
                    return "2";
                default:
                    return "1.6";
            }
        }
    }

    Nui::ElementRenderer lineIcon(LineIcon which)
    {
        namespace SvgElements = Nui::Elements::Svg;
        namespace SvgAttributes = Nui::Attributes::Svg;
        using namespace Nui::Attributes;

        auto const isFilled = which == LineIcon::Pause || which == LineIcon::Play;
        return SvgElements::svg{
            SvgAttributes::viewBox = "0 0 24 24",
            SvgAttributes::fill = "none",
            "aria-hidden"_attr = "true",
        }(SvgElements::path{
            SvgAttributes::d = pathOf(which),
            SvgAttributes::fill = isFilled ? "currentColor" : "none",
            SvgAttributes::stroke = isFilled ? "none" : "currentColor",
            SvgAttributes::strokeWidth = strokeWidthOf(which),
            SvgAttributes::strokeLinecap = "round",
            SvgAttributes::strokeLinejoin = "round",
        }());
    }

    Nui::ElementRenderer tabBar(std::vector<std::string> titles)
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;
        using Nui::Elements::span;

        // clang-format off
        return div{class_ = "lm-TabBar app-part", "aria-hidden"_attr = "true"}(
            div{class_ = "lm-TabBar-content"}(
                Nui::range(std::move(titles)),
                [](long long index, std::string const& title) -> Nui::ElementRenderer {
                    return div{
                        class_ = index == 0 ? "lm-TabBar-tab lm-mod-closable lm-mod-current"
                                            : "lm-TabBar-tab lm-mod-closable"
                    }(
                        span{class_ = "lm-TabBar-tabIcon"}(),
                        span{class_ = "lm-TabBar-tabLabel"}(title),
                        span{class_ = "lm-TabBar-tabCloseIcon"}()
                    );
                }
            ),
            span{class_ = "lm-TabBar-addButton"}()
        );
        // clang-format on
    }

    Nui::ElementRenderer iconButton(Nui::ElementRenderer icon)
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::span;

        return span{class_ = "script-nui-button", "data-variant"_attr = "regular"}(std::move(icon));
    }

    Nui::ElementRenderer menuButton(std::string const& label)
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::span;

        return span{class_ = "script-nui-button script-nui-dropdown-menu"}(span{}(label), Ui5Icons::slim_arrow_down());
    }

    std::vector<Nui::ElementRenderer> originLabel(Side side)
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::span;

        auto const isLocal = side == Side::Local;
        return {
            isLocal ? Ui5Icons::laptop() : Ui5Icons::it_host(),
            span{class_ = "nui-file-grid-origin-kind"}(isLocal ? "Local" : "Remote"),
            span{class_ = "nui-file-grid-origin-chevron"}(Ui5Icons::slim_arrow_down()),
        };
    }

    Nui::ElementRenderer pathBar(Side side, Nui::ElementRenderer path)
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;
        using Nui::Elements::span;

        // clang-format off
        return div{class_ = "nui-file-grid-path-bar app-part", "aria-hidden"_attr = "true"}(
            iconButton(Ui5Icons::refresh()),
            span{class_ = "nui-file-grid-origin-chip nui-file-grid-origin"}(
                Nui::range(originLabel(side)),
                [](long long, Nui::ElementRenderer const& part) -> Nui::ElementRenderer {
                    return part;
                }
            ),
            span{class_ = "script-nui-text-input"}(std::move(path))
        );
        // clang-format on
    }

    Nui::ElementRenderer terminalToolbar()
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;
        using Nui::Elements::span;

        auto const action = [](Nui::ElementRenderer icon)
        {
            return span{class_ = "script-nui-button", "data-variant"_attr = "transparent"}(std::move(icon));
        };
        // clang-format off
        return div{class_ = "terminal-toolbar app-part", "aria-hidden"_attr = "true"}(
            span{class_ = "terminal-toolbar__identity"}(Ui5Icons::favorite()),
            span{class_ = "terminal-toolbar__spacer"}(),
            span{class_ = "terminal-toolbar__actions"}(
                action(Ui5Icons::save()),
                action(Ui5Icons::copy()),
                action(Ui5Icons::document_text())
            )
        );
        // clang-format on
    }
}
