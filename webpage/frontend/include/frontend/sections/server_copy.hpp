#pragma once

#include <nui/frontend/element_renderer.hpp>

#include <memory>

namespace NuiSftpPage::Sections
{
    /**
     * @brief Copies within a server next to the way through the local computer, with sliders for the conditions.
     */
    class ServerCopy
    {
      public:
        ServerCopy();
        ~ServerCopy();
        ServerCopy(ServerCopy const&) = delete;
        ServerCopy& operator=(ServerCopy const&) = delete;
        ServerCopy(ServerCopy&&);
        ServerCopy& operator=(ServerCopy&&);

        Nui::ElementRenderer operator()();

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };
}
