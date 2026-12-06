#include <ftp/engine/ring.hpp>
#include "../client/client_support.hpp"

#include <boost/asio/this_coro.hpp>

#include <cassert>
#include <chrono>
#include <exception>
#include <utility>

namespace FileTransferProtocol
{
    namespace
    {
        namespace asio = boost::asio;
        using Detail::isCancelled;
        using Detail::useTuple;
    }

    Ring::Ring(
        std::shared_ptr<Engine> engine,
        Strand connectionStrand,
        RingOptions options,
        RemoteIo::TransferDirection direction
    )
        : engine_{std::move(engine)}
        , strand_{std::move(connectionStrand)}
        , wakeTimer_{strand_, asio::steady_timer::time_point::max()}
        , chunkSize_{options.chunkSize}
        , rateLimiter_{std::move(options.rateLimiter)}
        , throttle_{rateLimiter_, direction}
    {
        assert(options.slots > 0u && options.chunkSize > 0u && "A ring needs a slot of at least one byte");
        // Not zeroed: every byte is written before it is read, and a small transfer touches few pages.
        for (std::size_t slot = 0u; slot < options.slots; ++slot)
        {
            slots_.push_back(std::make_unique_for_overwrite<char[]>(chunkSize_));
            free_.push_back(slot);
        }
    }

    void Ring::wake()
    {
        engine_->postTo(
            strand_,
            [self = shared_from_this()]()
            {
                self->wakeTimer_.cancel();
            }
        );
    }

    void Ring::stop()
    {
        engine_->postTo(
            strand_,
            [self = shared_from_this()]()
            {
                self->stopped_ = true;
                self->wakeTimer_.cancel();
            }
        );
    }

    void Ring::close()
    {
        assert(engine_->onProcessingThreadOrClosed() && "Ring::close() runs on the ProcessingThread");
        if (closed_)
            return;
        closed_ = true;
        stop();
    }

    asio::awaitable<Ring::Outcome>
    Ring::runHolding(std::shared_ptr<Ring> self, Paused paused, asio::awaitable<Outcome> transfer)
    {
        assert(self->strand_.running_in_this_thread() && !self->running_ && "A ring runs once, on its strand");
        self->running_ = true;
        self->paused_ = std::move(paused);
        self->limitListener_ = self->rateLimiter_->onChange(
            [weak = self->weak_from_this()]()
            {
                if (const auto ring = weak.lock(); ring)
                    ring->wake();
            }
        );
        struct EndsRun
        {
            Ring& ring;

            ~EndsRun()
            {
                ring.endRun();
            }
        };
        const EndsRun endsRun{*self};
        co_return co_await std::move(transfer);
    }

    void Ring::endRun()
    {
        finished_ = true;
        paused_ = nullptr;
        limitListener_ = {};
        letGoWhenIdle();
    }

    std::size_t Ring::permitted(std::size_t wanted)
    {
        return throttle_.permit(wanted, std::chrono::steady_clock::now());
    }

    void Ring::moved(std::size_t bytes)
    {
        throttle_.moved(bytes);
    }

    asio::awaitable<void> Ring::awaitTurn()
    {
        wakeTimer_.expires_at(throttle_.readyAt());
        co_await wakeTimer_.async_wait(useTuple);
        // Every other wait on the timer ends by a cancel alone.
        wakeTimer_.expires_at(asio::steady_timer::time_point::max());
        if (isCancelled(co_await asio::this_coro::cancellation_state))
            stopped_ = true;
    }

    bool Ring::isPaused() const
    {
        return paused_ && paused_();
    }

    std::span<char> Ring::bytesOf(std::size_t slot)
    {
        return {slots_[slot].get(), chunkSize_};
    }

    std::size_t Ring::slotCount() const
    {
        return slots_.size();
    }

    std::size_t Ring::chunkSize() const
    {
        return chunkSize_;
    }
}
