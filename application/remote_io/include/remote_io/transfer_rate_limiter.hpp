#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace RemoteIo
{
    /**
     * @brief The way file content moves, each has a limit of its own.
     */
    enum class TransferDirection : std::size_t
    {
        Download,
        Upload,
    };

    /**
     * @brief The highest rates of a connection in bytes per second, 0 is no limit.
     */
    struct TransferRateLimits
    {
        std::uint64_t downloadBytesPerSecond{0};
        std::uint64_t uploadBytesPerSecond{0};

        bool operator==(TransferRateLimits const&) const = default;
    };

    /**
     * @brief Shares the transfer rate limits of a connection among its transfers.
     *
     * Nothing waits in here. A transfer reserves its next piece of content with reserve() and gets a turn: how many
     * bytes it may move and when. The turns of a direction follow each other on one time line, so parallel
     * transfers take turns in the order they asked, and each knows the time it has to wait for.
     *
     * Thread safe. The time comes from the caller, which keeps tests off the clock.
     */
    class TransferRateLimiter : public std::enable_shared_from_this<TransferRateLimiter>
    {
      public:
        using Clock = std::chrono::steady_clock;

        /** @brief A turn is at least this large, however low the rate. */
        static constexpr std::size_t smallestTurn = 4u * 1024u;

        /** @brief A turn holds the content of at most this long at the rate. */
        static constexpr std::chrono::milliseconds turnDuration{100};

        /** @brief A direction that moved nothing for a while may move the content of this long at once. */
        static constexpr std::chrono::milliseconds burstTolerance{250};

        /**
         * @brief A reserved piece of content.
         */
        struct Turn
        {
            /** @brief How many bytes may move. */
            std::size_t bytes{0};
            /** @brief Not before this time. */
            Clock::time_point readyAt{};
            /** @brief Counts the changes of the limits. A turn of an older epoch is void. */
            std::uint64_t epoch{0};
            /** @brief Whether a limit made the turn. One without a limit is not worth keeping. */
            bool limited{false};
        };

        /**
         * @brief Ends the notifications of onChange() when it is destroyed.
         */
        class ChangeListener
        {
          public:
            ChangeListener() = default;
            ChangeListener(std::weak_ptr<TransferRateLimiter> limiter, std::uint64_t id);
            ~ChangeListener();
            ChangeListener(ChangeListener const&) = delete;
            ChangeListener(ChangeListener&& other) noexcept;
            ChangeListener& operator=(ChangeListener const&) = delete;
            ChangeListener& operator=(ChangeListener&& other) noexcept;

          private:
            void remove();

            std::weak_ptr<TransferRateLimiter> limiter_{};
            std::uint64_t id_{0};
        };

        /**
         * @brief Limiters are shared, a listener outlives none.
         */
        static std::shared_ptr<TransferRateLimiter> create();

        /**
         * @brief Reserves the next turn of @p direction for at most @p wanted bytes.
         *
         * Without a limit the turn is all of @p wanted, ready at @p now.
         */
        Turn reserve(TransferDirection direction, std::size_t wanted, Clock::time_point now);

        /**
         * @brief Changes the limits. Turns reserved before are void, the new rates count from @p now. Calls the
         *        listeners of onChange().
         */
        void set(TransferRateLimits const& limits, Clock::time_point now);

        TransferRateLimits limits() const;

        /** @brief The epoch of the turns reserve() hands out now. */
        std::uint64_t epoch() const;

        /**
         * @brief Calls @p listener after every set(), from the thread that called it. A transfer that waits for
         *        its turn wakes itself with this, its turn is void now. A listener only wakes something: it may
         *        reserve, it must not add or end listeners.
         */
        [[nodiscard]] ChangeListener onChange(std::function<void()> listener);

      private:
        TransferRateLimiter() = default;

        struct Line
        {
            /** @brief Bytes per second, 0 is no limit. */
            std::uint64_t rate{0};
            /** @brief Where the next turn starts if it is asked for late enough. */
            Clock::time_point nextFree{};
        };

        static constexpr std::size_t directionCount = 2;

        void removeListener(std::uint64_t id);

        mutable std::mutex mutex_{};
        std::array<Line, directionCount> lines_{};
        std::uint64_t epoch_{0};
        /** @brief Held while the listeners run, so an ended listener is not running anymore. */
        std::mutex listenerMutex_{};
        std::uint64_t nextListenerId_{1};
        std::unordered_map<std::uint64_t, std::function<void()>> listeners_{};
    };

    /**
     * @brief The turn of one transfer: reserves at the limiter and remembers what is left of the turn.
     *
     * Not thread safe, a transfer uses it from the thread or strand that moves its content.
     */
    class TransferThrottle
    {
      public:
        using Clock = TransferRateLimiter::Clock;

        /**
         * @param smallestPiece For a transfer whose pieces cost a round trip each: what is left of a turn and is
         *        less than this and than what is wanted does not move alone, it goes with the next turn. 0 lets
         *        every piece move.
         */
        TransferThrottle(
            std::shared_ptr<TransferRateLimiter> limiter,
            TransferDirection direction,
            std::size_t smallestPiece = 0u
        );

        /**
         * @brief How many of @p wanted bytes may move at @p now. 0 means wait until readyAt().
         */
        std::size_t permit(std::size_t wanted, Clock::time_point now);

        /**
         * @brief The time permit() gives more than 0, as far as the turn reserved by the last permit() knows.
         */
        Clock::time_point readyAt() const;

        /**
         * @brief Takes @p bytes that moved off the turn. Content that did not move stays permitted.
         */
        void moved(std::size_t bytes);

      private:
        std::shared_ptr<TransferRateLimiter> limiter_;
        TransferDirection direction_;
        std::size_t smallestPiece_;
        TransferRateLimiter::Turn turn_{};
        bool hasTurn_{false};
    };
}
