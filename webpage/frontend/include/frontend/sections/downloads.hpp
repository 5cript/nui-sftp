#pragma once

#include <nui/frontend/element_renderer.hpp>

#include <memory>

namespace NuiSftpPage::Sections
{
    /**
     * @brief The packages for every platform, starting with the one the visitor uses.
     */
    class Downloads
    {
      public:
        Downloads();
        ~Downloads();
        Downloads(Downloads const&) = delete;
        Downloads& operator=(Downloads const&) = delete;
        Downloads(Downloads&&);
        Downloads& operator=(Downloads&&);

        Nui::ElementRenderer operator()();

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };
}
