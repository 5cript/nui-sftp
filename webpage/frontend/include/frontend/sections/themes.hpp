#pragma once

#include <nui/frontend/element_renderer.hpp>

#include <memory>

namespace NuiSftpPage::Sections
{
    /**
     * @brief The themes of the app, the dark and the light mode of each in one picture with a movable border.
     */
    class Themes
    {
      public:
        Themes();
        ~Themes();
        Themes(Themes const&) = delete;
        Themes& operator=(Themes const&) = delete;
        Themes(Themes&&);
        Themes& operator=(Themes&&);

        Nui::ElementRenderer operator()();

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };
}
