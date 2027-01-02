#pragma once

#include <frontend/opening/app_excerpt.hpp>

#include <memory>

namespace NuiSftpPage::Opening
{
    /**
     * @brief The terminal of the app. Each click on it types the next one of a few commands.
     */
    class TerminalExcerpt : public AppExcerpt
    {
      public:
        TerminalExcerpt();
        ~TerminalExcerpt() override;

        Nui::ElementRenderer operator()() override;
        void setRunning(bool isRunning) override;

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };
}
