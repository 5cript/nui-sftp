#include <frontend/segmented.hpp>

#include <nui/event_system/observed_value_combinator.hpp>
#include <nui/event_system/range.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>

#include <utility>

namespace NuiSftpPage
{
    Nui::ElementRenderer segmented(
        std::string const& name,
        std::vector<std::string> options,
        Nui::Observed<int>& selected,
        Nui::Observed<bool>* isApproached
    )
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;

        auto const approach = [isApproached]()
        {
            if (isApproached != nullptr)
                isApproached->assignChecked(true);
        };

        return div{
            class_ = "segmented",
            role = "group",
            "aria-label"_attr = name,
            "pointerenter"_event = approach,
            "focusin"_event = approach,
        }(Nui::range(std::move(options)),
            [&selected, approach](long long position, std::string const& option) -> Nui::ElementRenderer
            {
                auto const index = static_cast<int>(position);
                return button{
                    class_ = "segmented__option",
                    type = "button",
                    "aria-pressed"_attr = Nui::observe(selected).generate(
                        [index](int current) -> std::string
                        {
                            return current == index ? "true" : "false";
                        }
                    ),
                    onClick = [&selected, approach, index]()
                    {
                        // A screen reader clicks without a pointer.
                        approach();
                        selected = index;
                    },
                }(option);
            });
    }
}
