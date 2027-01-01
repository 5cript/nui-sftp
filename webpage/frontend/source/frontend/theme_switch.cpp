#include <frontend/theme_switch.hpp>

#include <frontend/browser.hpp>
#include <frontend/icons.hpp>

#include <nui/event_system/observed_value_combinator.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>

#include <optional>
#include <string>

namespace NuiSftpPage
{
    namespace
    {
        constexpr char const* storageKey = "nui-sftp-theme";

        std::optional<std::string> storedTheme()
        {
            auto const theme = Browser::stored(storageKey);
            if (theme == "light" || theme == "dark")
                return theme;
            return std::nullopt;
        }
    }

    struct ThemeSwitch::Implementation
    {
        std::optional<std::string> picked{storedTheme()};
        Browser::MediaQuery systemIsDark{
            "(prefers-color-scheme: dark)",
            [this](bool matches)
            {
                if (!picked)
                    isDark = matches;
            },
        };
        Nui::Observed<bool> isDark{picked ? *picked == "dark" : systemIsDark.matches()};

        void toggle()
        {
            isDark = !isDark.value();
            picked = isDark.value() == systemIsDark.matches()
                ? std::nullopt
                : std::optional<std::string>{isDark.value() ? "dark" : "light"};
            Browser::applyTheme(picked);
            Browser::store(storageKey, picked);
        }
    };

    ThemeSwitch::ThemeSwitch()
        : impl_{std::make_unique<Implementation>()}
    {}
    ThemeSwitch::~ThemeSwitch() = default;
    ThemeSwitch::ThemeSwitch(ThemeSwitch&&) = default;
    ThemeSwitch& ThemeSwitch::operator=(ThemeSwitch&&) = default;

    Nui::Observed<bool>& ThemeSwitch::isDark()
    {
        return impl_->isDark;
    }

    Nui::ElementRenderer ThemeSwitch::operator()()
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;

        auto const label =
            Nui::observe(impl_->isDark)
                .generate(
                    [](bool isDark) -> std::string
                    {
                        return isDark ? "Use the light theme" : "Use the dark theme";
                    }
                );

        return button{
            class_ = "icon-button",
            type = "button",
            Nui::Attributes::title = label,
            "aria-label"_attr = label,
            onClick =
                [impl = impl_.get()]()
            {
                impl->toggle();
            },
        }(Nui::observe(impl_->isDark),
            [](bool isDark) -> Nui::ElementRenderer
            {
                return icon(isDark ? Icon::Sun : Icon::Moon);
            });
    }
}
