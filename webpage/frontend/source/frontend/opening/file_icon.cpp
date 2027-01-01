#include <frontend/opening/file_icon.hpp>

#include <nui/frontend/attributes.hpp>
#include <nui/frontend/svg_attributes.hpp>
#include <nui/frontend/svg_elements.hpp>

namespace NuiSftpPage::Opening
{
    namespace
    {
        // The files of static/assets/icons. Where they come from is in static/assets/licenses.txt.
        // clang-format off
        constexpr char const* folderBack =
                "M0 29c0 2.209 1.791 4 4 4h24c2.209 0 4-1.791 4-4V12c0-2.209-1.791-4-4-4h-9c-3.562 "
                "0-3-5-8.438-5H4C1.791 3 0 4.791 0 7v22z";
        constexpr char const* folderFront =
                "M30 10h-6.562C18 10 18.562 15 15 15H6c-2.209 0-4 1.791-4 4v10c0 .553-.448 1-1 "
                "1s-1-.447-1-1c0 2.209 1.791 4 4 4h26c2.209 0 4-1.791 4-4V14c0-2.209-1.791-4-4-4z";
        constexpr char const* page =
                "M1.5 0h21l-1.91 21.563L11.977 24l-8.564-2.438L1.5 0zm7.031 9.75l-.232-2.718 "
                "10.059.003.23-2.622L5.412 4.41l.698 8.01h9.126l-.326 "
                "3.426-2.91.804-2.955-.81-.188-2.11H6.248l.33 4.171L12 19.351l5.379-1.443.744-8.157H8.531z";
        constexpr char const* document =
                "M0 64C0 28.7 28.7 0 64 0L213.5 0c17 0 33.3 6.7 45.3 18.7L365.3 125.3c12 12 18.7 28.3 18.7 "
                "45.3L384 448c0 35.3-28.7 64-64 64L64 512c-35.3 0-64-28.7-64-64L0 64zm208-5.5l0 93.5c0 13.3 "
                "10.7 24 24 24L325.5 176 208 58.5zM120 256c-13.3 0-24 10.7-24 24s10.7 24 24 24l144 0c13.3 0 "
                "24-10.7 24-24s-10.7-24-24-24l-144 0zm0 96c-13.3 0-24 10.7-24 24s10.7 24 24 24l144 0c13.3 0 "
                "24-10.7 24-24s-10.7-24-24-24l-144 0z";
        // clang-format on

        Nui::ElementRenderer singlePath(char const* viewBox, char const* path)
        {
            namespace SvgElements = Nui::Elements::Svg;
            namespace SvgAttributes = Nui::Attributes::Svg;
            using namespace Nui::Attributes;

            return SvgElements::svg{
                SvgAttributes::class_ = "file-tile__icon",
                SvgAttributes::viewBox = viewBox,
                SvgAttributes::fill = "currentColor",
                "aria-hidden"_attr = "true",
            }(SvgElements::path{SvgAttributes::d = path}());
        }
    }

    Nui::ElementRenderer fileIcon(FileKind kind)
    {
        namespace SvgElements = Nui::Elements::Svg;
        namespace SvgAttributes = Nui::Attributes::Svg;
        using namespace Nui::Attributes;

        switch (kind)
        {
            case FileKind::Page:
                return singlePath("0 0 24 24", page);
            case FileKind::Other:
                return singlePath("0 0 384 512", document);
            case FileKind::Folder:
                break;
        }
        // The app turns the yellow of the file into this teal.
        return SvgElements::svg{
            SvgAttributes::class_ = "file-tile__icon",
            SvgAttributes::viewBox = "0 0 36 36",
            "aria-hidden"_attr = "true",
        }(SvgElements::path{SvgAttributes::fill = "#1e938a", SvgAttributes::d = folderBack}(),
            SvgElements::path{SvgAttributes::fill = "#50e7db", SvgAttributes::d = folderFront}());
    }
}
