#include <ftp/pool/destination.hpp>
#include <ftp/client/without_throwing.hpp>
#include "../client/client_support.hpp"

#include <boost/asio/cancel_after.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/ip/address.hpp>
#include <boost/asio/this_coro.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <fmt/format.h>

#include <algorithm>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace FileTransferProtocol
{
    namespace
    {
        namespace asio = boost::asio;
        using Detail::errorOf;
        using Detail::isCancelled;
        using RemoteIo::RemoteErrorKind;

        /**
         * @brief One lookup within @p timeout. A timeout ends it as TimedOut, a cancel as Cancelled.
         *
         * @param what "the server", for the messages.
         */
        asio::awaitable<ResolveResult> lookUp(
            std::shared_ptr<Resolver> resolver,
            std::string host,
            std::uint16_t port,
            std::chrono::milliseconds timeout,
            std::string_view what
        )
        {
            const auto executor = co_await asio::this_coro::executor;
            auto [exception, found] = co_await asio::co_spawn(
                executor,
                Detail::withoutThrowing(resolver->resolve(std::move(host), port, asio::use_awaitable)),
                asio::cancel_after(timeout, Detail::useTuple)
            );
            if (exception)
            {
                co_return std::unexpected(errorOf(
                    RemoteErrorKind::Failure,
                    fmt::format("The lookup of {} ended with an exception: {}", what, Utility::errorMessage(exception))
                ));
            }
            const auto cancelledHere = isCancelled(co_await asio::this_coro::cancellation_state);
            if (cancelledHere && !found)
                co_return std::unexpected(
                    errorOf(RemoteErrorKind::Cancelled, fmt::format("The lookup of {} was cancelled", what))
                );
            if (!found && found.error().kind == RemoteErrorKind::Cancelled)
                co_return std::unexpected(
                    errorOf(RemoteErrorKind::TimedOut, fmt::format("The lookup of {} took too long", what))
                );
            co_return std::move(found);
        }

        bool isAddress(std::string const& host)
        {
            boost::system::error_code error{};
            std::ignore = asio::ip::make_address(host, error);
            return !error;
        }

        /** @brief The proxy is given addresses, which are looked up here. */
        bool looksUpTheServer(Proxy::ProxyRoute const& route, std::string const& host)
        {
            return route.kind == Proxy::ProxyKind::Socks5 && !route.remoteNameResolution && !isAddress(host);
        }

        bool sameTarget(Proxy::Target const& first, Proxy::Target const& second)
        {
            return first.host == second.host && first.port == second.port;
        }
    }

    bool sameDestination(Destination const& first, Destination const& second)
    {
        if (!std::ranges::is_permutation(first.endpoints, second.endpoints))
            return false;
        if (first.proxy.has_value() != second.proxy.has_value())
            return false;
        return !first.proxy || std::ranges::is_permutation(first.proxy->targets, second.proxy->targets, sameTarget);
    }

    int lookupsFor(std::optional<Proxy::ProxyRoute> const& proxy)
    {
        if (proxy && proxy->kind == Proxy::ProxyKind::Socks5 && !proxy->remoteNameResolution)
            return 2;
        return 1;
    }

    asio::awaitable<DestinationResult> lookUpDestination(
        std::shared_ptr<Resolver> resolver,
        std::string host,
        std::uint16_t port,
        std::optional<Proxy::ProxyRoute> proxy,
        std::chrono::milliseconds timeout
    )
    {
        if (!proxy)
        {
            auto found = co_await lookUp(std::move(resolver), std::move(host), port, timeout, "the server");
            if (!found)
                co_return std::unexpected(std::move(found).error());
            co_return Destination{.endpoints = std::move(*found)};
        }

        const auto proxyName = fmt::format("the {}", Proxy::describe(*proxy));
        auto proxyEndpoints = co_await lookUp(resolver, proxy->host, proxy->port, timeout, proxyName);
        if (!proxyEndpoints)
            co_return std::unexpected(Detail::throughProxy(std::move(proxyEndpoints).error(), *proxy));
        if (!looksUpTheServer(*proxy, host))
            co_return Destination{
                .endpoints = std::move(*proxyEndpoints),
                .proxy = ProxyPassage{.route = std::move(*proxy), .targets = {{.host = std::move(host), .port = port}}},
            };

        if (isCancelled(co_await asio::this_coro::cancellation_state))
            co_return std::unexpected(errorOf(RemoteErrorKind::Cancelled, "The lookup of the server was cancelled"));
        const auto serverEndpoints = co_await lookUp(std::move(resolver), std::move(host), port, timeout, "the server");
        if (!serverEndpoints)
            co_return std::unexpected(serverEndpoints.error());
        std::vector<Proxy::Target> targets{};
        for (auto const& endpoint : *serverEndpoints)
            targets.push_back({.host = endpoint.address().to_string(), .port = port});
        co_return Destination{
            .endpoints = std::move(*proxyEndpoints),
            .proxy = ProxyPassage{.route = std::move(*proxy), .targets = std::move(targets)},
        };
    }
}
