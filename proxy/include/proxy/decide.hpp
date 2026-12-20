#pragma once

#include <proxy/route.hpp>

#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace Proxy
{
    enum class ProxyMode
    {
        None,
        Environment,
        Socks5,
        HttpConnect
    };

    /**
     * @brief The proxy settings of a session, resolved through its groups. Stands in for the persistence type until
     *        that exists; unset members take their defaults in decide().
     */
    struct ProxySettings
    {
        /** @brief Unset means Environment. */
        std::optional<ProxyMode> mode{};
        std::optional<std::string> host{};
        std::optional<int> port{};
        std::optional<std::string> user{};
        /** @brief SOCKS5 only, on when unset. */
        std::optional<bool> remoteNameResolution{};
        /** @brief The manual modes only, NO_PROXY syntax per entry. */
        std::optional<std::vector<std::string>> bypassHosts{};
    };

    enum class Protocol
    {
        Ssh,
        Ftp
    };

    /** @brief The value of an environment variable, nothing for an unset or empty one. */
    using EnvironmentLookup = std::function<std::optional<std::string>(std::string const& name)>;

    /**
     * @brief The proxy a connect to @p targetHost goes through, nothing for a direct connect. From the environment:
     *        FTP reads ftp_proxy, FTP_PROXY, all_proxy, ALL_PROXY, SSH all_proxy, ALL_PROXY, the first one set wins,
     *        no_proxy or NO_PROXY lists the hosts connected to directly.
     *
     * @return Why no connect may happen: an unusable variable or setting. Never a silent direct connect.
     */
    std::expected<std::optional<ProxyRoute>, std::string> decide(
        ProxySettings const& settings,
        Protocol protocol,
        std::string const& targetHost,
        EnvironmentLookup const& lookup
    );
}
