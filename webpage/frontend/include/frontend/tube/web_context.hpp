#pragma once

#include <emscripten/html5.h>

#include <functional>
#include <memory>
#include <string>

namespace NuiSftpPage::Tube
{
    /**
     * @brief A WebGL 2 context with a transparent ground. Destroyed with the object.
     */
    class WebContext
    {
      public:
        struct Callbacks
        {
            std::function<void()> onLost;
            std::function<void()> onRestored;
        };

        /**
         * @param selector Finds the canvas in the document.
         * @return Empty when the browser has no WebGL 2 or the canvas does not exist.
         */
        static std::unique_ptr<WebContext> create(std::string selector, Callbacks callbacks);
        ~WebContext();
        WebContext(WebContext const&) = delete;
        WebContext& operator=(WebContext const&) = delete;
        WebContext(WebContext&&) = delete;
        WebContext& operator=(WebContext&&) = delete;

        /**
         * @brief Directs all calls of OpenGL to this context.
         *
         * @return False while the context is lost.
         */
        bool activate() const;

      private:
        WebContext(EMSCRIPTEN_WEBGL_CONTEXT_HANDLE handle, std::string selector, Callbacks callbacks);

        static bool handleEvent(int eventType, void const* reserved, void* userData);

        EMSCRIPTEN_WEBGL_CONTEXT_HANDLE handle_;
        std::string selector_;
        Callbacks callbacks_;
    };
}
