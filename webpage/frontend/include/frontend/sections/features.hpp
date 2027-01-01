#pragma once

#include <nui/frontend/element_renderer.hpp>

#include <memory>

namespace NuiSftpPage::Sections
{
    /**
     * @brief The feature carousel with a list of all features to jump to.
     */
    class Features
    {
      public:
        Features();
        ~Features();
        Features(Features const&) = delete;
        Features& operator=(Features const&) = delete;
        Features(Features&&);
        Features& operator=(Features&&);

        Nui::ElementRenderer operator()();

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };
}
