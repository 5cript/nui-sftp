#pragma once

#include <chrono>
#include <functional>
#include <mutex>
#include <optional>

/**
 * @brief Decides the window's close requests: the frontend asks about unsaved documents first and closes the app
 *        once they are answered. A frontend that does not answer does not keep the app open.
 */
class AppClose
{
  public:
    /** @brief Measures how long a close request stays unanswered. */
    using Clock = std::chrono::steady_clock;

    /**
     * @brief How long a close request may stay unanswered before the next one closes the app without asking.
     */
    static constexpr std::chrono::seconds unansweredLimit{3};

    /** @brief What a close request leads to, outside of AppClose. */
    struct Callbacks
    {
        /** @brief Asks the frontend, which answers with asking() or close(). Called without the lock held. */
        std::function<void()> askFrontend{};
        /** @brief Ends the app without asking again (Window::terminate). Called without the lock held. */
        std::function<void()> terminate{};
    };

    explicit AppClose(Callbacks callbacks);
    ~AppClose() = default;
    AppClose(AppClose const&) = delete;
    AppClose& operator=(AppClose const&) = delete;
    AppClose(AppClose&&) = delete;
    AppClose& operator=(AppClose&&) = delete;

    /**
     * @brief The window asks whether it may close (Window::onCloseRequested), on the window's thread. True closes it
     *        at once: no frontend is attached, or an earlier request is unanswered for unansweredLimit. Otherwise asks
     *        the frontend and returns false.
     */
    bool closeRequested(Clock::time_point now = Clock::now());

    /**
     * @brief A frontend loaded, it answers the close requests from now on. Forgets a request of an earlier one.
     */
    void attach();

    /**
     * @brief The frontend took the request: it asks about unsaved documents, or a question is open already.
     */
    void asking();

    /**
     * @brief The frontend's documents are answered, the app ends.
     */
    void close();

  private:
    Callbacks callbacks_;
    std::mutex mutex_;
    bool attached_;
    /** @brief When the oldest request the frontend did not answer yet was sent. */
    std::optional<Clock::time_point> unansweredSince_;
};
