#include <ssh/proxy_connect.hpp>
#include <log/log.hpp>
#include <persistence/state/ssh_jumps.hpp>
#include <proxy/tunnel.hpp>

#include <fmt/format.h>
#include <gimo.hpp>
#include <gimo_ext/std-expected.hpp>

#ifdef _WIN32
#    include <winsock2.h>
#    include <ws2tcpip.h>
#else
#    include <fcntl.h>
#    include <netinet/in.h>
#    include <netinet/tcp.h>
#    include <sys/socket.h>
#    include <unistd.h>
#endif

#include <memory>
#include <utility>

namespace SecureShell
{
    namespace
    {
        /** @brief The host libssh connects to after its options and the config, HostName applied. */
        std::expected<std::string, std::string> hostOf(ssh_session session)
        {
            char* host = nullptr;
            if (ssh_options_get(session, SSH_OPTIONS_HOST, &host) != SSH_OK)
                return std::unexpected(fmt::format("The host to connect to is unknown: {}", ssh_get_error(session)));
            const std::unique_ptr<char, decltype(&ssh_string_free_char)> owned{host, &ssh_string_free_char};
            return std::string{owned.get()};
        }

        std::expected<std::uint16_t, std::string> portOf(ssh_session session)
        {
            unsigned int port = 0u;
            if (ssh_options_get_port(session, &port) != SSH_OK)
                return std::unexpected(fmt::format("The port to connect to is unknown: {}", ssh_get_error(session)));
            return static_cast<std::uint16_t>(port);
        }

        std::expected<SessionConnection, std::string>
        connectionOf(Persistence::SshSessionOptions const& sessionOptions, Persistence::SshOptions const& sshOptions)
        {
            return systemConfigFiles() >>= gimo::and_then(
                       [&](ConfigFiles const& files)
                       {
                           return sessionConnectionOf(
                               ConfigQuery{
                                   .host = sessionOptions.host,
                                   .user = sessionOptions.loginUser().name,
                                   .port = static_cast<std::uint16_t>(sessionOptions.port.value_or(22)),
                                   .proxyJump = sshOptions.proxyJump,
                                   .proxyCommand = sshOptions.proxyCommand,
                                   .sshDirectory = sshOptions.sshDirectory,
                                   .processConfig = !sshOptions.bypassConfig.value_or(false),
                               },
                               files
                           );
                       }
                   );
        }

        std::unexpected<std::string> failure(std::string_view reason)
        {
            return std::unexpected(fmt::format("Failed to connect: {}", reason));
        }

        std::string refusalOf(std::expected<SessionConnection, std::string> const& connection)
        {
            if (connection)
                return std::string{proxyWithJumpRefusal};
            return fmt::format(
                "{}. The SSH config could not be checked for them: {}", proxyWithJumpRefusal, connection.error()
            );
        }

        /** @brief The scan's answer, unless libssh holds a ProxyCommand the scan did not see. */
        std::expected<SessionConnection, std::string>
        confirmedByLibssh(ssh_session session, std::expected<SessionConnection, std::string> connection)
        {
            if (!connection || *connection != SessionConnection::Direct || !holdsProxyCommand(session))
                return connection;
            Log::warn("The SSH config scan found no ProxyCommand, but libssh holds one");
            return SessionConnection::ProxyCommand;
        }

        void logBypass(std::expected<SessionConnection, std::string> const& connection, std::string const& host)
        {
            if (connection)
                return Log::info("{} is reached by its ProxyJump or ProxyCommand, not through the proxy", host);
            Log::info(
                "{} is reached as without a proxy, the SSH config could not be checked for a ProxyJump: {}",
                host,
                connection.error()
            );
        }

        void setNoDelay(socket_t socket, bool noDelay)
        {
            // libssh leaves a handed-in socket as it is: with Nagle 64 downloads of 1 MiB took 2.8 s instead of 0.11 s.
            const int value = noDelay ? 1 : 0;
            if (setsockopt(socket, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<char const*>(&value), sizeof(value)) != 0)
                Log::warn("TCP_NODELAY could not be set on the connection through the proxy");
        }

    }

    ProxyUse proxyUseOf(Persistence::ProxyMode mode, std::expected<SessionConnection, std::string> const& connection)
    {
        if (connection && *connection == SessionConnection::Direct)
            return ProxyUse::Proxy;
        if (mode == Persistence::ProxyMode::Socks5 || mode == Persistence::ProxyMode::HttpConnect)
            return ProxyUse::Refuse;
        return ProxyUse::Bypass;
    }

    std::optional<std::string> unavailableJumpWarning(
        std::string const& host,
        Persistence::SshOptions const& options,
        Paths::LocalPlatform platform
    )
    {
        if (Persistence::hasSshJumps(platform))
            return std::nullopt;
        // Decides also over a ProxyJump: the connect fails.
        if (Persistence::isJumpSet(options.proxyCommand))
            return fmt::format("Proxy Command is not available on Windows, {} cannot be connected to with it", host);
        if (Persistence::isJumpSet(options.proxyJump))
            return fmt::format(
                "Proxy Jump is not available on Windows, {} is connected to without its jump hosts", host
            );
        return std::nullopt;
    }

    std::optional<std::chrono::microseconds> configuredTimeoutOf(Persistence::SshOptions const& options)
    {
        const auto timeout = std::chrono::seconds{std::max(0, options.connectTimeoutSeconds.value_or(0))} +
            std::chrono::microseconds{std::max(0, options.connectTimeoutUSeconds.value_or(0))};
        if (timeout == std::chrono::microseconds::zero())
            return std::nullopt;
        return timeout;
    }

