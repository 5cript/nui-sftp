#pragma once

#include <proxy/proxy_error.hpp>
#include <proxy/route.hpp>
#include <proxy/targets.hpp>

#include <boost/asio/awaitable.hpp>
#include <boost/asio/ip/tcp.hpp>

#include <chrono>
#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace Proxy
{
    /**
     * @brief Asks the proxy for a tunnel to @p target over @p socket, which the caller connected to the proxy and
     *        owns. Its close() and the coroutine's cancellation slot end the handshake with Cancelled, which never
     *        throws. Reads nothing behind the proxy's answer, so the target's first bytes stay in the socket. The
     *        caller closes the socket after a failure.
     */
    boost::asio::awaitable<std::expected<void, ProxyError>>
    handshake(boost::asio::ip::tcp::socket& socket, ProxyRoute route, Target target, Clock::time_point deadline);

    /**
     * @brief Looks up the proxy, connects to its addresses in turn, each with its share of the time left, then
     *        handshake(). Only a failed TCP connect moves on to the next address, an answer of the proxy ends the
     *        attempt. A SOCKS5 route that looks names up locally gets the target's addresses here and tries them in
     *        turn, each through a new connection, as long as the last one leaves the next a chance. Names are
     *        looked up on a thread of their own, given up at the deadline or a cancel. The cancellation slot ends
     *        every step with Cancelled, which never throws. Error messages say "the proxy", the caller names it with
     *        describe(). Each target's handshake gets its share of the time left, see triesNextTarget().
     *
     * @param socket The caller's. Its close() ends the TCP connect and the handshake, not a look-up before them.
     *               Closed after a failure.
     * @return The target the tunnel leads to: an address when the name was looked up here.
     */
    boost::asio::awaitable<std::expected<Target, ProxyError>>
    connectThrough(boost::asio::ip::tcp::socket& socket, ProxyRoute route, Target target, Clock::time_point deadline);

    struct BlockingTunnel
    {
        /** @brief The caller's from now on. Below 0x10000, as SSH_OPTIONS_FD keeps only 16 bits. */
        boost::asio::ip::tcp::socket::native_handle_type socket;
        Target target;
    };

    /**
     * @brief connectThrough() on an io_context of its own, for code that may not wait on the application's executor.
     *        Returns once the tunnel stands or @p timeout passed, also while a name look-up still runs.
     *
     * @return The released socket, or NoConnection for one whose handle is above 0xffff.
     */
    std::expected<BlockingTunnel, ProxyError>
    connectThroughBlocking(ProxyRoute const& route, Target const& target, std::chrono::milliseconds timeout);

    namespace Detail
    {
        using Endpoints = std::vector<boost::asio::ip::tcp::endpoint>;

        /** @brief A blocking name look-up, run on a thread of its own: the addresses, or why there are none. */
        using NameLookup = std::function<std::expected<Endpoints, std::string>(std::string const&, std::uint16_t)>;

        /** @brief The system's resolver. */
        std::expected<Endpoints, std::string> systemNameLookup(std::string const& host, std::uint16_t port);

        /** @brief connectThrough() with its own name look-up. */
        boost::asio::awaitable<std::expected<Target, ProxyError>> connectThrough(
            boost::asio::ip::tcp::socket& socket,
            ProxyRoute route,
            Target target,
            Clock::time_point deadline,
            NameLookup lookup
        );

        /** @brief connectThroughBlocking() with its own name look-up. */
        std::expected<BlockingTunnel, ProxyError> connectThroughBlocking(
            ProxyRoute const& route,
            Target const& target,
            std::chrono::milliseconds timeout,
            NameLookup lookup
        );

        /** @brief NoConnection for a handle libssh would cut to 16 bits, SSH_OPTIONS_FD keeps `fd & 0xffff`. */
        std::optional<ProxyError> refusalOfHandle(std::uint64_t handle);
    }
}
