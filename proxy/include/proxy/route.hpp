#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace Proxy
{
    enum class ProxyKind
    {
        Socks5,
        HttpConnect
    };

    /** @brief curl's default for every kind of proxy, in the settings and for environment values without a port. */
    inline constexpr std::uint16_t defaultProxyPort = 1080u;

    /**
     * @brief The proxy one connect goes through, as decided from the settings or an environment variable.
     */
    struct ProxyRoute
    {
        ProxyKind kind{ProxyKind::Socks5};
        std::string host{};
        std::uint16_t port{defaultProxyPort};
        std::optional<std::string> user{};
        /** @brief From an environment variable, or filled in by the caller after asking the user. Never logged. */
        std::optional<std::string> password{};
        /** @brief The proxy looks up the target's name. Always the case for HTTP CONNECT. */
        bool remoteNameResolution{true};
        /** @brief "settings" or the name of the environment variable, for messages. */
        std::string source{};
    };

    /** @brief Where the tunnel leads: a host name, or an IPv4 or IPv6 address without brackets. */
    struct Target
    {
        std::string host{};
        std::uint16_t port{0u};
    };

    /**
     * @brief The route for messages and logs: kind, host, port and source, never user or password.
     */
    std::string describe(ProxyRoute const& route);
}
