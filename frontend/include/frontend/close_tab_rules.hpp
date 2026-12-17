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
    };

    /**
     * @brief Whether the page runs on macOS, told by its user agent the way Monaco tells Cmd from Ctrl.
     */
    bool isMacOsUserAgent(std::string_view userAgent);

    /**
     * @brief Whether @p press closes the current tab of the dock: Ctrl+W, Cmd+W on macOS, no other modifier.
     *
     * @param macOs Whether the page runs on macOS.
     */
    bool isCloseTabPress(KeyPress const& press, bool macOs);

    /**
     * @brief Whether the shortcut closes a dock tab: every tab with a × except the terminals, whose shell keeps the
     *        key.
     *
     * @param layoutId The layout id of the tab's widget, such as "document:<id>", "terminal" or "local-shell:bash".
     * @param closable Whether the tab has a ×.
     */
    bool closableByShortcut(std::string_view layoutId, bool closable);
}
