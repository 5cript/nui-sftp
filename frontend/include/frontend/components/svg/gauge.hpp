#pragma once

#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/svg.hpp>

namespace Components::Svg
{
    /**
     * @brief A dial with a needle, for a rate that is held back.
     */
    inline Nui::ElementRenderer gauge()
    {
        namespace svg = Nui::Elements::Svg;
        namespace svga = Nui::Attributes::Svg;

        // clang-format off
        return svg::svg {
            svga::viewBox = "0 0 24 24",
            svga::fill = "none",
        }(
            svg::path {
                svga::d = "M5 18a8.5 8.5 0 1 1 14 0M12 14l4-5",
                svga::stroke = "currentColor",
                svga::strokeWidth = "2",
                svga::strokeLinecap = "round",
                svga::strokeLinejoin = "round"
            }()
        );
        // clang-format on
    }
}
