#pragma once

#include <nui/frontend/element_renderer.hpp>

#include <memory>
#include <string>

namespace NuiSftpPage
{
    /**
     * @brief Shows one screenshot large, in a modal dialog.
     */
    class ScreenshotViewer
    {
      public:
        ScreenshotViewer();
        ~ScreenshotViewer();
        ScreenshotViewer(ScreenshotViewer const&) = delete;
        ScreenshotViewer& operator=(ScreenshotViewer const&) = delete;
        ScreenshotViewer(ScreenshotViewer&&);
        ScreenshotViewer& operator=(ScreenshotViewer&&);

        /**
         * @brief Opens the dialog, it has to be rendered.
         *
         * @param name The scene, see screenshot().
         * @param description The text alternative, also shown below the picture.
         */
        void open(std::string const& name, std::string const& description);

        Nui::ElementRenderer operator()();

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };
}
