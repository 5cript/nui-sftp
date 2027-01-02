#pragma once

#include <proxy/proxy_error.hpp>
#include <proxy/route.hpp>

#include <chrono>
#include <cstddef>
#include <string>

namespace Proxy
{
    using Clock = std::chrono::steady_clock;

    /**
     * @brief The proxy gets the server's addresses, looked up by the caller: SOCKS5 without remote resolution and a
     *        server given by name.
     */
    bool looksUpLocally(ProxyRoute const& route, std::string const& host);

    /**
     * @brief The end of the handshake for the next of @p targetsLeft targets: its share of the time left until
     *        @p deadline, so a target the proxy never reaches leaves time for the rest.
     */
    Clock::time_point handshakeEnd(Clock::time_point deadline, std::size_t targetsLeft);

    /**
     * @brief A tunnel that failed with @p error leaves the next target a chance: the proxy reported the target
     *        unreachable, or the handshake ran out of its share before @p deadline.
     */
    bool triesNextTarget(ProxyError const& error, Clock::time_point deadline);
}
