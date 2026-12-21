#pragma once

#include <persistence/state/proxy_options.hpp>
#include <persistence/state/session_options.hpp>
#include <proxy/decide.hpp>
#include <proxy/route.hpp>
#include <ssh/config_scan.hpp>

#include <libssh/libssh.h>

#include <chrono>
#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace SecureShell
{
    /**
     * @brief What makeSession() needs from its caller to reach a server through a proxy.
     */
    struct ProxyAccess
    {
        /** @brief The application's environment, read for the mode "From environment variables". */
        Proxy::EnvironmentLookup environment{};
        /**
         * @brief The password for a route with a user and no password of its own, asked before anything connects.
         *        Nothing when the user declined.
         */
        std::function<std::optional<std::string>(Proxy::ProxyRoute const&)> password{};
        /** @brief The proxy refused the password that password() gave for the route. */
        std::function<void(Proxy::ProxyRoute const&)> passwordRefused{};
    };

    /**
     * @brief What a session with a proxy does, given how libssh connects it.
     */
    enum class ProxyUse
    {
        /** @brief The proxy carries the connection to the server. */
        Proxy,
        /** @brief libssh connects as it does without a proxy. */
        Bypass,
        /** @brief No connect: a proxy of the settings with a ProxyJump or ProxyCommand. */
        Refuse,
    };

    /**
     * @brief Whether a session in @p mode goes through its proxy. A ProxyJump or ProxyCommand bypasses the proxy of the
     *        environment and refuses the one of the settings; a connection the scan cannot tell counts as a ProxyJump.
     */
    ProxyUse proxyUseOf(Persistence::ProxyMode mode, std::expected<SessionConnection, std::string> const& connection);

    inline constexpr std::string_view proxyWithJumpRefusal =
        "SOCKS5 and HTTP CONNECT proxies cannot be combined with "
        "ProxyJump or ProxyCommand due to technical limitations";

    /**
     * @brief The seconds and microseconds of timeout that @p options set. Nothing when both are unset or zero.
     */
    std::optional<std::chrono::microseconds> configuredTimeoutOf(Persistence::SshOptions const& options);

    /**
     * @brief How long libssh's connect waits for @p options, counted as libssh does: whole milliseconds, 10 s when
     *        that makes 0.
     */
    std::chrono::milliseconds connectTimeoutOf(Persistence::SshOptions const& options);

    /**
     * @brief Whether libssh connects @p session through a ProxyCommand, read after the config was parsed. With
     *        OPENSSH_PROXYJUMP set this includes a ProxyJump.
     */
    bool holdsProxyCommand(ssh_session session);

    /**
     * @brief A socket the holder closes, unless it releases it first.
     */
    class OwnedSocket
    {
      public:
        OwnedSocket() = default;
        explicit OwnedSocket(socket_t socket);
        ~OwnedSocket();
        OwnedSocket(OwnedSocket const&) = delete;
        OwnedSocket& operator=(OwnedSocket const&) = delete;
        OwnedSocket(OwnedSocket&& other) noexcept;
        OwnedSocket& operator=(OwnedSocket&& other) noexcept;

        socket_t get() const
        {
            return socket_;
        }
        bool valid() const
        {
            return socket_ != SSH_INVALID_SOCKET;
        }
        /** @brief Forgets the socket without closing it. */
        socket_t release();
        void close();

      private:
        socket_t socket_{SSH_INVALID_SOCKET};
    };

    /** @brief The largest socket number SSH_OPTIONS_FD keeps whole, libssh 0.12.2 stores only its low 16 bits. */
    inline constexpr socket_t largestLibsshSocket = 0xffff;

    /**
     * @brief @p socket with a number libssh keeps whole: itself, or on POSIX a duplicate with the lowest free number,
     *        the original then closed. An error when no such number is free, the socket then closed.
     */
    std::expected<OwnedSocket, std::string> numberedForLibssh(OwnedSocket socket);

    /**
     * @brief A connection to the server through a proxy, for SSH_OPTIONS_FD.
     */
    struct ProxiedSocket
    {
        OwnedSocket socket{};
        /** @brief What is left of the connect timeout for libssh's connect. */
        std::chrono::microseconds timeLeft{};
    };

    /**
     * @brief Connects the server of @p session through the proxy its options or the environment name. After every
     *        option was set and before ssh_connect(). Parses the SSH config unless the session bypasses it, libssh then
     *        does not parse it again. Asks @p access for a password the route lacks before anything connects.
     *
     * @return Nothing for a connect of libssh's own, or why no connect may happen.
     */
    std::expected<std::optional<ProxiedSocket>, std::string> connectThroughProxy(
        ssh_session session,
        Persistence::SshSessionOptions const& sessionOptions,
        ProxyAccess const& access
    );
}
