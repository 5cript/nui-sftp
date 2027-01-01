#pragma once

#include <frontend/opening/app_excerpt.hpp>

#include <memory>

namespace NuiSftpPage::Opening
{
    /**
     * @brief The file explorer of the app. Files can be selected and folders opened, nothing else.
     */
    class ExplorerExcerpt : public AppExcerpt
    {
      public:
        ExplorerExcerpt();
        ~ExplorerExcerpt() override;

        Nui::ElementRenderer operator()() override;
        void setRunning(bool isRunning) override;

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };
}
