#pragma once

#include <frontend/browser.hpp>

#include <nui/frontend/api/resize_observer.hpp>

#include <functional>
#include <memory>
#include <vector>

namespace NuiSftpPage
{
    /**
     * @brief Keeps the place on the page: after a reload, on the way back, for an address with a section, and when the
     *        width of the window changes.
     *
     * The browser cannot do that on its own: it looks for the place while the page is still as short as index.html, and
     * the sections get their height later.
     */
    class ScrollMemory
    {
      public:
        ScrollMemory();
        ~ScrollMemory() = default;
        ScrollMemory(ScrollMemory const&) = delete;
        ScrollMemory(ScrollMemory&&) = delete;
        ScrollMemory& operator=(ScrollMemory const&) = delete;
        ScrollMemory& operator=(ScrollMemory&&) = delete;

        /**
         * @brief Goes to the place of the last visit or to the section in the address.
         */
        void start();

      private:
        /**
         * @brief Goes there now, and again when the page changes its height before somebody scrolls.
         *
         * @param milliseconds How long that is done at most.
         */
        void hold(std::function<void()> goThere, double milliseconds);
        void goAgain();
        void onResize();

        Browser::Place place_{};
        double width_{0.0};
        std::function<void()> goThere_{};
        double heldUntil_{0.0};
        Browser::EventListener leaving_;
        Browser::EventListener goingBack_;
        Browser::EventListener scrolled_;
        Browser::EventListener resized_;
        std::vector<std::unique_ptr<Browser::EventListener>> used_{};
        Nui::WebApi::ResizeObserver heights_;
    };
}
