#include <proxy/http_connect_codec.hpp>
#include <proxy/socks5_codec.hpp>
#include <proxy/tunnel.hpp>

#include <boost/asio/as_tuple.hpp>
#include <boost/asio/cancel_after.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/this_coro.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <boost/asio/write.hpp>
#include <fmt/format.h>

#include <array>
#include <optional>
#include <vector>

namespace Proxy
{
    namespace
    {
        namespace asio = boost::asio;
        using asio::ip::tcp;
        using Result = std::expected<void, ProxyError>;

        inline constexpr auto useTuple = asio::as_tuple(asio::use_awaitable);
        /** @brief Holds the longest SOCKS5 answer, a name of 255 bytes with its port. */
        constexpr std::size_t chunkSize = 4096u;

        std::unexpected<ProxyError> failure(ProxyErrorKind kind, std::string message)
        {
            return std::unexpected(ProxyError{.kind = kind, .message = std::move(message)});
        }

        Clock::duration timeLeft(Clock::time_point deadline)
        {
            return std::max(deadline - Clock::now(), Clock::duration::zero());
        }

        asio::awaitable<bool> cancelled()
        {
            const auto state = co_await asio::this_coro::cancellation_state;
            co_return state.cancelled() != asio::cancellation_type::none;
        }

        /** @brief Why a read or write of the handshake failed. */
        ProxyError handshakeError(boost::system::error_code error, Clock::time_point deadline)
        {
            if (Clock::now() >= deadline)
                return {.kind = ProxyErrorKind::TimedOut, .message = "The proxy did not answer in time"};
            if (error == asio::error::operation_aborted || error == asio::error::bad_descriptor)
                return {.kind = ProxyErrorKind::Cancelled, .message = "The connection to the proxy was closed"};
            if (error == asio::error::eof)
                return {
                    .kind = ProxyErrorKind::Refused, .message = "The proxy closed the connection during the handshake"
                };
            return {
                .kind = ProxyErrorKind::Refused,
                .message = fmt::format("The connection to the proxy broke during the handshake: {}", error.message())
            };
        }

        asio::awaitable<Result> send(tcp::socket& socket, std::string output, Clock::time_point deadline)
        {
            if (output.empty())
                co_return Result{};
            const auto [error, written] = co_await asio::async_write(
                socket, asio::buffer(output), asio::cancel_after(timeLeft(deadline), useTuple)
            );
            if (co_await cancelled())
                co_return failure(ProxyErrorKind::Cancelled, "The connect was cancelled");
            if (error)
                co_return std::unexpected(handshakeError(error, deadline));
            co_return Result{};
        }

        asio::awaitable<Result> runSocks5(tcp::socket& socket, Socks5Codec codec, Clock::time_point deadline)
        {
            std::array<char, chunkSize> chunk{};
            while (!codec.result())
            {
                if (const auto sent = co_await send(socket, codec.takeOutput(), deadline); !sent)
                    co_return sent;
                const auto [error, count] = co_await socket.async_read_some(
                    asio::buffer(chunk.data(), std::min(codec.bytesWanted(), chunk.size())),
                    asio::cancel_after(timeLeft(deadline), useTuple)
                );
                if (co_await cancelled())
                    co_return failure(ProxyErrorKind::Cancelled, "The connect was cancelled");
                if (error)
                    co_return std::unexpected(handshakeError(error, deadline));
                codec.feed({chunk.data(), count});
            }
            co_return *codec.result();
        }

        asio::awaitable<Result> runHttpConnect(tcp::socket& socket, HttpConnectCodec codec, Clock::time_point deadline)
        {
            if (const auto sent = co_await send(socket, codec.takeOutput(), deadline); !sent)
                co_return sent;
            std::array<char, chunkSize> chunk{};
            while (!codec.result())
            {
                const auto [peekError, peeked] = co_await socket.async_receive(
                    asio::buffer(chunk), tcp::socket::message_peek, asio::cancel_after(timeLeft(deadline), useTuple)
                );
                if (co_await cancelled())
                    co_return failure(ProxyErrorKind::Cancelled, "The connect was cancelled");
                if (peekError)
                    co_return std::unexpected(handshakeError(peekError, deadline));
                // A peek that sees the connection's end gets no bytes, and no error everywhere.
                if (peeked == 0u)
                    co_return std::unexpected(handshakeError(asio::error::eof, deadline));
                const auto take = codec.consume({chunk.data(), peeked});
                const auto [readError, read] = co_await asio::async_read(
                    socket, asio::buffer(chunk.data(), take), asio::cancel_after(timeLeft(deadline), useTuple)
                );
                if (co_await cancelled())
                    co_return failure(ProxyErrorKind::Cancelled, "The connect was cancelled");
                if (readError)
                    co_return std::unexpected(handshakeError(readError, deadline));
            }
            co_return *codec.result();
        }

