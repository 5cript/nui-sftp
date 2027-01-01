#include <frontend/illustrations/explorer_patch.hpp>

#include <ui5-sap-icons/icons/it-host.hpp>
#include <ui5-sap-icons/icons/laptop.hpp>

#include <nui/event_system/range.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/svg_attributes.hpp>
#include <nui/frontend/svg_elements.hpp>

#include <utility>

namespace NuiSftpPage::Illustrations
{
    namespace
    {
        Nui::ElementRenderer folderIcon()
        {
            namespace SvgElements = Nui::Elements::Svg;
            namespace SvgAttributes = Nui::Attributes::Svg;

            return SvgElements::svg{SvgAttributes::viewBox = "0 0 48 48"}(
                SvgElements::path{
                    SvgAttributes::class_ = "file-tile__folder-back",
                    SvgAttributes::d =
                        "M4 12a4 4 0 0 1 4-4h10c5 0 5 5 10 5h12a4 4 0 0 1 4 4v19a4 4 0 0 1-4 4H8a4 4 0 0 "
                        "1-4-4z",
                }(),
                SvgElements::path{
                    SvgAttributes::class_ = "file-tile__folder-front",
                    SvgAttributes::d = "M8 23a4 4 0 0 1 4-4h6c5 0 5-4 10-4h14a4 4 0 0 1 4 4v17a4 4 0 0 1-4 4H8z",
                }()
            );
        }

        Nui::ElementRenderer fileIcon()
        {
            namespace SvgElements = Nui::Elements::Svg;
            namespace SvgAttributes = Nui::Attributes::Svg;
            using namespace Nui::Attributes;

            return SvgElements::svg{SvgAttributes::viewBox = "0 0 48 48"}(SvgElements::path{
                SvgAttributes::fill = "currentColor",
                "fill-rule"_attr = "evenodd",
                SvgAttributes::d =
                    "M10 8a5 5 0 0 1 5-5h12l12 12v25a5 5 0 0 1-5 5H15a5 5 0 0 1-5-5zM26 7v6a3 3 0 0 0 3 "
                    "3h6zM17.5 24a2 2 0 0 0 0 4h14a2 2 0 0 0 0-4zM17.5 32a2 2 0 0 0 0 4h14a2 2 0 0 0 0-4z",
            }());
        }
    }

    Nui::ElementRenderer fileTile(FileKind kind, Nui::ElementRenderer name)
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::span;

        return span{class_ = "file-tile"}(kind == FileKind::Folder ? folderIcon() : fileIcon(), std::move(name));
    }

    Nui::ElementRenderer explorerPatch(Side side, std::vector<Nui::ElementRenderer> tiles)
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;
        using Nui::Elements::span;

        auto const isLocal = side == Side::Local;
        // clang-format off
        return div{class_ = isLocal ? "explorer-patch explorer-patch--local" : "explorer-patch explorer-patch--remote"}(
            span{class_ = "explorer-patch__side"}(
                isLocal ? Ui5Icons::laptop() : Ui5Icons::it_host(),
                span{}(isLocal ? "LOCAL" : "REMOTE")
            ),
            div{class_ = "explorer-patch__tiles"}(
                Nui::range(std::move(tiles)),
                [](long long, Nui::ElementRenderer const& tile) -> Nui::ElementRenderer {
                    return tile;
                }
            )
        );
        // clang-format on
    }
}
