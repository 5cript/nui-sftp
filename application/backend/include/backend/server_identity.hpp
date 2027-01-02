#pragma once

#include <persistence/state/proxy_options.hpp>
#include <persistence/state/session_options.hpp>
#include <proxy/route.hpp>
#include <utility/algorithm/case_convert.hpp>

#include <fmt/format.h>

#include <string>

/**
 * @brief The proxy in the options of a session, for serverIdentity(). The one of the environment variables is the same
 *        for all sessions.
 */
inline std::string proxyIdentity(Persistence::ProxyOptions const& proxy)
{
    using enum Persistence::ProxyMode;
    const auto mode = proxy.mode.value_or(Persistence::defaultProxyMode);
    if (mode == None)
        return {};
    if (mode == Environment)
        return "environment";
    return fmt::format(
        "{}:{}",
        Utility::Algorithm::toLowerCase(proxy.host.value_or(std::string{})),
        proxy.port.value_or(Proxy::defaultProxyPort)
    );
}

/**
 * @brief Tells the server and the login of a session apart from others: sessions with the same one see the same files
 *        under the same paths. The jump host and the proxy count, "localhost" behind two of them is two servers. A
 *        server known under two names, or through an alias of the SSH configuration, is two as well.
 */
inline std::string serverIdentity(Persistence::SshSessionOptions const& session)
{
    constexpr int defaultPort = 22;
    auto const& ssh = session.sshOptions.value();
    return fmt::format(
        "ssh\n{}\n{}\n{}\n{}\n{}\n{}",
        Utility::Algorithm::toLowerCase(session.host),
        session.port.value_or(defaultPort),
        session.loginUser().name.value_or(std::string{}),
        ssh.proxyJump.value_or(std::string{}),
        ssh.proxyCommand.value_or(std::string{}),
        proxyIdentity(session.proxyOptions.value())
    );
}

/**
 * @brief As for an SSH session.
 */
inline std::string serverIdentity(Persistence::FtpSessionOptions const& session)
{
    return fmt::format(
        "ftp\n{}\n{}\n{}\n{}",
        Utility::Algorithm::toLowerCase(session.host),
        session.effectivePort(),
        session.loginUser().name.value_or(std::string{}),
        proxyIdentity(session.proxyOptions.value())
    );
}
