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

    /**
     * @brief The proxy a connect to @p targetHost goes through, nothing for a direct connect. From the environment:
     *        FTP reads ftp_proxy, FTP_PROXY, all_proxy, ALL_PROXY, SSH all_proxy, ALL_PROXY, the first one set wins,
     *        no_proxy or NO_PROXY lists the hosts connected to directly.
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
