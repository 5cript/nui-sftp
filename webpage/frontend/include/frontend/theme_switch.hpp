#pragma once

#include <nui/event_system/observed_value.hpp>
#include <nui/frontend/element_renderer.hpp>

#include <memory>

namespace NuiSftpPage
{
    /**
     * @brief Button that switches between the light and the dark theme.
     *
     * The page follows the system until the visitor picks the other theme. That pick is remembered, and forgotten
     * again when the visitor goes back to what the system says.
     */
    class ThemeSwitch
    {
      public:
        ThemeSwitch();
        ~ThemeSwitch();
        ThemeSwitch(ThemeSwitch const&) = delete;
        ThemeSwitch& operator=(ThemeSwitch const&) = delete;
        ThemeSwitch(ThemeSwitch&&);
        ThemeSwitch& operator=(ThemeSwitch&&);

        Nui::ElementRenderer operator()();

        /**
         * @brief Whether the page is dark right now. Lives as long as the switch, also after it was moved.
         */
        Nui::Observed<bool>& isDark();

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };
}