    std::chrono::milliseconds connectTimeoutOf(Persistence::SshOptions const& options)
    {
        constexpr auto withoutTimeout = std::chrono::seconds{10};
        const auto timeout = std::chrono::duration_cast<std::chrono::milliseconds>(
            configuredTimeoutOf(options).value_or(withoutTimeout)
        );
        if (timeout == std::chrono::milliseconds::zero())
            return withoutTimeout;
        return timeout;
    }

    bool holdsProxyCommand(ssh_session session)
    {
        char* command = nullptr;
        if (ssh_options_get(session, SSH_OPTIONS_PROXYCOMMAND, &command) != SSH_OK)
            return false;
        ssh_string_free_char(command);
        return true;
    }

    OwnedSocket::OwnedSocket(socket_t socket)
        : socket_{socket}
    {}

    OwnedSocket::~OwnedSocket()
    {
        close();
    }

    OwnedSocket::OwnedSocket(OwnedSocket&& other) noexcept
        : socket_{other.release()}
    {}

    OwnedSocket& OwnedSocket::operator=(OwnedSocket&& other) noexcept
    {
        if (this != &other)
        {
            close();
            socket_ = other.release();
        }
        return *this;
    }

    socket_t OwnedSocket::release()
    {
        return std::exchange(socket_, SSH_INVALID_SOCKET);
    }

    void OwnedSocket::close()
    {
        if (!valid())
            return;
#ifdef _WIN32
        closesocket(release());
#else
        ::close(release());
#endif
    }

    std::expected<OwnedSocket, std::string> numberedForLibssh(OwnedSocket socket)
    {
        if (socket.get() <= largestLibsshSocket)
            return socket;
#ifndef _WIN32
        // Atomically close-on-exec, a process spawned by another thread meanwhile would inherit it.
        OwnedSocket lower{fcntl(socket.get(), F_DUPFD_CLOEXEC, 0)};
        if (lower.valid() && lower.get() <= largestLibsshSocket)
            return lower;
#endif
        return std::unexpected(
            fmt::format(
                "The connection through the proxy got the socket number {}, libssh takes numbers up to {} only",
                socket.get(),
                largestLibsshSocket
            )
        );
    }

    std::expected<std::optional<ProxiedSocket>, std::string> connectThroughProxy(
        ssh_session session,
        Persistence::SshSessionOptions const& sessionOptions,
        Proxy::ProxyAccess const& access
    )
    {
        const auto proxyOptions = sessionOptions.proxyOptions.value();
        const auto mode = proxyOptions.mode.value_or(Persistence::defaultProxyMode);
        if (mode == Persistence::ProxyMode::None)
            return std::nullopt;

        const auto sshOptions = sessionOptions.sshOptions.value();
        if (!sshOptions.bypassConfig.value_or(false) && ssh_options_parse_config(session, nullptr) != SSH_OK)
            return failure(fmt::format("The SSH config could not be read: {}", ssh_get_error(session)));
        const auto host = hostOf(session);
        if (!host)
            return failure(host.error());
        const auto port = portOf(session);
        if (!port)
            return failure(port.error());

        auto route = Proxy::decide(proxyOptions, Proxy::Protocol::Ssh, *host, access.environment);
        if (route && !*route)
            return std::nullopt;
        const auto connection = confirmedByLibssh(session, connectionOf(sessionOptions, sshOptions));
        const auto use = proxyUseOf(mode, connection);
        if (use == ProxyUse::Bypass)
        {
            logBypass(connection, *host);
            return std::nullopt;
        }
        if (use == ProxyUse::Refuse)
            return failure(refusalOf(connection));
        if (!route)
            return failure(route.error());

        auto proxyRoute = **route;
        if (proxyRoute.user && !proxyRoute.password)
        {
            if (access.password)
                proxyRoute.password = access.password(proxyRoute);
            if (!proxyRoute.password)
                return failure(fmt::format("No password was given for the {}", Proxy::describe(proxyRoute)));
        }

        const auto timeout = connectTimeoutOf(sshOptions);
        const auto proxyStart = std::chrono::steady_clock::now();
        Log::info("Connecting to {}:{} through the {}", *host, *port, Proxy::describe(proxyRoute));
        auto tunnel = Proxy::connectThroughBlocking(proxyRoute, Proxy::Target{.host = *host, .port = *port}, timeout);
        if (!tunnel)
        {
            if (tunnel.error().kind == Proxy::ProxyErrorKind::AuthenticationFailed && !(*route)->password &&
                access.passwordRefused)
                access.passwordRefused(proxyRoute);
            return std::unexpected(
                fmt::format("Failed to connect through the {}: {}", Proxy::describe(proxyRoute), tunnel.error().message)
            );
        }
        auto socket = numberedForLibssh(OwnedSocket{tunnel->socket});
        if (!socket)
            return failure(socket.error());
        setNoDelay(socket->get(), sshOptions.noDelay.value_or(true));

        // The password prompt is not part of the connect, libssh waits at most for what the proxy left.
        const auto timeLeft = timeout -
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - proxyStart);
        // libssh counts in milliseconds and takes 0 as 10 s.
        if (timeLeft < std::chrono::milliseconds{1})
            return failure(fmt::format("No time left after the {}", Proxy::describe(proxyRoute)));
        return ProxiedSocket{.socket = *std::move(socket), .timeLeft = timeLeft};
    }
}
