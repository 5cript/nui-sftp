#include <frontend/tube/web_context.hpp>

#include <utility>

namespace NuiSftpPage::Tube
{
    std::unique_ptr<WebContext> WebContext::create(std::string selector, Callbacks callbacks)
    {
        EmscriptenWebGLContextAttributes attributes;
        emscripten_webgl_init_context_attributes(&attributes);
        attributes.majorVersion = 2;
        attributes.alpha = true;
        attributes.premultipliedAlpha = true;
        attributes.antialias = true;
        attributes.depth = false;
        attributes.stencil = false;
        attributes.powerPreference = EM_WEBGL_POWER_PREFERENCE_HIGH_PERFORMANCE;

        auto const handle = emscripten_webgl_create_context(selector.c_str(), &attributes);
        if (handle <= 0)
            return nullptr;
        return std::unique_ptr<WebContext>{new WebContext{handle, std::move(selector), std::move(callbacks)}};
    }

    WebContext::WebContext(EMSCRIPTEN_WEBGL_CONTEXT_HANDLE handle, std::string selector, Callbacks callbacks)
        : handle_{handle}
        , selector_{std::move(selector)}
        , callbacks_{std::move(callbacks)}
    {
        emscripten_set_webglcontextlost_callback(selector_.c_str(), this, false, &WebContext::handleEvent);
        emscripten_set_webglcontextrestored_callback(selector_.c_str(), this, false, &WebContext::handleEvent);
    }

    WebContext::~WebContext()
    {
        emscripten_set_webglcontextlost_callback(selector_.c_str(), nullptr, false, nullptr);
        emscripten_set_webglcontextrestored_callback(selector_.c_str(), nullptr, false, nullptr);
        emscripten_webgl_destroy_context(handle_);
    }

    bool WebContext::activate() const
    {
        return emscripten_webgl_make_context_current(handle_) == EMSCRIPTEN_RESULT_SUCCESS &&
            !emscripten_is_webgl_context_lost(handle_);
    }

    bool WebContext::handleEvent(int eventType, void const*, void* userData)
    {
        auto const& context = *static_cast<WebContext const*>(userData);
        if (eventType == EMSCRIPTEN_EVENT_WEBGLCONTEXTLOST)
            context.callbacks_.onLost();
        else
            context.callbacks_.onRestored();
        // Prevents the default, without that the browser never brings the context back.
        return true;
    }
}
