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
    // Holds the wait until its end, the queues that report may go first.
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
    if (left_ == 0u)
        return;
    --left_;
    if (left_ == 0u)
        end(true);
}

void CancelsAtClose::end(bool allReported)
{
    if (!onEnd_)
        return;
    timer_.cancel();
    std::exchange(onEnd_, {})(allReported);
}
