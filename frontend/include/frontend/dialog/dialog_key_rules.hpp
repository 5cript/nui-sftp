#pragma once

#include <optional>
#include <string>

namespace DialogKeyRules
{
    enum class Action
    {
        None,
        /** @brief The button of the key runs its border, the dialog closes once the key was held long enough. */
        StartHold,
        EndHold,
        CloseByEscape,
    };

    struct Reaction
    {
        Action action{Action::None};
        /** @brief Nothing else gets to see the key. */
        bool swallows{false};
    };

    struct KeyDown
    {
        /** @brief The physical key, two Enter keys are two keys. */
        std::string code{};
        std::string key{};
        bool isRepeat{false};
        /** @brief Whether a button of the dialog has the focus. */
        bool isOnButton{false};
    };

    /**
     * @brief What Enter, Space and Escape do while a dialog is open, and with whom the rest of a press goes that closed
     *        it: never to what gets the focus back.
     */
    class Rules
    {
      public:
        /**
         * @param mustHold A short press does nothing, the user may have typed without reading.
         */
        void opened(bool mustHold, bool closesOnEscape);
        void closed();

        bool isOpen() const;
        bool mustHold() const;

        Reaction down(KeyDown const& press);
        Reaction up(std::string const& code);

        /**
         * @brief The window lost the focus, the releases that follow are not seen.
         */
        Reaction focusLost();

      private:
        bool isOpen_{false};
        bool mustHold_{false};
        bool closesOnEscape_{false};
        std::optional<std::string> held_{};
        /** @brief The key whose repeats and release belong to the dialog, also after it closed. */
        std::optional<std::string> owned_{};
    };
}
