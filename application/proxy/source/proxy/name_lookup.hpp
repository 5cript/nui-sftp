#pragma once

#include <proxy/tunnel.hpp>

namespace Proxy::Detail
{
    /**
     * @brief @p host's addresses by @p lookup on a thread of its own, given up at @p deadline or a cancel through the
     *        cancellation slot: the thread's late result goes nowhere. An address needs no look-up.
     *
     * @param what Names the host in the messages, as in "the proxy".
     */
    boost::asio::awaitable<std::expected<Endpoints, ProxyError>>
    lookUp(std::string host, std::uint16_t port, std::string what, Clock::time_point deadline, NameLookup lookup);
}
