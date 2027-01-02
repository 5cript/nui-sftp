#pragma once

#include <string_view>

namespace CloseTab
{
    /**
     * @brief A key press, as its keydown event tells it.
     */
    struct KeyPress
    {
        std::string_view key{};
        bool control{false};
        bool meta{false};
        bool shift{false};
        bool alt{false};
        /**
         * @brief Whether the key is held and the press is one of its repeats.
         */
        bool repeat{false};
    };

    /**
     * @brief Whether the page runs on macOS, told by its user agent the way Monaco tells Cmd from Ctrl.
     */
    bool isMacOsUserAgent(std::string_view userAgent);

    /**
     * @brief Whether @p press closes the current tab of the dock: Ctrl+W, Cmd+W on macOS, no other modifier, and
     *        not a repeat of a held key, so holding it closes one tab.
     *
     * @param macOs Whether the page runs on macOS.
     */
    bool isCloseTabPress(KeyPress const& press, bool macOs);

    /**
     * @brief Whether @p press types into what has the focus: no Ctrl, Cmd or Alt held and not a modifier key itself.
     *        Typing marks the tab area it goes to as the one the user works in.
     */
    bool isTypingPress(KeyPress const& press);

    /**
     * @brief Whether the shortcut closes a dock tab: every tab with a × except the terminals, whose shell keeps the
     *        key.
     *
     * @param layoutId The layout id of the tab's widget, such as "document:<id>", "terminal" or "local-shell:bash".
     * @param closable Whether the tab has a ×.
     */
    bool closableByShortcut(std::string_view layoutId, bool closable);
}
