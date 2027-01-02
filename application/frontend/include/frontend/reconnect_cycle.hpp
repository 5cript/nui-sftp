#pragma once

#include <algorithm>
#include <chrono>
#include <functional>
#include <memory>
#include <utility>

/**
 * @brief Tries to reach a lost server again and again until an attempt succeeds, the attempts are used up or the user
 *        gives up. It decides when the next attempt starts and nothing else: the attempt, the timers and the dialog
 *        come from outside, so it needs no browser.
 */
class ReconnectCycle
{
  public:
    struct Limits
    {
        /** @brief Negative for no limit. */
        int maximumAttempts{-1};
        std::chrono::milliseconds maximumWait{std::chrono::seconds{16}};
    };

    /**
     * @brief A callback that waits for its time, destroying it cancels the callback.
     */
    using Timer = std::shared_ptr<void>;

    struct Params
    {
        std::function<Timer(std::chrono::milliseconds delay, std::function<void()> callback)> startTimer{};
        /** @brief Starts an attempt, a running one ends. Its end is told with failed(), succeeded() or stop(). */
        std::function<void()> startAttempt{};
        std::function<void()> dropAttempt{};
        /** @brief The attempt that runs or comes next, and how long until then. */
        std::function<void(int attempt, std::chrono::seconds wait)> onProgress{};
        /** @brief The server was not reached, and no further attempt starts on its own. */
        std::function<void()> onGivenUp{};
    };

    explicit ReconnectCycle(Params params)
        : params_{std::move(params)}
    {}

    bool isActive() const
    {
        return attempt_ > 0;
    }

    /**
     * @brief Whether the cycle ends when the attempt that runs fails.
     */
    bool isLastAttempt(Limits const& limits) const
    {
        return limits.maximumAttempts >= 0 && attempt_ >= limits.maximumAttempts;
    }

    /**
     * @brief Starts the first attempt. Does nothing while the cycle runs.
     */
    void start()
    {
        if (!isActive())
            startAttempt(1);
    }

    /**
     * @brief The attempt failed, the next one starts after a wait that doubles each time.
     *
     * @param limits By value, it may belong to the attempt that ends here.
     */
    void failed(Limits limits)
    {
        if (!isActive())
            return;
        params_.dropAttempt();
        if (isLastAttempt(limits))
            return stop();
        const auto wait = waitAfter(attempt_, limits.maximumWait);
        retryTimer_ = params_.startTimer(
            wait,
            [this]()
            {
                startAttempt(attempt_ + 1);
            }
        );
        countDown(std::max(std::chrono::seconds{1}, std::chrono::floor<std::chrono::seconds>(wait)));
    }

    /**
     * @brief The user does not want to wait for the next attempt.
     */
    void tryNow()
    {
        if (isActive())
            startAttempt(attempt_ + 1);
    }

    /**
     * @brief The server was reached.
     */
    void succeeded()
    {
        end();
    }

    /**
     * @brief Gives up, a running attempt ends.
     */
    void stop()
    {
        if (!isActive())
            return;
        end();
        params_.dropAttempt();
        params_.onGivenUp();
    }

    /**
     * @brief The wait after the attempt number @p attempt: 1, 2, 4, ... seconds, never more than @p maximumWait.
     */
    static std::chrono::milliseconds waitAfter(int attempt, std::chrono::milliseconds maximumWait)
    {
        constexpr int mostDoublings = 20;
        const auto doublings = std::clamp(attempt - 1, 0, mostDoublings);
        return std::min(std::chrono::milliseconds{std::chrono::seconds{1LL << doublings}}, maximumWait);
    }

  private:
    void startAttempt(int attempt)
    {
        stopTimers();
        attempt_ = attempt;
        params_.onProgress(attempt_, std::chrono::seconds{0});
        params_.startAttempt();
    }

    void countDown(std::chrono::seconds left)
    {
        params_.onProgress(attempt_ + 1, left);
        if (left <= std::chrono::seconds{0})
            return;
        countdownTimer_ = params_.startTimer(
            std::chrono::seconds{1},
            [this, left]()
            {
                countDown(left - std::chrono::seconds{1});
            }
        );
    }

    void stopTimers()
    {
        retryTimer_.reset();
        countdownTimer_.reset();
    }

    void end()
    {
        stopTimers();
        attempt_ = 0;
    }

    Params params_;
    /** @brief The attempt that runs or failed last, 0 without a cycle. */
    int attempt_{0};
    Timer retryTimer_{};
    Timer countdownTimer_{};
};
