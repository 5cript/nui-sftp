#include <frontend/opening/flat_tube.hpp>

#include <nui/event_system/observed_value.hpp>
#include <nui/event_system/observed_value_combinator.hpp>
#include <nui/event_system/range.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/elements/nil.hpp>
#include <nui/frontend/svg_attributes.hpp>
#include <nui/frontend/svg_elements.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <array>
#include <optional>
#include <string>

namespace NuiSftpPage::Opening
{
    namespace
    {
        struct Strand
        {
            /**
             * @brief Away from the middle of the tube, in radii.
             */
            float offset;
            float opacity;
            char const* dashes;
        };
        constexpr std::array<Strand, 7u> strands{
            Strand{-0.62f, 0.5f, "90 26"},
            Strand{-0.4f, 0.8f, "210 40 30 40"},
            Strand{-0.16f, 0.45f, "60 90"},
            Strand{0.05f, 0.9f, "150 60"},
            Strand{0.24f, 0.5f, "40 30 120 50"},
            Strand{0.45f, 0.75f, "240 70"},
            Strand{0.64f, 0.4f, "70 50"},
        };

        // The middle line of the tube, or a line next to it.
        std::string line(Tube::Outline const& outline, float offset)
        {
            auto const left = outline.left + offset;
            auto const right = outline.right - offset;
            auto const top = outline.top + offset;
            auto const bend =
                std::min((outline.right - outline.left) / 2.0f, (outline.bottom - outline.top) * 0.72f) - offset;
            return fmt::format(
                "M{0:.1f} {1:.1f}V{2:.1f}A{3:.1f} {3:.1f} 0 0 1 {4:.1f} {5:.1f}H{6:.1f}A{3:.1f} {3:.1f} 0 0 1 {7:.1f} "
                "{2:.1f}V{1:.1f}",
                left,
                outline.bottom,
                top + bend,
                bend,
                left + bend,
                top,
                right - bend,
                right
            );
        }

        std::string arrowhead(float middle, float base, float radius, float direction)
        {
            return fmt::format(
                "M{:.1f} {:.1f}H{:.1f}L{:.1f} {:.1f}Z",
                middle - 2.0f * radius,
                base,
                middle + 2.0f * radius,
                middle,
                base + direction * 2.6f * radius
            );
        }

        Nui::ElementRenderer drawing(Tube::Outline const& outline)
        {
            namespace SvgElements = Nui::Elements::Svg;
            namespace SvgAttributes = Nui::Attributes::Svg;
            using namespace Nui::Attributes;

            auto const middle = line(outline, 0.0f);
            auto const radius = outline.radius;
            auto const stroke = [&middle](char const* styleClass, float width)
            {
                return SvgElements::path{
                    SvgAttributes::class_ = styleClass,
                    SvgAttributes::d = middle,
                    SvgAttributes::strokeWidth = fmt::format("{:.1f}", width),
                }();
            };
            auto const maskStroke = [&middle](char const* color, float width)
            {
                return SvgElements::path{
                    SvgAttributes::d = middle,
                    SvgAttributes::stroke = color,
                    SvgAttributes::strokeWidth = fmt::format("{:.1f}", width),
                }();
            };
            auto const leg = outline.bottom - outline.top -
                std::min((outline.right - outline.left) / 2.0f, (outline.bottom - outline.top) * 0.72f);

            // clang-format off
            return SvgElements::svg{SvgAttributes::class_ = "flat-tube", "aria-hidden"_attr = "true"}(
                SvgElements::defs{}(
                    SvgElements::linearGradient{
                        SvgAttributes::id = "flat-tube-sides",
                        SvgAttributes::gradientUnits = "userSpaceOnUse",
                        "x1"_attr = fmt::format("{:.1f}", outline.left),
                        "x2"_attr = fmt::format("{:.1f}", outline.right),
                        "y1"_attr = "0",
                        "y2"_attr = "0",
                    }(
                        SvgElements::stop{SvgAttributes::class_ = "flat-tube__local", SvgAttributes::offset = "0.2"}(),
                        SvgElements::stop{SvgAttributes::class_ = "flat-tube__remote", SvgAttributes::offset = "0.8"}()
                    ),
                    // Only what lies between the outer and the inner side of the glass.
                    SvgElements::mask{
                        SvgAttributes::id = "flat-tube-wall",
                        SvgAttributes::maskUnits = "userSpaceOnUse",
                        "x"_attr = "0",
                        "y"_attr = "0",
                        SvgAttributes::width = "100%",
                        SvgAttributes::height = "100%",
                        SvgAttributes::fill = "none",
                    }(
                        maskStroke("#fff", 2.0f * radius),
                        maskStroke("#000", 2.0f * radius - 4.0f),
                        maskStroke("#777", 1.74f * radius),
                        maskStroke("#000", 1.74f * radius - 2.5f)
                    )
                ),
                stroke("flat-tube__body", 2.0f * radius),
                SvgElements::g{}(
                    Nui::range(strands),
                    [outline](long long, Strand const& strand) -> Nui::ElementRenderer {
                        return SvgElements::path{
                            SvgAttributes::class_ = "flat-tube__strand",
                            SvgAttributes::d = line(outline, strand.offset * outline.radius),
                            SvgAttributes::strokeDasharray = strand.dashes,
                            SvgAttributes::strokeOpacity = fmt::format("{}", strand.opacity),
                        }();
                    }
                ),
                SvgElements::g{SvgAttributes::mask = "url(#flat-tube-wall)"}(stroke("flat-tube__wall", 2.0f * radius)),
                SvgElements::path{
                    SvgAttributes::class_ = "flat-tube__gleam",
                    SvgAttributes::d = line(outline, -0.5f * radius),
                    SvgAttributes::strokeWidth = fmt::format("{:.1f}", 0.22f * radius),
                }(),
                SvgElements::path{
                    SvgAttributes::class_ = "flat-tube__head flat-tube__head--local",
                    SvgAttributes::d = arrowhead(outline.left, outline.bottom - leg * 0.36f, radius, -1.0f),
                }(),
                SvgElements::path{
                    SvgAttributes::class_ = "flat-tube__head flat-tube__head--remote",
                    SvgAttributes::d = arrowhead(outline.right, outline.bottom, radius, 1.0f),
                }()
            );
            // clang-format on
        }
    }

    struct FlatTube::Implementation
    {
        Nui::Observed<std::optional<Tube::Outline>> outline{};
    };

    FlatTube::FlatTube()
        : impl_{std::make_unique<Implementation>()}
    {}
    FlatTube::~FlatTube() = default;

    Nui::ElementRenderer FlatTube::operator()()
    {
        using namespace Nui::Attributes;
        using Nui::Elements::div;

        return div{
            class_ = "hero__flat-tube"
        }(Nui::observe(impl_->outline),
            [](std::optional<Tube::Outline> const& outline) -> Nui::ElementRenderer
            {
                return outline ? drawing(*outline) : Nui::ElementRenderer{Nui::nil()};
            });
    }

    void FlatTube::draw(Tube::Outline const& outline)
    {
        impl_->outline = outline;
    }
}
