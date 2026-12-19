#include <frontend/close_tab_shortcut.hpp>
#include <frontend/close_tab_rules.hpp>

#include <nui/frontend/api/keyboard_event.hpp>
#include <nui/frontend/utility/functions.hpp>
#include <nui/frontend/val.hpp>

#include <string>
#include <utility>

using namespace std::string_literals;

struct CloseTabShortcut::Implementation
{
    std::function<std::optional<std::string>()> activePanelId;
    bool macOs;
    Nui::val keyDownListener{};

    explicit Implementation(std::function<std::optional<std::string>()> activePanelId)
        : activePanelId{std::move(activePanelId)}
        , macOs{CloseTab::isMacOsUserAgent(Nui::val::global("navigator")["userAgent"].as<std::string>())}
    {
        keyDownListener = Nui::bind(
            [this](Nui::val event)
            {
                keyDown(Nui::WebApi::KeyboardEvent{std::move(event)});
            },
            std::placeholders::_1
        );
        Nui::val::global("window").call<void>("addEventListener", "keydown"s, keyDownListener, true);
    }

    ~Implementation()
    {
        Nui::val::global("window").call<void>("removeEventListener", "keydown"s, keyDownListener, true);
    }
    Implementation(Implementation const&) = delete;
    Implementation(Implementation&&) = delete;
    Implementation& operator=(Implementation const&) = delete;
    Implementation& operator=(Implementation&&) = delete;

    /**
     * @brief Closes the current tab on the shortcut, before what has the focus sees the key. Lumino keeps the focus
     *        where it was when a tab is pressed, so the tab area the user works in decides, not the focus. A shortcut
     *        that closes nothing goes on to the focus, a terminal's shell gets it.
     */
    void keyDown(Nui::WebApi::KeyboardEvent const& event) const
    {
        if (event.isComposing())
            return;
        const auto key = event.key();
        const auto press = CloseTab::KeyPress{
            .key = key,
            .control = event.ctrlKey(),
            .meta = event.metaKey(),
            .shift = event.shiftKey(),
            .alt = event.altKey(),
            .repeat = event.repeat(),
        };
        auto manager = Nui::val::global("contentPanelManager");
        if (CloseTab::isTypingPress(press))
            return manager.call<void>("noteTypingIn", event.target());
        if (!CloseTab::isCloseTabPress(press, macOs))
            return;
        const auto panelId = activePanelId();
        if (!panelId)
            return;
        const auto tab = manager.call<Nui::val>("currentTab", *panelId);
        if (tab.isUndefined() || tab.isNull())
            return;
        if (!CloseTab::closableByShortcut(tab["layoutId"].as<std::string>(), tab["closable"].as<bool>()))
            return;
        event.preventDefault();
        event.stopPropagation();
        manager.call<bool>("closeCurrentTab", *panelId);
    }
};

CloseTabShortcut::CloseTabShortcut(std::function<std::optional<std::string>()> activePanelId)
    : impl_{std::make_unique<Implementation>(std::move(activePanelId))}
{}
CloseTabShortcut::~CloseTabShortcut() = default;
CloseTabShortcut::CloseTabShortcut(CloseTabShortcut&&) = default;
CloseTabShortcut& CloseTabShortcut::operator=(CloseTabShortcut&&) = default;
