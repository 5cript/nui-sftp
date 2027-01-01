#pragma once

#include <nui/event_system/observed_value.hpp>
#include <nui/frontend/element_renderer.hpp>

#include <string>
#include <vector>

namespace NuiSftpPage
{
    /**
     * @brief A row of buttons, one of them is chosen.
     *
     * @param name What is chosen, for assistive technology.
     * @param options The texts of the buttons.
     * @param selected The index of the chosen one. Has to outlive the element.
     * @param isApproached Becomes true when the pointer or the focus reaches the buttons. Has to outlive the element.
     */
    Nui::ElementRenderer segmented(
        std::string const& name,
        std::vector<std::string> options,
        Nui::Observed<int>& selected,
        Nui::Observed<bool>* isApproached = nullptr
    );
}
