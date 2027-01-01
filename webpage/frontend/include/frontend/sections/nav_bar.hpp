#pragma once

#include <frontend/theme_switch.hpp>

#include <nui/frontend/element_renderer.hpp>

#include <memory>

namespace NuiSftpPage::Sections
{
    /**
     * @brief The bar at the top, with the links in a menu on narrow screens.
     *
     * It makes room while an element with the attribute data-needs-screen fills the window.
     */
    class NavBar
    {
      public:
        /**
         * @param themeSwitch Has to outlive the page.
         */
        explicit NavBar(ThemeSwitch& themeSwitch);
        ~NavBar();
        NavBar(NavBar const&) = delete;
        NavBar& operator=(NavBar const&) = delete;
        NavBar(NavBar&&);
        NavBar& operator=(NavBar&&);

        Nui::ElementRenderer operator()();

        /**
         * @brief Starts to watch the page. To be called once it is shown.
         */
        void start();

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };
}
