#include <frontend/dialog/dialog_keys.hpp>
#include <frontend/dialog/dialog_key_rules.hpp>
#include <utility/language.hpp>

#include <nui/frontend/api/keyboard_event.hpp>
#include <nui/frontend/api/timer.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/utility/functions.hpp>
#include <nui/frontend/val.hpp>

#include <fmt/format.h>

#include <array>
#include <cstdint>
#include <utility>

using namespace std::string_literals;

namespace
{
    using Button = DialogKeys::Button;

    /** @brief The border in confirm_dialog.css takes as long. */
    constexpr std::int32_t holdMilliseconds = 500;
    constexpr double runBackRate = -4.0;

    constexpr std::array<std::pair<Button, char const*>, 6> buttonSuffixes{{
        {Button::Ok, "ok"},
        {Button::Cancel, "cancel"},
        {Button::Yes, "yes"},
        {Button::No, "no"},
        {Button::All, "all"},
        {Button::None, "none"},
    }};

    Nui::val elementById(std::string const& elementId)
    {
        return Nui::val::global("document").call<Nui::val>("getElementById", elementId);
    }

    bool isTypingFocused()
    {
        auto manager = Nui::val::global("contentPanelManager");
        return !manager.isUndefined() && manager.call<bool>("isTypingFocused");
    }

    void swallow(Nui::WebApi::KeyboardEvent const& event)
    {
        event.preventDefault();
        event.stopPropagation();
    }

    std::string nameOf(std::string const& key)
    {
        if (key == " ")
            return language->get("confirmDialog", "spaceKey");
        if (key == "Escape")
            return "Esc";
        return key;
    }

    /**
     * @brief The physical key, or the key itself where the event does not tell it.
     */
    std::string codeOf(Nui::WebApi::KeyboardEvent const& event)
    {
        auto code = event.code();
        return code.empty() ? event.key() : code;
    }
}

struct DialogKeys::Implementation : public std::enable_shared_from_this<Implementation>
{
    std::string dialogId;
    std::function<void(std::optional<Button>)> close;
    DialogKeyRules::Rules rules{};
    std::optional<Button> escapeButton{};
    Nui::Observed<std::string> hint{};
    /** @brief The button whose border runs. */
    Nui::val heldButton{Nui::val::null()};
    /** @brief Counts the holds, the timer of an earlier one does nothing. */
    std::uint64_t hold{0u};
    Nui::TimerHandle holdTimer{};
    Nui::val keyDownListener{};
    Nui::val keyUpListener{};
    Nui::val blurListener{};
    Nui::val focusListener{};

    Implementation(std::string dialogId, std::function<void(std::optional<Button>)> close)
        : dialogId{std::move(dialogId)}
        , close{std::move(close)}
    {
        keyDownListener = Nui::bind(
            [this](Nui::val event)
            {
                keyDown(Nui::WebApi::KeyboardEvent{std::move(event)});
            },
            std::placeholders::_1
        );
        keyUpListener = Nui::bind(
            [this](Nui::val event)
            {
                keyUp(Nui::WebApi::KeyboardEvent{std::move(event)});
            },
            std::placeholders::_1
        );
        blurListener = Nui::bind(
            [this](Nui::val event)
            {
                // The blur of an element in the page passes here too.
                if (event["target"].strictlyEquals(Nui::val::global("window")))
                    apply(rules.focusLost());
            },
            std::placeholders::_1
        );
        focusListener = Nui::bind(
            [this](Nui::val)
            {
                showHint();
            },
            std::placeholders::_1
        );
        listen("addEventListener");
    }

    ~Implementation()
    {
        listen("removeEventListener");
    }
    Implementation(Implementation const&) = delete;
    Implementation(Implementation&&) = delete;
    Implementation& operator=(Implementation const&) = delete;
    Implementation& operator=(Implementation&&) = delete;

    void listen(char const* method) const
    {
        auto window = Nui::val::global("window");
        window.call<void>(method, "keydown"s, keyDownListener, true);
        window.call<void>(method, "keyup"s, keyUpListener, true);
        window.call<void>(method, "blur"s, blurListener, true);
        window.call<void>(method, "focusin"s, focusListener, true);
    }

    std::string idOf(Button button) const
    {
        for (auto const& [candidate, suffix] : buttonSuffixes)
        {
            if (candidate == button)
                return fmt::format("{}_{}", dialogId, suffix);
        }
        return {};
    }

    std::optional<Button> focusedButton() const
    {
        const auto focusedId = Nui::val::global("document")["activeElement"]["id"];
        if (!focusedId.isString())
            return std::nullopt;
        for (auto const& [button, suffix] : buttonSuffixes)
        {
            if (focusedId.as<std::string>() == fmt::format("{}_{}", dialogId, suffix))
                return button;
        }
        return std::nullopt;
    }

    /**
     * @brief Whether the keys go to the dialog, not to another one on top of it.
     */
    bool hasFocus() const
    {
        const auto active = Nui::val::global("document")["activeElement"];
        const auto dialog = elementById(dialogId);
        if (active.isNull() || dialog.isNull())
            return false;
        return dialog.call<bool>("contains", active) || active.strictlyEquals(Nui::val::global("document")["body"]);
    }

