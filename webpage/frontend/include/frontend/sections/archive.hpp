#pragma once

#include <nui/frontend/element_renderer.hpp>

#include <memory>
namespace NuiSftpPage::Sections
{
    /**
     * @brief Transfers as an archive, with the format to choose.
     */
    class Archive
    {
      public:
        Archive();
        ~Archive();
        Archive(Archive const&) = delete;
        Archive& operator=(Archive const&) = delete;
        Archive(Archive&&);
        Archive& operator=(Archive&&);

        Nui::ElementRenderer operator()();

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };
}
