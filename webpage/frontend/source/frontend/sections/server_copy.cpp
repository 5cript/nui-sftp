#include <frontend/sections/server_copy.hpp>

#include <frontend/copy_estimate.hpp>
#include <frontend/illustrations/glass_pipe.hpp>

#include <script-nui-components/slider.hpp>
#include <script-nui-components/slider_scale.hpp>
#include <ui5-sap-icons/icons/it-host.hpp>
#include <ui5-sap-icons/icons/laptop.hpp>

#include <nui/event_system/observed_value.hpp>
#include <nui/event_system/observed_value_combinator.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/svg_attributes.hpp>
#include <nui/frontend/svg_elements.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace NuiSftpPage::Sections
{
    namespace
    {
        using Scale = ScriptNuiComponents::LogarithmicSliderScale;

        constexpr Scale sizeScale{.minimum = 1.0, .maximum = 1000.0, .steps = 120};
        constexpr Scale downloadScale{.minimum = 10.0, .maximum = 1000.0, .steps = 120};
        constexpr Scale uploadScale{.minimum = 2.0, .maximum = 1000.0, .steps = 120};
        constexpr Scale diskScale{.minimum = 50.0, .maximum = 5000.0, .steps = 120};

        constexpr Illustrations::ArchMeasures
            detour{.left = 42.0, .right = 558.0, .top = 42.0, .bottom = 322.0, .bend = 168.0, .radius = 24.0};
        constexpr double directHeight = 384.0;

        constexpr char const* detourGlass = "server-copy-detour";
        constexpr char const* directGlass = "server-copy-direct";

        double valueAt(Scale const& scale, int position)
        {
            return roundToTwoDigits(scale.valueAt(position));
        }

        std::string describeSize(double gigabytes)
        {
            if (gigabytes >= 1000.0)
                return fmt::format("{} TB", gigabytes / 1000.0);
            return fmt::format("{} GB", gigabytes);
        }

        std::string describeBandwidth(double megabits)
        {
            return fmt::format("{} Mbit/s", megabits);
        }

        std::string describeDisk(double megabytes)
        {
            if (megabytes >= 1000.0)
                return fmt::format("{:.1f} GB/s", megabytes / 1000.0);
            return fmt::format("{} MB/s", megabytes);
        }

        // Time lapse: the detour always takes as long as --round of its chunks.
        constexpr double detourSeconds = 15.0;
        constexpr double directStart = 30.0;
        constexpr double directEnd = 570.0;

        // The real difference is too large to be seen, the root keeps the order.
        double directSpeed(CopyEstimate const& estimate)
        {
            auto const timesFaster = estimate.throughComputer() / estimate.onServer;
            return std::clamp((directEnd - directStart) / detourSeconds * std::sqrt(timesFaster), 12.0, 620.0);
        }

        std::string directStyle(CopyEstimate const& estimate)
        {
            return Illustrations::flowStyle(directSpeed(estimate));
        }

        std::string detourStyle(CopyEstimate const& estimate)
        {
            return fmt::format(
                "--round: {}s; --first-half: {:.2f}%;",
                detourSeconds,
                100.0 * estimate.download / estimate.throughComputer()
            );
        }
    }

    struct ServerCopy::Implementation
    {
        Nui::Observed<int> size{sizeScale.positionOf(16.0)};
        Nui::Observed<int> download{downloadScale.positionOf(100.0)};
        Nui::Observed<int> upload{uploadScale.positionOf(20.0)};
        Nui::Observed<int> disk{diskScale.positionOf(500.0)};

        /**
         * @brief Text that is made from the estimate of the current conditions.
         */
        auto fromEstimate(std::string (*describe)(CopyEstimate const&))
        {
            return Nui::observe(size, download, upload, disk)
                .generate(
                    [describe](int sizeAt, int downloadAt, int uploadAt, int diskAt)
                    {
                        return describe(estimateCopy({
                            .gigabytes = valueAt(sizeScale, sizeAt),
                            .downloadMegabits = valueAt(downloadScale, downloadAt),
                            .uploadMegabits = valueAt(uploadScale, uploadAt),
                            .diskMegabytes = valueAt(diskScale, diskAt),
                        }));
                    }
                );
        }

        static Nui::ElementRenderer condition(
            std::string const& name,
            Nui::Observed<int>& position,
            Scale const& scale,
            std::string (*describe)(double)
        )
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::label;
            using Nui::Elements::span;

            auto const text = [scale, describe](int current)
            {
                return describe(valueAt(scale, current));
            };

            // clang-format off
            return label{class_ = "condition"}(
                span{class_ = "condition__name"}(name),
                output{class_ = "condition__value"}(Nui::observe(position).generate(text)),
                ScriptNuiComponents::slider({
                    .value = position,
                    .max = scale.steps,
                    .attributes = {
                        "aria-label"_attr = name,
                        "aria-valuetext"_attr = Nui::observe(position).generate(text),
                        style = Nui::observe(position).generate([steps = scale.steps](int current) {
                            return fmt::format("--fill-stop: {:.1f}%;", 100.0 * current / steps);
                        }),
                    },
                })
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
                h2{}("Copy on the server"),
                p{}(
                    "Files and folders on an SFTP server are copied without a download. Both columns show the server, "
                    "and the files are dragged from one to the other, or copied and pasted. The server does the work, "
                    "so the speed depends on its disk and not on the internet connection."
                ),
                div{class_ = "conditions"}(
                    condition("Folder size", size, sizeScale, describeSize),
                    condition("Server disk", disk, diskScale, describeDisk),
                    condition("Download", download, downloadScale, describeBandwidth),
                    condition("Upload", upload, uploadScale, describeBandwidth)
                ),
                p{class_ = "split__note"}(
                    "The times are calculated from these four values. Copies need a server with the copy-data "
                    "extension, which OpenSSH has since version 9.0."
                )
            );
            // clang-format on
        }

        static Nui::ElementRenderer flowGradient()
        {
            namespace SvgElements = Nui::Elements::Svg;
            namespace SvgAttributes = Nui::Attributes::Svg;
            using namespace Nui::Attributes;

            auto const stop = [](char const* offset, char const* kind)
            {
                return SvgElements::stop{"offset"_attr = offset, SvgAttributes::class_ = kind}();
            };

            // clang-format off
            return SvgElements::linearGradient{
                SvgAttributes::id = "server-copy-flow",
                "gradientUnits"_attr = "userSpaceOnUse",
                "x1"_attr = fmt::to_string(directStart),
                "x2"_attr = fmt::to_string(directEnd),
                "y1"_attr = "0",
                "y2"_attr = "0",
            }(
                stop("0", "server-copy__end"),
                stop("0.09", "server-copy__inside"),
                stop("0.91", "server-copy__inside"),
                stop("1", "server-copy__end")
            );
            // clang-format on
        }

        Nui::ElementRenderer drawing()
        {
            namespace SvgElements = Nui::Elements::Svg;
            namespace SvgAttributes = Nui::Attributes::Svg;
            using namespace Nui::Attributes;

            // clang-format off
            return SvgElements::svg{
                SvgAttributes::class_ = "server-copy__drawing",
                SvgAttributes::viewBox = "0 0 600 424",
                "aria-hidden"_attr = "true",
            }(
                SvgElements::defs{}(
                    Illustrations::pipeGradient(detourGlass, 18.0, 582.0, "remote", "local", "remote"),
                    Illustrations::pipeGradient(directGlass, 18.0, 582.0, "remote", "remote", "remote"),
                    flowGradient()
                ),
                Illustrations::pipeGlass(Illustrations::archPipe(detour), detourGlass),
                Illustrations::pipeChunks(Illustrations::archLine(detour, detour.radius / 2.0), {.count = 26, .length = 13.0, .height = 15.0}, {
                    SvgAttributes::class_ = "server-copy__chunks",
                    style = fromEstimate(detourStyle),
                }),
                Illustrations::pipeGlass(Illustrations::straightPipe(18.0, 582.0, directHeight, 24.0), directGlass),
                Illustrations::pipeFlow(fmt::format("M{} {}H{}", directStart, directHeight, directEnd), {
                    SvgAttributes::class_ = "pipe-flow",
                    style = fromEstimate(directStyle),
                })
            );
            // clang-format on
        }

        Nui::ElementRenderer figure()
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;
            using Nui::Elements::figure;
            using Nui::Elements::span;

            auto const throughComputer = [](CopyEstimate const& estimate)
            {
                return describeDuration(estimate.throughComputer());
            };
            auto const onServer = [](CopyEstimate const& estimate)
            {
                return describeDuration(estimate.onServer);
            };
            auto const bothLegs = [](CopyEstimate const& estimate)
            {
                return fmt::format(
                    "{} for the download, {} for the upload",
                    describeDuration(estimate.download),
                    describeDuration(estimate.upload)
                );
            };

            // clang-format off
            return figure{class_ = "split__figure server-copy__figure glass"}(
                div{class_ = "server-copy__stage"}(
                    drawing(),
                    div{class_ = "server-copy__way server-copy__way--detour"}(
                        strong{}(fromEstimate(throughComputer)),
                        span{class_ = "server-copy__computer"}(Ui5Icons::laptop(), span{}("Through the local computer")),
                        span{class_ = "server-copy__legs"}(fromEstimate(bothLegs))
                    ),
                    div{class_ = "server-copy__way server-copy__way--direct"}(
                        strong{}(fromEstimate(onServer)),
                        span{}(Ui5Icons::it_host(), span{}("On the server"))
                    ),
                    span{class_ = "server-copy__place server-copy__place--from"}("/backups"),
                    span{class_ = "server-copy__place server-copy__place--to"}("/archive")
                )
            );
            // clang-format on
        }
    };

    ServerCopy::ServerCopy()
        : impl_{std::make_unique<Implementation>()}
    {}
    ServerCopy::~ServerCopy() = default;
    ServerCopy::ServerCopy(ServerCopy&&) = default;
    ServerCopy& ServerCopy::operator=(ServerCopy&&) = default;

    Nui::ElementRenderer ServerCopy::operator()()
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::section;

        return section{class_ = "section split server-copy", id = "server-copy"}(impl_->words(), impl_->figure());
    }
}
