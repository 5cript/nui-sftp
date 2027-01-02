#pragma once

#include <nui/event_system/observed_value.hpp>
#include <nui/frontend/element_renderer.hpp>

#include <memory>

namespace NuiSftpPage::Tube
{
    /**
     * @brief The tube as the logo of the app, turning slowly on a canvas of its own. Without WebGL it is the flat logo.
     */
    class TurningLogo
    {
      public:
        /**
         * @param isDark The theme of the page. Has to outlive this object.
         */
        explicit TurningLogo(Nui::Observed<bool>& isDark);
        ~TurningLogo();
        TurningLogo(TurningLogo const&) = delete;
        TurningLogo& operator=(TurningLogo const&) = delete;
        TurningLogo(TurningLogo&&);
        TurningLogo& operator=(TurningLogo&&);

        Nui::ElementRenderer operator()();

        /**
         * @brief Waits for the logo to come into view. Nothing is prepared for the graphics card before that.
         */
        void start();

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };
}