        bool isAddress(std::string const& host)
        {
            boost::system::error_code error{};
            boost::asio::ip::make_address(host, error);
            return !error;
        }

        /** @brief The addresses of @p host, or why there are none. */
        asio::awaitable<std::expected<std::vector<tcp::endpoint>, ProxyError>>
        lookUp(std::string host, std::uint16_t port, std::string_view what, Clock::time_point deadline)
        {
            tcp::resolver resolver{co_await asio::this_coro::executor};
            const auto [error, results] = co_await resolver.async_resolve(
                host, std::to_string(port), asio::cancel_after(timeLeft(deadline), useTuple)
            );
            if (co_await cancelled())
                co_return failure(ProxyErrorKind::Cancelled, "The connect was cancelled");
            if (Clock::now() >= deadline)
                co_return failure(ProxyErrorKind::TimedOut, fmt::format("Looking up {} {} took too long", what, host));
            if (error || results.empty())
                co_return failure(
                    ProxyErrorKind::NoConnection,
                    fmt::format("Looking up {} {} failed: {}", what, host, error.message())
                );
            std::vector<tcp::endpoint> endpoints{};
            for (auto const& entry : results)
                endpoints.push_back(entry.endpoint());
            co_return endpoints;
        }

        /** @brief One tunnel to @p target: the proxy's addresses in turn, then the handshake. */
        asio::awaitable<Result> tunnelTo(
            tcp::socket& socket,
            std::vector<tcp::endpoint> const& proxyEndpoints,
            ProxyRoute const& route,
            Target const& target,
            Clock::time_point deadline
        )
        {
            boost::system::error_code lastError{};
            for (std::size_t index = 0u; index < proxyEndpoints.size() && Clock::now() < deadline; ++index)
            {
                // Each address gets its share of the time left, so one that never answers leaves time for the rest.
                const auto share = timeLeft(deadline) / static_cast<Clock::rep>(proxyEndpoints.size() - index);
                boost::system::error_code ignored{};
                socket.close(ignored);
                const auto [error] =
                    co_await socket.async_connect(proxyEndpoints[index], asio::cancel_after(share, useTuple));
                if (co_await cancelled())
                    co_return failure(ProxyErrorKind::Cancelled, "The connect was cancelled");
                if (!error)
                    co_return co_await handshake(socket, route, target, deadline);
                lastError = error;
            }
            if (Clock::now() >= deadline)
                co_return failure(
                    ProxyErrorKind::TimedOut, fmt::format("No connection to the {} in time", describe(route))
                );
            co_return failure(
                ProxyErrorKind::NoConnection,
                fmt::format("Could not connect to the {}: {}", describe(route), lastError.message())
            );
        }
    }

    asio::awaitable<std::expected<void, ProxyError>>
    handshake(tcp::socket& socket, ProxyRoute route, Target target, Clock::time_point deadline)
    {
        if (route.kind == ProxyKind::Socks5)
        {
            auto codec = Socks5Codec::open(route, target);
            if (!codec)
                co_return std::unexpected(std::move(codec).error());
            co_return co_await runSocks5(socket, std::move(*codec), deadline);
        }
        auto codec = HttpConnectCodec::open(route, target);
        if (!codec)
            co_return std::unexpected(std::move(codec).error());
        co_return co_await runHttpConnect(socket, std::move(*codec), deadline);
    }

    asio::awaitable<std::expected<Target, ProxyError>>
    connectThrough(tcp::socket& socket, ProxyRoute route, Target target, Clock::time_point deadline)
    {
        const auto closeAfter = [&socket](ProxyError error)
        {
            boost::system::error_code ignored{};
            socket.close(ignored);
            return std::unexpected(std::move(error));
        };
        const auto proxyEndpoints = co_await lookUp(route.host, route.port, "the proxy", deadline);
        if (!proxyEndpoints)
            co_return closeAfter(proxyEndpoints.error());

        std::vector<Target> targets{target};
        if (route.kind == ProxyKind::Socks5 && !route.remoteNameResolution && !isAddress(target.host))
        {
            const auto addresses = co_await lookUp(target.host, target.port, "the server", deadline);
            if (!addresses)
                co_return closeAfter(addresses.error());
            targets.clear();
            for (auto const& address : *addresses)
                targets.push_back(Target{.host = address.address().to_string(), .port = target.port});
        }

        std::optional<ProxyError> lastError{};
        bool nextTarget = true;
        for (std::size_t index = 0u; index < targets.size() && nextTarget; ++index)
        {
            const auto tunnel = co_await tunnelTo(socket, *proxyEndpoints, route, targets[index], deadline);
            if (tunnel)
                co_return targets[index];
            lastError = tunnel.error();
            nextTarget = tunnel.error().kind == ProxyErrorKind::TargetUnreachable && Clock::now() < deadline;
        }
        co_return closeAfter(
            lastError.value_or(ProxyError{.kind = ProxyErrorKind::TimedOut, .message = "No time left"})
        );
    }
}
