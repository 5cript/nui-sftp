#include <remote_io/transfer_rate_limiter.hpp>

#include <algorithm>
#include <utility>

namespace RemoteIo
{
    namespace
    {
        /**
         * @brief How long @p bytes take at @p rate bytes per second.
         */
        std::chrono::nanoseconds durationOf(std::size_t bytes, std::uint64_t rate)
        {
            constexpr std::uint64_t nanosecondsPerSecond = 1'000'000'000u;
            return std::chrono::nanoseconds{static_cast<std::int64_t>(bytes * nanosecondsPerSecond / rate)};
        }

        /**
         * @brief The most content one turn holds at @p rate.
         */
        std::size_t largestTurn(std::uint64_t rate)
        {
            const auto turnsPerSecond =
                static_cast<std::uint64_t>(std::chrono::seconds{1} / TransferRateLimiter::turnDuration);
            return std::max(TransferRateLimiter::smallestTurn, static_cast<std::size_t>(rate / turnsPerSecond));
        }
    }

    TransferRateLimiter::ChangeListener::ChangeListener(std::weak_ptr<TransferRateLimiter> limiter, std::uint64_t id)
        : limiter_{std::move(limiter)}
        , id_{id}
    {}

    TransferRateLimiter::ChangeListener::~ChangeListener()
    {
        remove();
    }

    TransferRateLimiter::ChangeListener::ChangeListener(ChangeListener&& other) noexcept
        : limiter_{std::exchange(other.limiter_, {})}
        , id_{std::exchange(other.id_, 0)}
    {}

    TransferRateLimiter::ChangeListener& TransferRateLimiter::ChangeListener::operator=(ChangeListener&& other) noexcept
    {
        if (this != &other)
        {
            remove();
            limiter_ = std::exchange(other.limiter_, {});
            id_ = std::exchange(other.id_, 0);
        }
        return *this;
    }

    void TransferRateLimiter::ChangeListener::remove()
    {
        if (const auto limiter = limiter_.lock(); limiter)
            limiter->removeListener(id_);
        limiter_.reset();
    }

    std::shared_ptr<TransferRateLimiter> TransferRateLimiter::create()
    {
        return std::shared_ptr<TransferRateLimiter>{new TransferRateLimiter{}};
    }

    TransferRateLimiter::Turn
    TransferRateLimiter::reserve(TransferDirection direction, std::size_t wanted, Clock::time_point now)
    {
        const std::scoped_lock lock{mutex_};
        auto& line = lines_[static_cast<std::size_t>(direction)];
        if (line.rate == 0)
            return Turn{.bytes = wanted, .readyAt = now, .epoch = epoch_, .limited = false};

        const std::size_t bytes = std::min(wanted, largestTurn(line.rate));
        const auto start = std::max(line.nextFree, now - burstTolerance);
        line.nextFree = start + durationOf(bytes, line.rate);
        return Turn{.bytes = bytes, .readyAt = std::max(start, now), .epoch = epoch_, .limited = true};
    }

    void TransferRateLimiter::set(TransferRateLimits const& limits, Clock::time_point now)
    {
        {
            const std::scoped_lock lock{mutex_};
            lines_[static_cast<std::size_t>(TransferDirection::Download)] = {limits.downloadBytesPerSecond, now};
            lines_[static_cast<std::size_t>(TransferDirection::Upload)] = {limits.uploadBytesPerSecond, now};
            ++epoch_;
        }
        const std::scoped_lock lock{listenerMutex_};
        for (auto const& [id, listener] : listeners_)
            listener();
    }

    TransferRateLimits TransferRateLimiter::limits() const
    {
        const std::scoped_lock lock{mutex_};
        return TransferRateLimits{
            .downloadBytesPerSecond = lines_[static_cast<std::size_t>(TransferDirection::Download)].rate,
            .uploadBytesPerSecond = lines_[static_cast<std::size_t>(TransferDirection::Upload)].rate,
        };
    }

    std::uint64_t TransferRateLimiter::epoch() const
    {
        const std::scoped_lock lock{mutex_};
        return epoch_;
    }

    TransferRateLimiter::ChangeListener TransferRateLimiter::onChange(std::function<void()> listener)
    {
        const std::scoped_lock lock{listenerMutex_};
        const auto id = nextListenerId_++;
        listeners_.emplace(id, std::move(listener));
        return ChangeListener{weak_from_this(), id};
    }

    void TransferRateLimiter::removeListener(std::uint64_t id)
    {
        const std::scoped_lock lock{listenerMutex_};
        listeners_.erase(id);
    }

    TransferThrottle::TransferThrottle(
        std::shared_ptr<TransferRateLimiter> limiter,
        TransferDirection direction,
        std::size_t smallestPiece
    )
        : limiter_{std::move(limiter)}
        , direction_{direction}
        , smallestPiece_{smallestPiece}
    {}

    std::size_t TransferThrottle::permit(std::size_t wanted, Clock::time_point now)
    {
        const bool usable = hasTurn_ && turn_.limited && turn_.bytes > 0 && turn_.epoch == limiter_->epoch();
        if (!usable)
        {
            turn_ = limiter_->reserve(direction_, wanted, now);
            hasTurn_ = true;
        }
        else if (turn_.bytes < std::min(wanted, smallestPiece_))
        {
            const auto rest = turn_.bytes;
            turn_ = limiter_->reserve(direction_, wanted - rest, now);
            turn_.bytes += rest;
        }
        if (turn_.readyAt > now)
            return 0;
        return std::min(wanted, turn_.bytes);
    }

    TransferThrottle::Clock::time_point TransferThrottle::readyAt() const
    {
        return turn_.readyAt;
    }

    void TransferThrottle::moved(std::size_t bytes)
    {
        turn_.bytes -= std::min(bytes, turn_.bytes);
    }
}
