#pragma once

#include <nui/frontend/api/keyboard_event.hpp>

#include <functional>

namespace Components
{
    /**
     * @brief What a widget floating over the Hex view tells the view.
     */
    struct HexWidgetEvents
    {
        /** @brief Called when the widget opens, closes, changes its height or what it marks. */
        std::function<void()> onChange{};
        /** @brief Called when the widget closes by Escape or its button, to give the focus back. */
        std::function<void()> onClose{};
        /**
         * @brief Gets the keys of the widget's field first, for the editor's keys there (Ctrl+S, Ctrl+F, Ctrl+G, F3).
         *        True when it took the key.
         */
        std::function<bool(Nui::WebApi::KeyboardEvent const&)> onKey{};
    };
}
