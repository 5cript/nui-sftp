#pragma once

#include <proxy/proxy_error.hpp>

#include <boost/asio/cancellation_state.hpp>

namespace Proxy::Detail
{
    /**
     * @brief Reads the state co_awaited from this_coro::cancellation_state, which never throws. Co_awaiting an
     *        operation or another awaitable after a cancel throws while throw_if_cancelled is on, the default.
     */
    inline bool isCancelled(boost::asio::cancellation_state const& state)
    {
        return state.cancelled() != boost::asio::cancellation_type::none;
    }

    inline ProxyError cancelledError()
    {
        return {.kind = ProxyErrorKind::Cancelled, .message = "The connect was cancelled"};
    }
}