    void keyDown(Nui::WebApi::KeyboardEvent const& event)
    {
        if (event.isComposing() || (rules.isOpen() && !hasFocus()))
            return;
        const auto button = event.key() == "Escape" ? escapeButton : focusedButton();
        const auto reaction = rules.down({
            .code = codeOf(event),
            .key = event.key(),
            .isRepeat = event.repeat(),
            .isOnButton = focusedButton().has_value(),
        });
        if (reaction.swallows)
            swallow(event);
        if (reaction.action == DialogKeyRules::Action::StartHold && button)
            return startHold(*button, event.key());
        apply(reaction);
    }

    void keyUp(Nui::WebApi::KeyboardEvent const& event)
    {
        const auto reaction = rules.up(codeOf(event));
        if (reaction.swallows)
            swallow(event);
        apply(reaction);
    }

    void apply(DialogKeyRules::Reaction const& reaction)
    {
        if (reaction.action == DialogKeyRules::Action::EndHold)
            endHold();
        if (reaction.action == DialogKeyRules::Action::CloseByEscape)
            close(std::nullopt);
    }

    void startHold(Button button, std::string const& key)
    {
        endHold();
        heldButton = elementById(idOf(button));
        if (!heldButton.isNull())
        {
            // Asking for the width in between starts the border anew.
            heldButton.call<void>("removeAttribute", "data-hold"s);
            [[maybe_unused]] const auto width = heldButton["offsetWidth"].as<int>();
            heldButton.call<void>("setAttribute", "data-hold"s, ""s);
        }
        showHint(button, key);

        const auto thisHold = ++hold;
        const auto closesWith = key == "Escape" ? std::nullopt : std::optional{button};
        Nui::setTimeout(
            holdMilliseconds,
            [weak = weak_from_this(), thisHold, closesWith]()
            {
                const auto self = weak.lock();
                if (self && self->hold == thisHold)
                    self->close(closesWith);
            },
            [weak = weak_from_this(), thisHold](Nui::TimerHandle handle)
            {
                const auto self = weak.lock();
                if (self && self->hold == thisHold)
                    self->holdTimer = std::move(handle);
            }
        );
    }

    /**
     * @brief The border runs back.
     */
    void endHold()
    {
        ++hold;
        holdTimer.stop();
        if (heldButton.isNull())
            return;
        auto options = Nui::val::object();
        options.set("subtree", true);
        bool runsBack = false;
        const auto animations = heldButton.call<Nui::val>("getAnimations", options);
        for (int index = 0; index < animations["length"].as<int>(); ++index)
        {
            auto animation = animations[index];
            const auto name = animation["animationName"];
            if (name.isString() && name.as<std::string>() == "dialog-hold-run")
            {
                animation.call<void>("updatePlaybackRate", runBackRate);
                runsBack = true;
            }
        }
        // The still border of reduced motion.
        if (!runsBack)
            heldButton.call<void>("removeAttribute", "data-hold"s);
        heldButton = Nui::val::null();
    }

    void dropHold()
    {
        ++hold;
        holdTimer.stop();
        if (!heldButton.isNull())
            heldButton.call<void>("removeAttribute", "data-hold"s);
        heldButton = Nui::val::null();
    }

    void showHint()
    {
        if (!rules.isOpen())
            return;
        const auto button = focusedButton();
        if (!button || !rules.mustHold())
            return setHint({});
        showHint(*button, "Enter");
    }

    void showHint(Button button, std::string const& key)
    {
        const auto keyName = nameOf(key);
        if (isOnlyButton(button))
        {
            return setHint(fmt::format(fmt::runtime(language->get("confirmDialog", "holdToClose")), keyName));
        }
        const auto element = elementById(idOf(button));
        if (element.isNull())
            return setHint({});
        setHint(
            fmt::format(
                fmt::runtime(language->get("confirmDialog", "holdToChoose")),
                keyName,
                element["textContent"].as<std::string>()
            )
        );
    }

    bool isOnlyButton(Button button) const
    {
        for (auto const& [candidate, suffix] : buttonSuffixes)
        {
            if (candidate != button && !elementById(idOf(candidate)).isNull())
                return false;
        }
        return true;
    }

    void setHint(std::string text)
    {
        if (hint.value() == text)
            return;
        hint = std::move(text);
        Nui::globalEventContext.executeActiveEventsImmediately();
    }
};

DialogKeys::DialogKeys(std::string dialogId, std::function<void(std::optional<Button>)> close)
    : impl_{std::make_shared<Implementation>(std::move(dialogId), std::move(close))}
{}
DialogKeys::~DialogKeys() = default;

void DialogKeys::opens(std::optional<Button> escapeButton)
{
    impl_->dropHold();
    const bool mustHold = impl_->rules.isOpen() ? impl_->rules.mustHold() : isTypingFocused();
    impl_->escapeButton = escapeButton;
    impl_->rules.opened(mustHold, escapeButton.has_value());
    impl_->hint = std::string{};
}

void DialogKeys::closed()
{
    impl_->rules.closed();
    impl_->dropHold();
}

Nui::ElementRenderer DialogKeys::hint()
{
    using namespace Nui::Attributes;
    using namespace Nui::Attributes::Literals;
    using Nui::Elements::div;

    return div{
        class_ = "confirm-dialog-hold",
        "aria-live"_attr = "polite",
    }(impl_->hint);
}
