#include <frontend/sections/nav_bar.hpp>

#include <frontend/brand_mark.hpp>
#include <frontend/browser.hpp>
#include <frontend/icons.hpp>
#include <frontend/links.hpp>

#include <nui/event_system/event_context.hpp>
#include <nui/event_system/observed_value.hpp>
#include <nui/event_system/observed_value_combinator.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/elements/fragment.hpp>
#include <nui/frontend/val.hpp>

#include <optional>
#include <string>

namespace NuiSftpPage::Sections
{
    namespace
    {
        constexpr char const* menuId = "nav-menu";
        // The bar ends 76 pixels below the upper edge.
        constexpr double clearOfBar = 130.0;
        // The steps of the walkthrough stay at the upper edge until their section leaves. The bar would cover them.
        constexpr double stepsHaveLeft = 90.0;

        bool isScreenNeeded()
        {
            auto const element =
                Nui::val::global("document").call<Nui::val>("querySelector", std::string{"[data-needs-screen]"});
            if (element.isNull())
                return false;
            auto const box = Browser::boxOf(element);
            return box.height > 0.0 && box.top < clearOfBar && box.bottom() > stepsHaveLeft;
        }

        Nui::ElementRenderer pageLinks()
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;

            return fragment(
#ifdef NUI_SFTP_WEBPAGE_APP
                a{href = "#walkthrough"}("Walkthrough"),
#endif
                a{href = "#server-copy"}("Features"),
                a{href = "#open-source"}("Open source"),
                a{href = Links::documentation}("Documentation")
            );
        }
    }

    struct NavBar::Implementation
    {
        ThemeSwitch* themeSwitch;
        Nui::Observed<bool> isAway{false};
        std::optional<Browser::EventListener> scrolling{};
        std::optional<Browser::EventListener> resizing{};

        void update()
        {
            auto const isNeeded = isScreenNeeded();
            if (isNeeded == isAway.value())
                return;
            isAway = isNeeded;
            Nui::globalEventContext.executeActiveEventsImmediately();
        }
    };

    NavBar::NavBar(ThemeSwitch& themeSwitch)
        : impl_{std::make_unique<Implementation>(&themeSwitch)}
    {}
    NavBar::~NavBar() = default;
    NavBar::NavBar(NavBar&&) = default;
    NavBar& NavBar::operator=(NavBar&&) = default;

    void NavBar::start()
    {
        auto const update = [impl = impl_.get()](Nui::val)
        {
            impl->update();
        };
        auto const window = Nui::val::global("window");
        impl_->scrolling.emplace(window, "scroll", update);
        impl_->resizing.emplace(window, "resize", update);
        impl_->update();
    }

    Nui::ElementRenderer NavBar::operator()()
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;
        using Nui::Elements::span;

        // clang-format off
        return header{
            class_ = Nui::observe(impl_->isAway).generate([](bool isAway) -> std::string {
                return isAway ? "nav glass nav--away" : "nav glass";
            })
        }(
            a{class_ = "nav__brand", href = "#top"}(
                brandMarkSvg(),
                span{}("NuiSftp")
            ),
            nav{class_ = "nav__links", "aria-label"_attr = "Page"}(pageLinks()),
            div{class_ = "nav__tools"}(
                (*impl_->themeSwitch)(),
                a{
                    class_ = "icon-button nav__github",
                    href = Links::repository,
                    Nui::Attributes::title = "GitHub",
                    "aria-label"_attr = "NuiSftp on GitHub"
                }(icon(Icon::Github)),
                a{
                    class_ = "icon-button nav__discord",
                    href = Links::discord,
                    Nui::Attributes::title = "Discord",
                    "aria-label"_attr = "NuiSftp on Discord"
                }(icon(Icon::Discord)),
                button{
                    class_ = "icon-button nav__menu-button",
                    type = "button",
                    "popovertarget"_attr = menuId,
                    "aria-label"_attr = "Menu"
                }(icon(Icon::Menu)),
                a{class_ = "button button--glass nav__download", href = "#download"}("Download")
            ),
            nav{
                class_ = "nav__menu glass",
                id = menuId,
                "popover"_attr = "auto",
                "aria-label"_attr = "Menu",
                // The browser closes a popover on a click outside of it, but not on one of its links.
                onClick = []() {
                    Browser::hidePopover(menuId);
                }
            }(
                a{href = "#download"}("Download"),
                pageLinks(),
                a{href = Links::repository}("GitHub"),
                a{href = Links::discord}("Discord")
            )
        );
        // clang-format on
    }
}
