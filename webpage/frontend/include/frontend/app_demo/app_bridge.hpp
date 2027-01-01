#pragma once

#include <frontend/app_demo/world.hpp>

#include <nui/frontend/val.hpp>

#include <functional>
#include <memory>
#include <string>

namespace NuiSftpPage::AppDemo
{
    /**
     * @brief Connects the frontend of the app in an iframe with the simulated backend.
     */
    class AppBridge
    {
      public:
        /** @brief How the app looks when it starts, see SimulatedBackend::Environment. */
        struct Appearance
        {
            bool isDark{true};
            double explorerShare{0.6};
        };

        struct Callbacks
        {
            std::function<void(Milestone)> reached{};
        };

        /**
         * @param frame The iframe, its document is loaded.
         * @param languages The texts of the app, see SimulatedBackend::Environment.
         */
        AppBridge(Nui::val frame, std::string languages, Appearance const& appearance, Callbacks callbacks);
        ~AppBridge();
        AppBridge(AppBridge const&) = delete;
        AppBridge& operator=(AppBridge const&) = delete;
        AppBridge(AppBridge&&) = delete;
        AppBridge& operator=(AppBridge&&) = delete;

        /** @brief A program runs in a terminal, or a line was begun in it. */
        bool isTerminalBusy() const;

      private:
        struct Implementation;
        std::shared_ptr<Implementation> impl_;
    };
}
