#include <frontend/dialog/dialog_key_rules.hpp>

#include <utility>

namespace DialogKeyRules
{
    void Rules::opened(bool mustHold, bool closesOnEscape)
    {
        isOpen_ = true;
        mustHold_ = mustHold;
        closesOnEscape_ = closesOnEscape;
    }

    void Rules::closed()
    {
        isOpen_ = false;
        mustHold_ = false;
        if (held_)
            owned_ = std::exchange(held_, std::nullopt);
    }

    bool Rules::isOpen() const
    {
        return isOpen_;
    }

    bool Rules::mustHold() const
    {
        return mustHold_;
    }

    Reaction Rules::down(KeyDown const& press)
    {
        if (owned_ == press.code)
        {
            if (press.isRepeat)
                return {.swallows = true};
            owned_.reset();
        }
        if (!isOpen_)
            return {};

        const bool isEscape = press.key == "Escape";
        if (!isEscape && (!press.isOnButton || (press.key != "Enter" && press.key != " ")))
            return {.action = std::exchange(held_, std::nullopt) ? Action::EndHold : Action::None};
        if (held_ == press.code)
            return {.swallows = true};
        if (press.isRepeat)
        {
            // It went down before the dialog came.
            owned_ = press.code;
            return {.swallows = true};
        }
        if (isEscape && !closesOnEscape_)
            return {.swallows = true};
        if (mustHold_)
        {
            held_ = press.code;
            return {.action = Action::StartHold, .swallows = true};
        }
        if (isEscape)
        {
            owned_ = press.code;
            return {.action = Action::CloseByEscape, .swallows = true};
        }
        // Enter presses the button when it goes down, Space when it comes up.
        if (press.key == "Enter")
            owned_ = press.code;
        return {};
    }

    Reaction Rules::up(std::string const& code)
    {
        if (owned_ == code)
        {
            owned_.reset();
            return {.swallows = true};
        }
        if (held_ == code)
        {
            held_.reset();
            return {.action = Action::EndHold, .swallows = true};
        }
        return {};
    }

    Reaction Rules::focusLost()
    {
        owned_.reset();
        return {.action = std::exchange(held_, std::nullopt) ? Action::EndHold : Action::None};
    }
}
