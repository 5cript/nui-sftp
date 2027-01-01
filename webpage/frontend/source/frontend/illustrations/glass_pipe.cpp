#include <frontend/illustrations/glass_pipe.hpp>

#include <nui/frontend/attributes.hpp>
#include <nui/frontend/svg_attributes.hpp>
#include <nui/frontend/svg_elements.hpp>

#include <fmt/format.h>

#include <utility>

namespace NuiSftpPage::Illustrations
{
    namespace
    {
        constexpr double shineDistance = 0.74;
        constexpr double smallestBlock = 11.0;
        constexpr double smallestGap = 17.0;
    }

    PipeShape straightPipe(double left, double right, double middle, double radius)
    {
        auto const shineHeight = middle - radius * shineDistance;
        return {
            .outline = fmt::format(
                "M{} {}H{}A{} {} 0 0 1 {} {}H{}A{} {} 0 0 1 {} {}Z",
                left + radius,
                middle - radius,
                right - radius,
                radius,
                radius,
                right - radius,
                middle + radius,
                left + radius,
                radius,
                radius,
                left + radius,
                middle - radius
            ),
            .shine = fmt::format("M{} {}H{}", left + radius, shineHeight, right - radius),
        };
    }

    PipeShape archPipe(ArchMeasures const& measures)
    {
        auto const [left, right, top, bottom, bend, radius] = measures;
        auto const outer = bend + radius;
        auto const inner = bend - radius;
        auto const shineBend = bend + radius * shineDistance;
        return {
            .outline = fmt::format(
                "M{} {}V{}A{} {} 0 0 1 {} {}H{}A{} {} 0 0 1 {} {}V{}"
                "A{} {} 0 0 1 {} {}V{}A{} {} 0 0 0 {} {}H{}A{} {} 0 0 0 {} {}V{}A{} {} 0 0 1 {} {}Z",
                left - radius,
                bottom,
                top + bend,
                outer,
                outer,
                left + bend,
                top - radius,
                right - bend,
                outer,
                outer,
                right + radius,
                top + bend,
                bottom,
                radius,
                radius,
                right - radius,
                bottom,
                top + bend,
                inner,
                inner,
                right - bend,
                top + radius,
                left + bend,
                inner,
                inner,
                left + radius,
                top + bend,
                bottom,
                radius,
                radius,
                left - radius,
                bottom
            ),
            .shine = fmt::format(
                "M{} {}V{}A{} {} 0 0 1 {} {}H{}A{} {} 0 0 1 {} {}V{}",
                left - radius * shineDistance,
                bottom,
                top + bend,
                shineBend,
                shineBend,
                left + bend,
                top - radius * shineDistance,
                right - bend,
                shineBend,
                shineBend,
                right + radius * shineDistance,
                top + bend,
                bottom
            ),
        };
    }

    std::string archLine(ArchMeasures const& measures, double excess)
    {
        auto const [left, right, top, bottom, bend, radius] = measures;
        return fmt::format(
            "M{} {}V{}A{} {} 0 0 1 {} {}H{}A{} {} 0 0 1 {} {}V{}",
            left,
            bottom + excess,
            top + bend,
            bend,
            bend,
            left + bend,
            top,
            right - bend,
            bend,
            bend,
            right,
            top + bend,
            bottom + excess
        );
    }

    Nui::ElementRenderer pipeGradient(
        std::string const& id,
        double left,
        double right,
        std::string const& first,
        std::string const& middle,
        std::string const& last
    )
    {
        namespace SvgElements = Nui::Elements::Svg;
        namespace SvgAttributes = Nui::Attributes::Svg;
        using namespace Nui::Attributes;

        auto const stop = [](char const* offset, std::string const& side)
        {
            return SvgElements::stop{
                "offset"_attr = offset,
                SvgAttributes::class_ = fmt::format("glass-pipe__stop glass-pipe__stop--{}", side),
            }();
        };

        return SvgElements::linearGradient{
            SvgAttributes::id = id,
            "gradientUnits"_attr = "userSpaceOnUse",
            "x1"_attr = fmt::to_string(left),
            "x2"_attr = fmt::to_string(right),
            "y1"_attr = "0",
            "y2"_attr = "0",
        }(stop("0.08", first), stop("0.5", middle), stop("0.92", last));
    }

    Nui::ElementRenderer pipeGlass(PipeShape const& shape, std::string const& gradient)
    {
        namespace SvgElements = Nui::Elements::Svg;
        namespace SvgAttributes = Nui::Attributes::Svg;

        return SvgElements::g{SvgAttributes::class_ = "glass-pipe"}(
            SvgElements::path{
                SvgAttributes::class_ = "glass-pipe__body",
                SvgAttributes::d = shape.outline,
                SvgAttributes::fill = fmt::format("url(#{})", gradient),
                SvgAttributes::stroke = fmt::format("url(#{})", gradient),
            }(),
            SvgElements::path{SvgAttributes::class_ = "glass-pipe__shine", SvgAttributes::d = shape.shine}()
        );
    }

    Nui::ElementRenderer pipeFlow(std::string const& line, std::vector<Nui::Attribute> attributes)
    {
        attributes.push_back(Nui::Attributes::Svg::d = line);
        return Nui::Elements::Svg::path{std::move(attributes)}();
    }

    std::string flowStyle(double speed)
    {
        auto const block = smallestBlock + speed * 0.055;
        auto const gap = smallestGap + speed * 0.1;
        return fmt::format("--block: {:.1f}px; --gap: {:.1f}px; --round: {:.2f}s;", block, gap, (block + gap) / speed);
    }

    Nui::ElementRenderer
    pipeChunks(std::string const& line, ChunkMeasures const& measures, std::vector<Nui::Attribute> attributes)
    {
        namespace SvgElements = Nui::Elements::Svg;
        namespace SvgAttributes = Nui::Attributes::Svg;
        using namespace Nui::Attributes;

        std::vector<Nui::ElementRenderer> chunks;
        for (int index = 0; index < measures.count; ++index)
        {
            chunks.push_back(
                SvgElements::rect{
                    SvgAttributes::class_ = "pipe-chunk",
                    SvgAttributes::x = fmt::to_string(-measures.length / 2.0),
                    SvgAttributes::y = fmt::to_string(-measures.height / 2.0),
                    SvgAttributes::width = fmt::to_string(measures.length),
                    SvgAttributes::height = fmt::to_string(measures.height),
                    SvgAttributes::rx = "2",
                    style = fmt::format(
                        "offset-path: path('{}'); --head-start: {:.4f};",
                        line,
                        static_cast<double>(index) / measures.count
                    ),
                }()
            );
        }
        return SvgElements::g{std::move(attributes)}(std::move(chunks));
    }
}
