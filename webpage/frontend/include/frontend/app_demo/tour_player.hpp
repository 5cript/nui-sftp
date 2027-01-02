#pragma once

#include <nui/event_system/observed_value.hpp>
#include <nui/frontend/element_renderer.hpp>
#include <nui/frontend/val.hpp>

#include <chrono>
#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace NuiSftpPage::AppDemo
{
    /**
     * @brief An element in the window of the app.
     */
    struct Target
    {
        std::string selector{};
        /** @brief The text of the element, empty for any. */
        std::string text{};
        /** @brief Where below the element the text is, empty for all of it. */
        std::string textIn{};
        /** @brief The column of the file explorer from the left, -1 for the whole window. */
        int column{-1};
    };

    struct TourAction
    {
        enum class Kind
        {
            Click,
            DoubleClick,
            ContextMenu,
            Drag,
            Type,
            /** @brief Ends what runs in the terminal. */
            Interrupt,
            /** @brief Empties a text field. */
            Clear,
            WaitFor,
            WaitUntilGone,
            Pause,
        };

        Kind kind{Kind::Click};
        Target target{};
        /** @brief Where a drag ends. */
        Target destination{};
        /** @brief What is typed, "\r" is the enter key. For a drag what the pointer carries. */
        std::string text{};
        /** @brief The action is skipped when one of these is there already. */
        std::vector<Target> unless{};
        /** @brief The action is skipped when this does not show up. */
        std::optional<Target> onlyWith{};
        /** @brief How long to wait for it. */
        std::chrono::milliseconds patience{700};
        /** @brief How long the target may take to show up, then the player gives up. */
        std::chrono::milliseconds timeout{5000};
        std::chrono::milliseconds pause{0};
    };

    /**
     * @brief Does things in the window of the app with a pointer that is drawn over it. The app gets the events of a
     *        real pointer and does not know the difference.
     */
    class TourPlayer
    {
      public:
        TourPlayer();
        TourPlayer(TourPlayer const&) = delete;
        TourPlayer(TourPlayer&&) = delete;
        TourPlayer& operator=(TourPlayer const&) = delete;
        TourPlayer& operator=(TourPlayer&&) = delete;
        ~TourPlayer();

        enum class Outcome
        {
            Finished,
            /** @brief By stop(). */
            Stopped,
            /** @brief Something was not found. */
            GaveUp,
        };

        /** @brief Told how it ended, with what was not found when it gave up. */
        using OnEnd = std::function<void(Outcome, Target const&)>;

        void play(Nui::val frame, std::vector<TourAction> actions, OnEnd onEnd);
        void stop();
        bool isPlaying() const;

        /**
         * @brief The target in the form nuiSftpAppFrame takes.
         */
        static std::string queryOf(Target const& target);

        /**
         * @brief The pointer, placed over the iframe in an element that scales like it.
         */
        Nui::ElementRenderer pointer() const;

      private:
        enum class Phase
        {
            Searching,
            Arriving,
            Dragging,
            Typing,
            Resting,
        };

        void tick();
        void search(TourAction const& action);
        void arrive(TourAction const& action);
        void rest(std::chrono::milliseconds duration);
        void next();
        void end(Outcome outcome, Target missing = {});
        bool isThere(Target const& target) const;
        bool moveTo(Target const& target);

        Nui::val frame_{Nui::val::undefined()};
        Nui::val timer_{Nui::val::undefined()};
        std::vector<TourAction> actions_{};
        OnEnd onEnd_{};
        std::size_t index_{0u};
        Phase phase_{Phase::Searching};
        std::chrono::milliseconds waited_{0};
        std::chrono::milliseconds duration_{0};
        std::size_t typed_{0u};
        Nui::Observed<bool> isVisible_{false};
        Nui::Observed<std::string> position_{};
        Nui::Observed<std::string> carried_{};
    };
}
