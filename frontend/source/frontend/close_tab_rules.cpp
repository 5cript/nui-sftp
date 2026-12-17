#include <frontend/close_tab_rules.hpp>

namespace CloseTab
{
    namespace
    {
        constexpr std::string_view terminalLayoutId = "terminal";
        constexpr std::string_view localShellLayoutPrefix = "local-shell:";
    }

    bool isMacOsUserAgent(std::string_view userAgent)
    {
        return userAgent.contains("Macintosh");
    }

    bool isCloseTabPress(KeyPress const& press, bool macOs)
    {
        if (press.key != "w" && press.key != "W")
            return false;
        if (press.shift || press.alt)
            return false;
        if (macOs)
            return press.meta && !press.control;
        return press.control && !press.meta;
    }

    bool closableByShortcut(std::string_view layoutId, bool closable)
    {
        if (!closable || layoutId.empty())
            return false;
        return layoutId != terminalLayoutId && !layoutId.starts_with(localShellLayoutPrefix);
    }
}
