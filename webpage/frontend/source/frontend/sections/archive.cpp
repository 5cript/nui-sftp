#include <frontend/sections/archive.hpp>

#include <frontend/excerpt.hpp>
#include <frontend/illustrations/explorer_patch.hpp>
#include <frontend/illustrations/glass_pipe.hpp>
#include <frontend/segmented.hpp>

#include <nui/event_system/observed_value.hpp>
#include <nui/event_system/observed_value_combinator.hpp>
#include <nui/event_system/range.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/svg_attributes.hpp>
#include <nui/frontend/svg_elements.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <iterator>
#include <string>
#include <vector>

namespace NuiSftpPage::Sections
{
    namespace
    {
        struct Format
        {
            std::string extension;
            /**
             * @brief How much of a block is left behind the press. Only for the drawing.
             */
            double remaining;
            /**
             * @brief The picture of the dialog, each format has other settings.
             */
            std::string picture;
            int pictureHeight;
        };

        std::vector<Format> const& formatList()
        {
            static std::vector<Format> const formats{
                {".tar", 1.0, "archive_tar", 528},
                {".tar.gz", 0.6, "archive_gz", 670},
                {".tar.bz2", 0.54, "archive_bz2", 704},
                {".tar.zst", 0.56, "archive_zst", 670},
                {".tar.xz", 0.46, "archive_xz", 754},
            };
            return formats;
        }

        constexpr int gzipIndex = 1;
        constexpr int pictureWidth = 1008;
        constexpr char const* glass = "archive-glass";

        // The pipe is pressed together in the middle.
        Illustrations::PipeShape const& press()
        {
            static Illustrations::PipeShape const shape{
                .outline = "M120 74H268C292 74 294 92 318 92H480V140H318C294 140 292 158 268 158H120Z",
                .shine = "M128 83H264",
            };
            return shape;
        }

        std::string const& formatName(Format const& format)
        {
            return format.extension;
        }

        std::vector<std::string> formatNames()
        {
            std::vector<std::string> names;
            std::ranges::transform(formatList(), std::back_inserter(names), formatName);
            return names;
        }
    }

    struct Archive::Implementation
    {
        Nui::Observed<int> format{gzipIndex};
        /**
         * @brief Whether somebody is about to choose something else. Its picture is not loaded before.
         */
        Nui::Observed<bool> areOthersWanted{false};

        static Format const& formatAt(int index)
        {
            return formatList()[static_cast<std::size_t>(index)];
        }

        Nui::ElementRenderer drawing()
        {
            namespace SvgElements = Nui::Elements::Svg;
            namespace SvgAttributes = Nui::Attributes::Svg;
            using namespace Nui::Attributes;

            // clang-format off
            return SvgElements::svg{
                SvgAttributes::class_ = "station-line__drawing",
                SvgAttributes::viewBox = "0 20 600 192",
                "aria-hidden"_attr = "true",
            }(
                SvgElements::defs{}(Illustrations::pipeGradient(glass, 120.0, 480.0, "remote", "remote", "local")),
                Illustrations::pipeGlass(press(), glass),
                Illustrations::pipeChunks("M108 116H492", {.count = 9, .length = 24.0, .height = 34.0}, {
                    SvgAttributes::class_ = "archive__chunks",
                    style = Nui::observe(format).generate([](int index) {
                        return fmt::format("--remaining: {};", formatAt(index).remaining);
                    }),
                })
            );
            // clang-format on
        }

        auto dialogRenderer()
        {
            return [this](long long position, Format const& each) -> Nui::ElementRenderer
            {
                using namespace Nui::Elements;
                using namespace Nui::Attributes;
                using Nui::Elements::div;

                auto const index = static_cast<int>(position);
                return div{
                    class_ = Nui::observe(format).generate(
                        [index](int current) -> std::string
                        {
                            return current == index
                                ? "excerpt-stack__choice excerpt-stack__choice--selected"
                                : "excerpt-stack__choice";
                        }
                    ),
                }(excerptPicture(
                    {
                        .name = each.picture,
                        .width = pictureWidth,
                        .height = each.pictureHeight,
                        .description = fmt::format("The archive dialog of the app with the format {}", each.extension),
                    },
                    index == gzipIndex ? nullptr : &areOthersWanted
                ));
            };
        }

        Nui::ElementRenderer figure()
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;
            using Nui::Elements::figure;
            using Nui::Elements::span;
            using Illustrations::FileKind;
            using Illustrations::fileTile;
            using Illustrations::Side;

            auto const archiveName = Nui::observe(format).generate(
                [](int index)
                {
                    // The zero width space lets narrow tiles break the line before the extension.
                    return fmt::format("website\u200b{}", formatAt(index).extension);
                }
            );

            // clang-format off
            return figure{class_ = "split__figure station-line glass"}(
                div{class_ = "station-line__stage"}(
                    drawing(),
                    div{class_ = "station-line__station station-line__station--start"}(
                        Illustrations::explorerPatch(Side::Remote, {fileTile(FileKind::Folder, span{}("website"))})
                    ),
                    div{class_ = "station-line__station station-line__station--end"}(
                        Illustrations::explorerPatch(Side::Local, {fileTile(FileKind::File, span{}(archiveName))})
                    )
                ),
                div{class_ = "station-line__excerpt archive__dialogs"}(Nui::range(formatList()), dialogRenderer())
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
                h2{}("Transfers as an archive"),
                p{}(
                    "Files and folders can be uploaded or downloaded as one tar archive. It is packed while the data "
                    "is sent, so no archive is written in between. The format and the compression level are chosen "
                    "for each transfer."
                ),
                div{class_ = "conditions conditions--single"}(segmented("Format", formatNames(), format, &areOthersWanted))
            );
            // clang-format on
        }
    };

    Archive::Archive()
        : impl_{std::make_unique<Implementation>()}
    {}
    Archive::~Archive() = default;
    Archive::Archive(Archive&&) = default;
    Archive& Archive::operator=(Archive&&) = default;

    Nui::ElementRenderer Archive::operator()()
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::section;

        return section{class_ = "section split archive", id = "archives"}(impl_->words(), impl_->figure());
    }
}
