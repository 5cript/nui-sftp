#pragma once

#include <nui/frontend/val.hpp>

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace NuiSftpPage::Browser
{
    /**
     * @brief Reads a value from the browser's local storage.
     *
     * @param key The name the value was stored under.
     * @return The value, empty when there is none or storage is blocked.
     */
    std::optional<std::string> stored(std::string const& key);

    /**
     * @brief Writes a value to the local storage. Does nothing when storage is blocked.
     *
     * @param key The name to store the value under.
     * @param value The value, std::nullopt removes the entry.
     */
    void store(std::string const& key, std::optional<std::string> const& value);

    /**
     * @brief A place on the page. It stays the same when the sections before it change their height.
     */
    struct Place
    {
        /**
         * @brief The position of the section among the others.
         */
        int section = 0;
        /**
         * @brief How far the window is scrolled into the section, in pixels.
         */
        double offset = 0.0;
    };

    /**
     * @brief The place where the page was left in this tab, empty when that is not known.
     */
    std::optional<Place> storedPlace();

    /**
     * @brief Remembers a place until the tab is closed.
     */
    void storePlace(Place const& place);

    /**
     * @brief Shows the page in a theme.
     *
     * @param theme light or dark, std::nullopt follows the system.
     */
    void applyTheme(std::optional<std::string> const& theme);

    /**
     * @brief Closes an element with a popover attribute.
     *
     * @param id The id of the element.
     */
    void hidePopover(std::string const& id);

    /**
     * @brief Watches a media query. Stops when destroyed.
     */
    class MediaQuery
    {
      public:
        /**
         * @param query The query with its parentheses.
         * @param onChange Called with the new state. The page is updated afterwards.
         */
        MediaQuery(std::string const& query, std::function<void(bool)> onChange);
        ~MediaQuery();
        MediaQuery(MediaQuery const&) = delete;
        MediaQuery& operator=(MediaQuery const&) = delete;
        MediaQuery(MediaQuery&&) = delete;
        MediaQuery& operator=(MediaQuery&&) = delete;

        /**
         * @brief Tells whether the query matches right now.
         */
        bool matches() const;

      private:
        Nui::val list_;
        Nui::val listener_;
    };

    /**
     * @brief Listens to an event of the browser. Stops when destroyed.
     */
    class EventListener
    {
      public:
        /**
         * @param target Anything with addEventListener.
         * @param isPassive False when the callback may call preventDefault.
         */
        EventListener(
            Nui::val target,
            std::string event,
            std::function<void(Nui::val)> callback,
            bool isPassive = true
        );
        ~EventListener();
        EventListener(EventListener const&) = delete;
        EventListener& operator=(EventListener const&) = delete;
        EventListener(EventListener&&) = delete;
        EventListener& operator=(EventListener&&) = delete;

      private:
        Nui::val target_;
        std::string event_;
        Nui::val listener_;
    };

    /**
     * @brief Tells when an element comes into view and when it leaves. Stops when destroyed.
     */
    class VisibilityObserver
    {
      public:
        /**
         * @param onChange Called with whether the element is in view, for the first time right after the start.
         */
        VisibilityObserver(Nui::val const& element, std::function<void(bool)> onChange);
        ~VisibilityObserver();
        VisibilityObserver(VisibilityObserver const&) = delete;
        VisibilityObserver& operator=(VisibilityObserver const&) = delete;
        VisibilityObserver(VisibilityObserver&&) = delete;
        VisibilityObserver& operator=(VisibilityObserver&&) = delete;

      private:
        Nui::val observer_;
    };

    /**
     * @brief A rectangle in pixels, from the upper left corner of the window.
     */
    struct Box
    {
        double left = 0.0;
        double top = 0.0;
        double width = 0.0;
        double height = 0.0;

        double right() const
        {
            return left + width;
        }
        double bottom() const
        {
            return top + height;
        }
        double middle() const
        {
            return left + width / 2.0;
        }
    };

    /**
     * @brief Where an element is on the screen right now.
     */
    Box boxOf(Nui::val const& element);

    /**
     * @brief Whether the visitor asks for less motion.
     */
    inline constexpr char const* reducedMotion = "(prefers-reduced-motion: reduce)";

    /**
     * @brief Calls a function once, later.
     *
     * @param delay How long to wait.
     * @param callback The function to call.
     */
    void callLater(std::chrono::milliseconds delay, std::function<void()> callback);

    /**
     * @brief Calls a function once, later. Another start, stop() and the end of this object take a call back.
     */
    class Timer
    {
      public:
        void start(std::chrono::milliseconds delay, std::function<void()> callback);
        void stop();
        bool isWaiting() const;

      private:
        /**
         * @brief Held weakly by the call, which does nothing without it.
         */
        std::shared_ptr<std::function<void()>> waiting_{};
    };
}
