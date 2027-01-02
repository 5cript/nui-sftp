#pragma once

#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/steady_timer.hpp>

#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>

/**
 * @brief Waits for the queues the app's close cancelled: ends once each reported its cancels done or once the time
 *        limit passed, whichever comes first. Thread-safe: the timer runs apart from the strand the cancels block.
 */
class CancelsAtClose : public std::enable_shared_from_this<CancelsAtClose>
{
  public:
    /** @brief How long the close waits, a chunk out on a stalled connection could hold a cancel much longer. */
    static constexpr std::chrono::seconds limit{5};

    /** @brief Runs once at the end, told whether every queue reported. */
    using OnEnd = std::function<void(bool allReported)>;

    /**
     * @brief Waits for @p queues reports at most @p waitLimit, the timer on @p executor, which is not the strand of the
     *        queues. Ends at once without queues.
     */
    static std::shared_ptr<CancelsAtClose>
    start(boost::asio::any_io_executor executor, std::size_t queues, std::chrono::milliseconds waitLimit, OnEnd onEnd);

    ~CancelsAtClose() = default;
    CancelsAtClose(CancelsAtClose const&) = delete;
    CancelsAtClose& operator=(CancelsAtClose const&) = delete;
    CancelsAtClose(CancelsAtClose&&) = delete;
    CancelsAtClose& operator=(CancelsAtClose&&) = delete;

    /**
     * @brief A queue reports its cancels done. From any thread.
     */
    void reported();

  private:
    CancelsAtClose(boost::asio::any_io_executor executor, std::size_t queues, OnEnd onEnd);

    void end(bool allReported);

    /** @brief Only its own handler and start() touch it, it is never cancelled from another thread. */
    boost::asio::steady_timer timer_;
    std::mutex mutex_;
    std::size_t left_;
    /** @brief Empty once it ran. */
    OnEnd onEnd_;
};
