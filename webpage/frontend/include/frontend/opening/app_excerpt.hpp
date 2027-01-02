#pragma once

#include <nui/frontend/element_renderer.hpp>

namespace NuiSftpPage::Opening
{
    /**
     * @brief A small part of the app, redrawn, that answers to a few clicks.
     */
    class AppExcerpt
    {
      public:
        AppExcerpt() = default;
        virtual ~AppExcerpt() = default;
        AppExcerpt(AppExcerpt const&) = delete;
        AppExcerpt& operator=(AppExcerpt const&) = delete;
        AppExcerpt(AppExcerpt&&) = delete;
        AppExcerpt& operator=(AppExcerpt&&) = delete;

        virtual Nui::ElementRenderer operator()() = 0;

        /**
         * @brief Lets it move by itself. That is only the case while it stays in front of the viewer, and never when
         * less motion is asked for.
         */
        virtual void setRunning(bool isRunning) = 0;
    };
}
