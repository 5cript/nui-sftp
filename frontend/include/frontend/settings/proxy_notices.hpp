#pragma once

#include <persistence/state/proxy_options.hpp>
#include <shared_data/proxy_environment.hpp>

#include <optional>
#include <string>
#include <vector>

/**
 * @brief The protocols that proxy options apply to: that of one session, or both for a group.
 */
enum class ProxyProtocols
{
    Ssh,
    Ftp,
    Both
};

/**
 * @brief What the proxy settings tell the user about the values they show.
 */
struct ProxyNotice
{
    enum class Kind
    {
        /** @brief The environment names a proxy: its url and the variable. */
        EnvironmentProxy,
        /** @brief The environment names a proxy no session can use: the problem. */
        EnvironmentUnusable,
        /** @brief The environment names a proxy, but only for the other protocol. */
        EnvironmentDirect,
        /** @brief The environment names no proxy. */
        EnvironmentEmpty,
        /** @brief The hosts the environment excepts from its proxy. */
        EnvironmentExceptions,
        /** @brief A ProxyJump or ProxyCommand is used instead of the proxy of the environment. */
        JumpInsteadOfProxy,
        /** @brief The settings name no proxy host, which every connect refuses. */
        HostMissing,
        /** @brief A ProxyJump or ProxyCommand together with a proxy of the settings, which no connect allows. */
        JumpRefused,
        /** @brief Like JumpRefused, but for the hosts that are connected to without the proxy. */
        JumpRefusedWithExceptions,
        /** @brief The proxy receives user name and password unencrypted. */
        CredentialsUnencrypted,
        /** @brief The proxy may look up another server for an FTP data connection. */
        DataConnectionServer
    };

    Kind kind;
    ProxyProtocols protocols{ProxyProtocols::Both};
    /** @brief The values the text names, as listed at the kind. */
    std::vector<std::string> arguments{};

    bool operator==(ProxyNotice const&) const = default;
};

/**
 * @brief The proxy settings in effect, own or inherited.
 */
struct ProxyFacts
{
    Persistence::ProxyMode mode{Persistence::ProxyMode::Environment};
    ProxyProtocols protocols{ProxyProtocols::Both};
    /** @brief Nothing until the backend replied. */
    std::optional<SharedData::ProxyEnvironment> environment{};
    bool hasHost{false};
    bool hasUser{false};
    bool hasBypassHosts{false};
    bool remoteNameResolution{true};
    /** @brief The SSH options of the session set a ProxyJump or ProxyCommand. */
    bool hasJump{false};
};

/**
 * @brief The notices to show for @p facts, in their order.
 */
std::vector<ProxyNotice> proxyNotices(ProxyFacts const& facts);

/**
 * @brief Whether @p option, a ProxyJump or ProxyCommand, applies. "none" turns it off.
 */
bool isJumpSet(std::optional<std::string> const& option);
