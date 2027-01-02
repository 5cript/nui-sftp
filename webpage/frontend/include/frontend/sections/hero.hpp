#pragma once

#include <nui/event_system/observed_value.hpp>
#include <nui/frontend/element_renderer.hpp>

#include <memory>

namespace NuiSftpPage::Sections
{
    /**
     * @brief The opening of the page: words, two sides of files, and the tube between them that scrolling rides
     * through.
     *
     * Without WebGL, or when the visitor asks for less motion, the tube stands still and the ride is ordinary content.
     */
    class Hero
    {
      public:
        /**
         * @param isDark The theme of the page. Has to outlive this object.
         */
        explicit Hero(Nui::Observed<bool>& isDark);
        ~Hero();
        Hero(Hero const&) = delete;
        Hero& operator=(Hero const&) = delete;
        Hero(Hero&&) = delete;
        Hero& operator=(Hero&&) = delete;

        Nui::ElementRenderer operator()();

        /**
         * @brief Starts the tube. The section has to be in the document.
         */
        void start();

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };
}
