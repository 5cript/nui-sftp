#pragma once

#include <paths/local_path_segment.hpp>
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
    /** @brief A ProxyJump or ProxyCommand of the session decides about the proxy, see jumpCounts(). */
    bool hasJump{false};
};

/**
 * @brief The notices to show for @p facts, in their order.
 */
std::vector<ProxyNotice> proxyNotices(ProxyFacts const& facts);

/**
 * @brief Whether one of the SSH options @p proxyJump and @p proxyCommand decides about the proxy. On Windows neither
 *        does: without jumps there the proxy carries the connection, and a ProxyCommand fails with or without it.
 */
bool jumpCounts(
    Paths::LocalPlatform platform,
    std::optional<std::string> const& proxyJump,
    std::optional<std::string> const& proxyCommand
);
