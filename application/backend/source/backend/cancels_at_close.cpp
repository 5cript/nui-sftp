#include <backend/cancels_at_close.hpp>

#include <utility>

CancelsAtClose::CancelsAtClose(boost::asio::any_io_executor executor, std::size_t queues, OnEnd onEnd)
    : timer_{std::move(executor)}
    , left_{queues}
    , onEnd_{std::move(onEnd)}
{}

std::shared_ptr<CancelsAtClose> CancelsAtClose::start(
    boost::asio::any_io_executor executor,
    std::size_t queues,
    std::chrono::milliseconds waitLimit,
    OnEnd onEnd
)
{
    auto waiting = std::shared_ptr<CancelsAtClose>{new CancelsAtClose{std::move(executor), queues, std::move(onEnd)}};
    if (queues == 0u)
    {
        waiting->end(true);
        return waiting;
    }
    waiting->timer_.expires_after(waitLimit);
    // Holds the wait until it runs out, the queues that report may go first.
    waiting->timer_.async_wait(
        [waiting](boost::system::error_code const& error)
        {
            if (!error)
                waiting->end(false);
        }
    );
    return waiting;
}

void CancelsAtClose::reported()
{
    {
        const std::scoped_lock lock{mutex_};
        if (left_ == 0u)
            return;
        --left_;
        if (left_ != 0u)
            return;
    }
    end(true);
}

void CancelsAtClose::end(bool allReported)
{
    OnEnd onEnd{};
    {
        const std::scoped_lock lock{mutex_};
        onEnd = std::exchange(onEnd_, {});
    }
    // The timer runs out on its own afterwards and finds nothing to end.
    if (onEnd)
        onEnd(allReported);
}
