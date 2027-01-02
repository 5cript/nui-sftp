#pragma once

#include <nui/event_system/observed_value.hpp>
#include <nui/frontend/element_renderer.hpp>

#include <memory>

namespace NuiSftpPage::Sections
{
    /**
     * @brief "A session, step by step": the frontend of the app in a frame, with a list of steps that are checked off
     *        once the simulated server saw them. Narrow windows get a picture of every step instead.
     */
    class Walkthrough
    {
      public:
        /**
         * @param isDark The theme of the page, the app follows it. Outlives the section.
         */
        explicit Walkthrough(Nui::Observed<bool> const& isDark);
        ~Walkthrough();
        Walkthrough(Walkthrough const&) = delete;
        Walkthrough(Walkthrough&&) = delete;
        Walkthrough& operator=(Walkthrough const&) = delete;
        Walkthrough& operator=(Walkthrough&&) = delete;

        Nui::ElementRenderer operator()();

        /** @brief Gives the window its size once the section is in the page, so that nothing below moves later. */
        void start();

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };
}
