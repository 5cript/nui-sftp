#pragma once

#include <frontend/opening/app_excerpt.hpp>

#include <memory>

namespace NuiSftpPage::Opening
{
    /**
     * @brief The command snippets of the app above a terminal, in which they run.
     */
    class SnippetsExcerpt : public AppExcerpt
    {
      public:
        SnippetsExcerpt();
        ~SnippetsExcerpt() override;

        Nui::ElementRenderer operator()() override;
        void setRunning(bool isRunning) override;

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };
}
