#include <frontend/sections/file_tracking.hpp>

#include <frontend/excerpt.hpp>
#include <frontend/illustrations/explorer_patch.hpp>
#include <frontend/illustrations/glass_pipe.hpp>

#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/svg_attributes.hpp>
#include <nui/frontend/svg_elements.hpp>

namespace NuiSftpPage::Sections
{
    namespace
    {
        constexpr char const* glass = "file-tracking-glass";
        constexpr double openingHeight = 64.0;
        constexpr double savingHeight = 168.0;

        Nui::ElementRenderer drawing()
        {
            namespace SvgElements = Nui::Elements::Svg;
            namespace SvgAttributes = Nui::Attributes::Svg;
            using namespace Nui::Attributes;

            // clang-format off
            return SvgElements::svg{
                SvgAttributes::class_ = "station-line__drawing",
                SvgAttributes::viewBox = "0 14 600 206",
                "aria-hidden"_attr = "true",
            }(
                SvgElements::defs{}(Illustrations::pipeGradient(glass, 120.0, 480.0, "local", "local", "remote")),
                Illustrations::pipeGlass(Illustrations::straightPipe(110.0, 490.0, openingHeight, 20.0), glass),
                Illustrations::pipeGlass(Illustrations::straightPipe(110.0, 490.0, savingHeight, 20.0), glass),
                Illustrations::pipeFlow("M490 64H110", {SvgAttributes::class_ = "pipe-once file-tracking__opening"}),
                Illustrations::pipeFlow("M110 168H490", {SvgAttributes::class_ = "pipe-once file-tracking__saving"})
            );
            // clang-format on
        }

        Nui::ElementRenderer localApplication()
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;
            using Nui::Elements::span;

            // clang-format off
            return div{class_ = "any-application"}(
                span{class_ = "any-application__title"}("release-notes.md"),
                div{class_ = "any-application__lines"}(
                    span{}(), span{}(), span{}(), span{class_ = "any-application__new-line"}()
                )
            );
            // clang-format on
        }

        Nui::ElementRenderer trackingFigure()
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;
            using Nui::Elements::figure;
            using Nui::Elements::span;
            using Illustrations::FileKind;
            using Illustrations::Side;

            // clang-format off
            return figure{class_ = "split__figure station-line file-tracking__figure glass"}(
                div{class_ = "station-line__stage"}(
                    drawing(),
                    span{class_ = "station-line__label file-tracking__label--opening"}("Opened"),
                    span{class_ = "station-line__label file-tracking__label--saving"}("Every save"),
                    div{class_ = "station-line__station station-line__station--start"}(localApplication()),
                    div{class_ = "station-line__station station-line__station--end"}(
                        Illustrations::explorerPatch(
                            Side::Remote,
                            {Illustrations::fileTile(FileKind::File, span{}("release-notes.md"))}
                        )
                    )
                ),
                div{class_ = "station-line__excerpt"}(excerptPicture({
                    .name = "file_tracking",
                    .width = 1516,
                    .height = 500,
                    .description = "The File Tracking panel of the app with two watched files, both up to date",
                }))
            );
            // clang-format on
        }

        Nui::ElementRenderer words()
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;

            // clang-format off
            return div{class_ = "split__words"}(
                h2{}("Remote files in local applications"),
                p{}(
                    "Open Externally and Watch opens a file of the server in its default application or in another one. "
                    "The local copy is watched and uploaded again after every save. Local files and folders are "
                    "watched the same way with Upload and Watch."
                ),
                p{}(
                    "The File Tracking panel lists every watched file, its failed uploads and its conflicts with "
                    "changes made on the server. In a conflict, the version on the server is either kept or replaced."
                )
            );
            // clang-format on
        }
    }

    Nui::ElementRenderer fileTracking()
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::section;

        return section{
            class_ = "section split split--mirrored file-tracking", id = "file-tracking"
        }(words(), trackingFigure());
    }
}
