#pragma once

#include <frontend/opening/app_excerpt.hpp>

#include <memory>

namespace NuiSftpPage::Opening
{
    /**
     * @brief The operation queue of the app with a few transfers that start again once all of them have ended.
     */
    class QueueExcerpt : public AppExcerpt
    {
      public:
        QueueExcerpt();
        ~QueueExcerpt() override;

        Nui::ElementRenderer operator()() override;
        void setRunning(bool isRunning) override;

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };
}
