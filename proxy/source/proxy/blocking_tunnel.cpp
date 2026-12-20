#include <proxy/tunnel.hpp>

#include <boost/asio/co_spawn.hpp>
#include <boost/asio/io_context.hpp>
#include <fmt/format.h>

#include <cstdint>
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
            std::optional<std::expected<Target, ProxyError>>& outcome
        )
        {
            outcome = co_await connectThrough(socket, std::move(route), std::move(target), deadline);
        }
    }

    std::expected<BlockingTunnel, ProxyError>
    connectThroughBlocking(ProxyRoute const& route, Target const& target, std::chrono::milliseconds timeout)
    {
        asio::io_context context{1};
        tcp::socket socket{context};
        std::optional<std::expected<Target, ProxyError>> outcome{};
        asio::co_spawn(
            context,
            connectInto(socket, route, target, Clock::now() + timeout, outcome),
            [](std::exception_ptr error)
            {
                if (error)
                    std::rethrow_exception(error);
            }
        );
        // Every step of the connect has a deadline, so the context runs out of work.
        context.run();
        if (!outcome || !*outcome)
            return std::unexpected(
                outcome ? std::move(*outcome).error()
                        : ProxyError{.kind = ProxyErrorKind::Cancelled, .message = "The connect did not finish"}
            );
        if (auto refusal = Detail::refusalOfHandle(static_cast<std::uint64_t>(socket.native_handle())))
        {
            boost::system::error_code ignored{};
            socket.close(ignored);
            return std::unexpected(std::move(*refusal));
        }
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

    namespace Detail
    {
        std::optional<ProxyError> refusalOfHandle(std::uint64_t handle)
        {
            constexpr std::uint64_t largestHandedOverHandle = 0xffffu;
            if (handle <= largestHandedOverHandle)
                return std::nullopt;
            return ProxyError{
                .kind = ProxyErrorKind::NoConnection,
                .message = fmt::format(
                    "The system gave the connection to the proxy the socket {}, libssh only takes sockets up to 65535",
                    handle
                )
            };
        }
    }
}
