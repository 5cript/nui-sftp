#include "cancellation.hpp"
#include "name_lookup.hpp"

#include <proxy/http_connect_codec.hpp>
#include <proxy/socks5_codec.hpp>
#include <proxy/targets.hpp>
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

        /** @brief The caller's close() ended the operation. Windows has further codes for it than the abort. */
        bool closedByCaller(tcp::socket const& socket, boost::system::error_code error)
        {
            return !socket.is_open() || error == asio::error::operation_aborted || error == asio::error::bad_descriptor;
        }

        /** @brief Why a read or write of the handshake failed. */
        ProxyError
        handshakeError(tcp::socket const& socket, boost::system::error_code error, Clock::time_point deadline)
        {
            if (Clock::now() >= deadline)
                return {.kind = ProxyErrorKind::TimedOut, .message = "The proxy did not answer in time"};
            if (closedByCaller(socket, error))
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
            if (Detail::isCancelled(co_await asio::this_coro::cancellation_state))
                co_return std::unexpected(Detail::cancelledError());
            if (error)
                co_return std::unexpected(handshakeError(socket, error, deadline));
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
                if (Detail::isCancelled(co_await asio::this_coro::cancellation_state))
                    co_return std::unexpected(Detail::cancelledError());
                if (error)
                    co_return std::unexpected(handshakeError(socket, error, deadline));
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
                if (Detail::isCancelled(co_await asio::this_coro::cancellation_state))
                    co_return std::unexpected(Detail::cancelledError());
                if (peekError)
                    co_return std::unexpected(handshakeError(socket, peekError, deadline));
                // Asio reports the end as eof; a peek of nothing would otherwise loop without end.
                if (peeked == 0u)
                    co_return std::unexpected(handshakeError(socket, asio::error::eof, deadline));
                const auto take = codec.consume({chunk.data(), peeked});
                const auto [readError, read] = co_await asio::async_read(
                    socket, asio::buffer(chunk.data(), take), asio::cancel_after(timeLeft(deadline), useTuple)
                );
                if (Detail::isCancelled(co_await asio::this_coro::cancellation_state))
                    co_return std::unexpected(Detail::cancelledError());
                if (readError)
                    co_return std::unexpected(handshakeError(socket, readError, deadline));
            }
            co_return *codec.result();
        }

        /**
         * @brief One tunnel to @p target: the proxy's addresses in turn, then the handshake with its share of the time
         *        left for @p targetsLeft targets.
         */
        asio::awaitable<Result> tunnelTo(
            tcp::socket& socket,
            std::vector<tcp::endpoint> const& proxyEndpoints,
            ProxyRoute const& route,
            Target const& target,
            Clock::time_point deadline,
            std::size_t targetsLeft
        )
        {
            boost::system::error_code lastError{};
            for (std::size_t index = 0u; index < proxyEndpoints.size() && Clock::now() < deadline; ++index)
            {
                // Each address gets its share of the time left, so one that never answers leaves time for the rest.
                const auto share = timeLeft(deadline) / static_cast<Clock::rep>(proxyEndpoints.size() - index);
                const auto shareEnd = Clock::now() + share;
                boost::system::error_code ignored{};
                socket.close(ignored);
                // Opened here, a connect that cannot open the socket would look like the caller's close().
                if (socket.open(proxyEndpoints[index].protocol(), lastError))
                    continue;
                const auto [error] =
                    co_await socket.async_connect(proxyEndpoints[index], asio::cancel_after(share, useTuple));
                if (Detail::isCancelled(co_await asio::this_coro::cancellation_state))
                    co_return std::unexpected(Detail::cancelledError());
                if (!error)
                    co_return co_await handshake(socket, route, target, handshakeEnd(deadline, targetsLeft));
                // Before its share ran out, only the caller's close() aborts the connect.
                if (closedByCaller(socket, error) && Clock::now() < shareEnd)
                    co_return failure(ProxyErrorKind::Cancelled, "The connection to the proxy was closed");
                lastError = error;
            }
            if (Clock::now() >= deadline)
                co_return failure(ProxyErrorKind::TimedOut, "No connection to the proxy in time");
            co_return failure(
                ProxyErrorKind::NoConnection, fmt::format("Could not connect to the proxy: {}", lastError.message())
            );
        }
    }

    asio::awaitable<std::expected<void, ProxyError>>
    handshake(tcp::socket& socket, ProxyRoute route, Target target, Clock::time_point deadline)
    {
        if (Detail::isCancelled(co_await asio::this_coro::cancellation_state))
            co_return std::unexpected(Detail::cancelledError());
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
        co_return co_await Detail::connectThrough(
            socket, std::move(route), std::move(target), deadline, Detail::systemNameLookup
        );
    }

    asio::awaitable<std::expected<Target, ProxyError>> Detail::connectThrough(
        tcp::socket& socket,
        ProxyRoute route,
        Target target,
        Clock::time_point deadline,
        NameLookup lookup
    )
    {
        const auto closeAfter = [&socket](ProxyError error)
        {
            boost::system::error_code ignored{};
            socket.close(ignored);
            return std::unexpected(std::move(error));
        };
        const auto proxyEndpoints = co_await lookUp(route.host, route.port, "the proxy", deadline, lookup);
        if (!proxyEndpoints)
            co_return closeAfter(proxyEndpoints.error());

        std::vector<Target> targets{target};
        if (looksUpLocally(route, target.host))
        {
            const auto addresses = co_await lookUp(target.host, target.port, "the server", deadline, lookup);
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
            const auto tunnel =
                co_await tunnelTo(socket, *proxyEndpoints, route, targets[index], deadline, targets.size() - index);
            if (tunnel)
                co_return targets[index];
            lastError = tunnel.error();
            nextTarget = triesNextTarget(tunnel.error(), deadline);
        }
        co_return closeAfter(
            lastError.value_or(ProxyError{.kind = ProxyErrorKind::TimedOut, .message = "No time left"})
        );
    }
}
