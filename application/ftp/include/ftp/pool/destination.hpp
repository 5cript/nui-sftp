#pragma once

#include <ftp/client/control_connection.hpp>
#include <ftp/engine/resolver.hpp>
#include <proxy/route.hpp>
#include <remote_io/remote_error.hpp>

#include <boost/asio/awaitable.hpp>

#include <chrono>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>

namespace FileTransferProtocol
{
    /**
     * @brief Where the control connections of a session connect to.
     */
    struct Destination
    {
        /** @brief The server's addresses, the proxy's with a proxy. */
        Endpoints endpoints{};
        std::optional<ProxyPassage> proxy{};
    };

    using DestinationResult = std::expected<Destination, RemoteIo::RemoteError>;

    /**
     * @brief The same addresses and targets in any order, as a DNS round robin answers, are the same destination.
     */
    bool sameDestination(Destination const& first, Destination const& second);

    /**
     * @brief How many lookups lookUpDestination() makes at most for @p host with @p proxy, each within its timeout.
     */
    int lookupsFor(std::optional<Proxy::ProxyRoute> const& proxy, std::string const& host);

    /**
     * @brief Looks up where the server at @p host and @p port is reached: its addresses, or with @p proxy the
     *        proxy's, and the server's too when a SOCKS5 proxy takes addresses only. Each lookup within @p timeout,
     *        on the executor this runs on.
     *
     * @return The destination. The resolver's NoConnection, TimedOut after @p timeout, Cancelled, Failure for an
     *         exception, errors of the proxy's lookup naming the proxy.
     */
    boost::asio::awaitable<DestinationResult> lookUpDestination(
        std::shared_ptr<Resolver> resolver,
        std::string host,
        std::uint16_t port,
        std::optional<Proxy::ProxyRoute> proxy,
        std::chrono::milliseconds timeout
    );
}
