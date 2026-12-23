#pragma once

#include <proxy/route.hpp>

#include <persistence/state/proxy_options.hpp>

#include <expected>
#include <functional>
#include <optional>
#include <string>

namespace Proxy
{
    enum class Protocol
    {
        Ssh,
        Ftp
    };

    /** @brief The value of an environment variable, nothing for an unset or empty one. */
    using EnvironmentLookup = std::function<std::optional<std::string>(std::string const& name)>;

    struct EnvironmentVariable
    {
        std::string name{};
        std::string value{};
    };

    /**
     * @brief The variable sessions of @p protocol take their proxy from: the first one set of ftp_proxy, FTP_PROXY,
     *        all_proxy, ALL_PROXY for FTP and of all_proxy, ALL_PROXY for SSH.
     */
    std::optional<EnvironmentVariable> proxyVariable(Protocol protocol, EnvironmentLookup const& lookup);

    /** @brief The variable that lists the hosts connected to directly: no_proxy, else NO_PROXY. */
    std::optional<EnvironmentVariable> noProxyVariable(EnvironmentLookup const& lookup);

    /**
     * @brief The proxy a connect to @p targetHost goes through, nothing for a direct connect. From the environment
     *        it is the one of proxyVariable(), unless noProxyVariable() lists the host.
     *
     * @param options The session's, resolved through its group. Unset members take their defaults here.
     * @return Why no connect may happen: an unusable variable or setting. Never a silent direct connect.
     */
    std::expected<std::optional<ProxyRoute>, std::string> decide(
        Persistence::ProxyOptions const& options,
        Protocol protocol,
        std::string const& targetHost,
        EnvironmentLookup const& lookup
    );
}
