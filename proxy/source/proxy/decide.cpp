#include <proxy/bypass.hpp>
#include <proxy/decide.hpp>
#include <proxy/environment_url.hpp>

#include <fmt/format.h>
#include <gimo.hpp>
#include <gimo_ext/std-expected.hpp>

#include <array>
#include <span>

namespace Proxy
{
    namespace
    {
        constexpr std::array<char const*, 4> ftpVariables{"ftp_proxy", "FTP_PROXY", "all_proxy", "ALL_PROXY"};
        constexpr std::array<char const*, 2> sshVariables{"all_proxy", "ALL_PROXY"};
        constexpr std::array<char const*, 2> noProxyVariables{"no_proxy", "NO_PROXY"};
        constexpr std::string_view settingsSource = "settings";

        /** @brief The first of @p names that is set and not empty. */
        std::optional<EnvironmentVariable>
        firstSet(std::span<char const* const> names, EnvironmentLookup const& lookup)
        {
            for (auto const* name : names)
            {
                auto value = lookup(name);
                if (value && !value->empty())
                    return EnvironmentVariable{.name = name, .value = std::move(*value)};
            }
            return std::nullopt;
        }

        std::expected<std::optional<ProxyRoute>, std::string>
        fromEnvironment(Protocol protocol, std::string const& targetHost, EnvironmentLookup const& lookup)
        {
            const auto proxy = proxyVariable(protocol, lookup);
            if (!proxy)
                return std::nullopt;
            if (const auto noProxy = noProxyVariable(lookup);
                noProxy && bypasses(bypassEntriesOf(noProxy->value), targetHost))
                return std::nullopt;
            return parseProxyUrl(proxy->value, proxy->name) >>=
                gimo::and_map(
                    [](ProxyRoute route)
                    {
                        return std::optional<ProxyRoute>{std::move(route)};
                    }
                ) |
                gimo::or_map_error(&ProxyUrlError::toString);
        }

        std::expected<std::optional<ProxyRoute>, std::string>
        fromSettings(Persistence::ProxyOptions const& options, ProxyKind kind, std::string const& targetHost)
        {
            if (!options.host || options.host->empty())
                return std::unexpected(std::string{"The proxy settings name no proxy host"});
            const auto port = options.port.value_or(defaultProxyPort);
            if (port < 1 || port > 65535)
                return std::unexpected(fmt::format("The proxy port {} is not a number from 1 to 65535", port));
            if (options.bypassHosts && bypasses(*options.bypassHosts, targetHost))
                return std::nullopt;
            ProxyRoute route{};
            route.kind = kind;
            route.host = *options.host;
            if (route.host.size() > 2u && route.host.front() == '[' && route.host.back() == ']')
                route.host = route.host.substr(1u, route.host.size() - 2u);
            route.port = static_cast<std::uint16_t>(port);
            if (options.user && !options.user->empty())
                route.user = options.user;
            route.remoteNameResolution = kind == ProxyKind::HttpConnect || options.remoteNameResolution.value_or(true);
            route.source = std::string{settingsSource};
            return route;
        }
    }

    std::optional<EnvironmentVariable> proxyVariable(Protocol protocol, EnvironmentLookup const& lookup)
    {
        if (protocol == Protocol::Ftp)
            return firstSet(ftpVariables, lookup);
        return firstSet(sshVariables, lookup);
    }

    std::optional<EnvironmentVariable> noProxyVariable(EnvironmentLookup const& lookup)
    {
        return firstSet(noProxyVariables, lookup);
    }

    std::expected<std::optional<ProxyRoute>, std::string> decide(
        Persistence::ProxyOptions const& options,
        Protocol protocol,
        std::string const& targetHost,
        EnvironmentLookup const& lookup
    )
    {
        switch (options.mode.value_or(Persistence::defaultProxyMode))
        {
            case Persistence::ProxyMode::None:
                return std::nullopt;
            case Persistence::ProxyMode::Environment:
                return fromEnvironment(protocol, targetHost, lookup);
            case Persistence::ProxyMode::Socks5:
                return fromSettings(options, ProxyKind::Socks5, targetHost);
            case Persistence::ProxyMode::HttpConnect:
                return fromSettings(options, ProxyKind::HttpConnect, targetHost);
        }
        return std::unexpected(std::string{"Unknown proxy mode"});
    }
}
