#pragma once

#include <nui/frontend/element_renderer.hpp>

#include <memory>

namespace NuiSftpPage
{
    /**
     * @brief Top-level page composition: nav, hero, sections, footer.
     */
    class PageFrame
    {
      public:
        PageFrame();
        ~PageFrame();
        PageFrame(PageFrame const&) = delete;
        PageFrame& operator=(PageFrame const&) = delete;
        PageFrame(PageFrame&&);
        PageFrame& operator=(PageFrame&&);

        Nui::ElementRenderer render();

        /**
         * @brief Starts what needs its elements in the document. Called once, after the page was rendered.
         */
        void start();

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };
}
