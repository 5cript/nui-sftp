#pragma once

#include <persistence/state_core.hpp>

#include <optional>
#include <string>
#include <vector>

namespace Persistence
{
    /**
     * @brief How a session reaches its server: directly, through the proxy the environment variables name, or through
     *        the proxy of the settings.
     */
    enum class ProxyMode
    {
        None,
        Environment,
        Socks5,
        HttpConnect
    };
    BOOST_DESCRIBE_ENUM(ProxyMode, None, Environment, Socks5, HttpConnect)

    /**
     * @brief What an unset mode means: a proxy, also the one of the environment variables, is a choice of the user.
     */
    inline constexpr ProxyMode defaultProxyMode = ProxyMode::None;

    /**
     * @brief The proxy options of SSH and FTP sessions, shared by reference. The password is never stored.
     */
    struct ProxyOptions : public DefaultMissingMember
    {
        /** @brief Unset means defaultProxyMode. */
        std::optional<ProxyMode> mode{std::nullopt};
        std::optional<std::string> host{std::nullopt};
        /** @brief 1080 without one, as with curl. */
        std::optional<int> port{std::nullopt};
        std::optional<std::string> user{std::nullopt};
        /** @brief SOCKS5 only: the proxy looks up the server's name. */
        std::optional<bool> remoteNameResolution{std::nullopt};
        /** @brief The manual modes only: hosts connected to directly, NO_PROXY syntax per entry. */
        std::optional<std::vector<std::string>> bypassHosts{std::nullopt};
    };
    BOOST_DESCRIBE_STRUCT(ProxyOptions, (), (mode, host, port, user, remoteNameResolution, bypassHosts))
}
