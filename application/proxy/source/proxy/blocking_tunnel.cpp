#include <proxy/tunnel.hpp>

#include <boost/asio/co_spawn.hpp>
#include <boost/asio/io_context.hpp>
#include <fmt/format.h>

#include <exception>
#include <optional>

namespace Proxy
{
    namespace
    {
        namespace asio = boost::asio;
        using asio::ip::tcp;

        /** @brief A coroutine of its own, as a lambda's captures would end before its frame does. */
        asio::awaitable<void> connectInto(
            tcp::socket& socket,
            ProxyRoute route,
            Target target,
            Clock::time_point deadline,
            Detail::NameLookup lookup,
            std::optional<std::expected<Target, ProxyError>>& outcome
        )
        {
            outcome = co_await Detail::connectThrough(
                socket, std::move(route), std::move(target), deadline, std::move(lookup)
            );
        }
    }

    std::expected<BlockingTunnel, ProxyError>
    connectThroughBlocking(ProxyRoute const& route, Target const& target, std::chrono::milliseconds timeout)
    {
        return Detail::connectThroughBlocking(route, target, timeout, Detail::systemNameLookup);
    }

    std::expected<BlockingTunnel, ProxyError> Detail::connectThroughBlocking(
        ProxyRoute const& route,
        Target const& target,
        std::chrono::milliseconds timeout,
        NameLookup lookup
    )
    {
        asio::io_context context{1};
        tcp::socket socket{context};
        std::optional<std::expected<Target, ProxyError>> outcome{};
        asio::co_spawn(
            context,
            connectInto(socket, route, target, Clock::now() + timeout, std::move(lookup), outcome),
            [](std::exception_ptr error)
            {
                if (error)
                    std::rethrow_exception(error);
            }
        );
        // Every step has a deadline and look-ups are given up at it, so the context runs out of work in time.
        context.run();
        if (!outcome || !*outcome)
            return std::unexpected(
                outcome ? std::move(*outcome).error()
                        : ProxyError{.kind = ProxyErrorKind::Cancelled, .message = "The connect did not finish"}
            );
        boost::system::error_code releaseError{};
        const auto handle = socket.release(releaseError);
        if (releaseError)
            return std::unexpected(
                ProxyError{
                    .kind = ProxyErrorKind::NoConnection,
                    .message =
                        fmt::format("The connection to the proxy cannot be handed over: {}", releaseError.message())
                }
            );
        return BlockingTunnel{.socket = handle, .target = std::move(**outcome)};
    }
}
