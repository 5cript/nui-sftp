#pragma once

#include <nui/event_system/observed_value.hpp>
#include <nui/frontend/element_renderer.hpp>

#include <memory>

namespace NuiSftpPage::Sections
{
    /**
     * @brief Where the source is, next to the tube as the turning logo.
     */
    class OpenSource
    {
      public:
        /**
         * @param isDark The theme of the page. Has to outlive this object.
         */
        explicit OpenSource(Nui::Observed<bool>& isDark);
        ~OpenSource();
        OpenSource(OpenSource const&) = delete;
        OpenSource& operator=(OpenSource const&) = delete;
        OpenSource(OpenSource&&) = delete;
        OpenSource& operator=(OpenSource&&) = delete;

        Nui::ElementRenderer operator()();

        /**
         * @brief Starts the logo. The section has to be in the document.
         */
        void start();

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };
}
