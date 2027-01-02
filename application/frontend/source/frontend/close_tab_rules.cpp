#include <frontend/close_tab_rules.hpp>

#include <algorithm>
#include <array>

namespace CloseTab
{
    namespace
    {
        constexpr std::string_view terminalLayoutId = "terminal";
        constexpr std::string_view localShellLayoutPrefix = "local-shell:";
        constexpr std::array<std::string_view, 7>
            modifierKeys{"Shift", "Control", "Alt", "AltGraph", "Meta", "CapsLock", "Fn"};
    }

    bool isMacOsUserAgent(std::string_view userAgent)
    {
        return userAgent.contains("Macintosh");
    }

    bool isCloseTabPress(KeyPress const& press, bool macOs)
    {
        if (press.key != "w" && press.key != "W")
            return false;
        if (press.shift || press.alt || press.repeat)
            return false;
        if (macOs)
            return press.meta && !press.control;
        return press.control && !press.meta;
    }

    bool isTypingPress(KeyPress const& press)
    {
        if (press.control || press.meta || press.alt)
            return false;
        return !std::ranges::contains(modifierKeys, press.key);
    }

    bool closableByShortcut(std::string_view layoutId, bool closable)
    {
        if (!closable || layoutId.empty())
            return false;
        return layoutId != terminalLayoutId && !layoutId.starts_with(localShellLayoutPrefix);
    }
}
