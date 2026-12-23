#include <ftp/engine/supply_ring.hpp>
#include "../client/client_support.hpp"

#include <boost/asio/this_coro.hpp>

#include <cassert>
#include <utility>

namespace FileTransferProtocol
{
    namespace
    {
        namespace asio = boost::asio;
        using Detail::errorOf;
        using Detail::isCancelled;
        using Detail::useTuple;
        using RemoteIo::RemoteErrorKind;

        RemoteIo::RemoteError lostFills()
        {
            return errorOf(RemoteErrorKind::ConnectionLost, "The session's thread takes no more fills");
        }
    }

    /**
     * @brief One fill, owned by its task. Hands the slot back right after the fill, on the ProcessingThread: the order
     *        of the hand-backs is the order of the data, and the pushing side may let go of the task at any time later.
     *        Hands it back as lost when the task ends unrun, dropped by the ProcessingThread or refused by the push.
     */
    class SupplyRing::FillTask
    {
      public:
        FillTask(std::shared_ptr<SupplyRing> ring, std::size_t slot)
            : ring_{std::move(ring)}
            , slot_{slot}
        {}
        ~FillTask()
        {
            if (!ran_)
                ring_->handBack(slot_, std::unexpected(lostFills()));
        }
        FillTask(FillTask const&) = delete;
        FillTask& operator=(FillTask const&) = delete;
        FillTask(FillTask&&) = delete;
        FillTask& operator=(FillTask&&) = delete;

        void run()
        {
            ran_ = true;
            ring_->handBack(slot_, ring_->fill(slot_));
        }

      private:
        const std::shared_ptr<SupplyRing> ring_;
        const std::size_t slot_;
        bool ran_{false};
    };

    std::shared_ptr<SupplyRing>
    SupplyRing::create(std::shared_ptr<Engine> engine, Strand connectionStrand, RingOptions options)
    {
        return std::make_shared<SupplyRing>(Private{}, std::move(engine), std::move(connectionStrand), options);
    }

    SupplyRing::SupplyRing(Private, std::shared_ptr<Engine> engine, Strand connectionStrand, RingOptions options)
        : Ring{std::move(engine), std::move(connectionStrand), std::move(options), RemoteIo::TransferDirection::Upload}
    {}

    asio::awaitable<std::expected<void, RemoteIo::RemoteError>> SupplyRing::run(Source source, Sink sink, Paused paused)
    {
        return runHolding(shared_from_this(), std::move(paused), writeSlots(std::move(source), std::move(sink)));
    }

    asio::awaitable<Ring::Outcome> SupplyRing::writeSlots(Source source, Sink sink)
    {
        source_ = std::move(source);
        auto ended = false;
        while (!ended)
        {
            // A cancelled coroutine starts no operation, an awaited one would throw.
            if (isCancelled(co_await asio::this_coro::cancellation_state))
                stopped_ = true;
            if (stopped_)
                co_return std::unexpected(errorOf(RemoteErrorKind::Cancelled, "The upload was stopped"));
            if (failure_)
                co_return std::unexpected(*failure_);
            if (!handOut())
                co_return std::unexpected(lostFills());
            if (filled_.empty() || isPaused())
            {
                co_await wakeTimer_.async_wait(useTuple);
                continue;
            }

            const auto next = filled_.front();
            filled_.pop_front();
            std::expected<void, RemoteIo::RemoteError> written{};
            // In the pieces the transfer rate limit permits, each waits for its turn.
            std::size_t sent{0u};
            while (written && sent < next.count && !stopped_ && !failure_)
            {
                if (isPaused())
                {
                    co_await wakeTimer_.async_wait(useTuple);
                    if (isCancelled(co_await asio::this_coro::cancellation_state))
                        stopped_ = true;
                    continue;
                }
                const auto piece = permitted(next.count - sent);
                if (piece == 0u)
                {
                    co_await awaitTurn();
                    continue;
                }
                written = co_await sink(asio::buffer(bytesOf(next.slot).data() + sent, piece));
                moved(piece);
                sent += piece;
            }
            free_.push_back(next.slot);
            if (!written)
                co_return std::unexpected(written.error());
            // A stop or a failed fill cut the slot short, the next round answers with it.
            if (sent < next.count)
                continue;
            ended = next.ended;
        }
        co_return std::expected<void, RemoteIo::RemoteError>{};
    }

    bool SupplyRing::handOut()
    {
        while (!endSeen_ && !isPaused() && !free_.empty())
        {
            const auto slot = free_.front();
            free_.pop_front();
            ++fillsOut_;
            const auto pushed = engine_->pushTask(
                [fill = std::make_shared<FillTask>(sharedAs<SupplyRing>(), slot)]() mutable
                {
                    // Lets go of the ring with the fill, the thread keeps a task until its batch ran.
                    const auto ending = std::move(fill);
                    ending->run();
                }
            );
            // The refused task handed the slot back.
            if (!pushed)
                return false;
        }
        return true;
    }

    SupplyRing::FillOutcome SupplyRing::fill(std::size_t slot)
    {
        const auto bytes = bytesOf(slot);
        std::size_t count{0u};
        while (!closed_ && !sourceEnded_ && !sourceFailed_ && count < bytes.size())
        {
            auto got = source_(std::span<char>{bytes.data() + count, bytes.size() - count});
            if (!got)
            {
                sourceFailed_ = true;
                return std::unexpected(std::move(got).error());
            }
            assert(*got <= bytes.size() - count && "A source put more bytes into the span than it holds");
            sourceEnded_ = *got == 0u;
            count += *got;
        }
        return Filled{.slot = slot, .count = count, .ended = sourceEnded_};
    }

    void SupplyRing::handBack(std::size_t slot, FillOutcome filled)
    {
        auto take = [self = sharedAs<SupplyRing>(), slot, filled = std::move(filled)]() mutable
        {
            self->takeFilled(slot, std::move(filled));
        };
        // A refused push ends its task on the strand, where the engine may refuse posts already.
        if (strand_.running_in_this_thread())
            take();
        else
            engine_->postTo(strand_, std::move(take));
    }

    void SupplyRing::takeFilled(std::size_t slot, FillOutcome filled)
    {
        --fillsOut_;
        if (filled)
        {
            endSeen_ = endSeen_ || filled->ended;
            filled_.push_back(*filled);
        }
        else
        {
            free_.push_back(slot);
            if (!failure_)
                failure_ = std::move(filled.error());
        }
        wakeTimer_.cancel();
        letGoWhenIdle();
    }

    void SupplyRing::letGoWhenIdle()
    {
        if (finished_ && fillsOut_ == 0u)
            source_ = nullptr;
    }
}
