#pragma once

#include <remote_io/async/processing_thread.hpp>
#include <remote_io/async/socket_cutter.hpp>
#include <remote_io/connection.hpp>
#include <remote_io/remote_error.hpp>
#include <persistence/state/session_options.hpp>
#include <persistence/state/termios.hpp>
#include <ssh/channel.hpp>
#include <ssh/host_key.hpp>
#include <ssh/proxy_connect.hpp>

#include <libssh/libsshpp.hpp>

#include <atomic>
#include <chrono>
#include <expected>
#include <map>
#include <string>
#include <optional>
#include <memory>
#include <vector>
#include <future>

namespace SecureShell
{
    class SftpSession;

    class Session : public RemoteIo::IConnection
    {
      public:
        friend class Channel;
        friend class SftpSession;
        friend class FileStream;

        Session(std::function<void()> onConnectionLoss);
        ~Session() override;
        Session(Session const&) = delete;
        Session& operator=(Session const&) = delete;
        Session(Session&&) = delete;
        Session& operator=(Session&&) = delete;

        operator ssh::Session&()
        {
            return session_;
        }

        /**
         * @brief Takes the duplicate of the connected socket that cutOff() shuts down. Called once, after the connect
         *        and before the session is handed to other threads.
         */
        void prepareCutOff();

        /**
         * @brief Hands libssh a connection to the server through a proxy instead of its own connect, before connect().
         * @return What libssh returned. The socket is closed when libssh did not take it.
         */
        int useProxiedSocket(OwnedSocket socket);

        /**
         * @brief Right after connect(), success or not: closes the proxied socket when libssh never took it.
         */
        void settleProxiedSocket();

        /**
         * @brief Starts processing the session and channels.
         *
         */
        void start() override;

        /**
         * @brief Shuts the socket of the connection down, see SocketCutter. Its channels report no exit from then on.
         */
        void cutOff() noexcept override;

        /**
         * @brief Sets how long every libssh call waits for the server, before start.
         * @return What libssh returned, SSH_OK when it took the timeout.
         */
        int setCallTimeout(std::chrono::microseconds timeout);

        /**
         * @brief How long a libssh call waits for the server, see setCallTimeout. The maximum when it was never set,
         *        libssh then waits forever.
         */
        std::chrono::microseconds callTimeout() const
        {
            return callTimeout_;
        }

        struct PtyCreationOptions
        {
            std::optional<std::map<std::string, std::string>> environment = std::nullopt;
            // Set locale environment variable as string when set
            std::optional<std::string> localeEnv = std::nullopt;
            std::string terminalType = "xterm-256color";
            Persistence::Termios termios;
            int columns = 80;
            int rows = 24;
            bool requestShell = true;
            bool isHiddenChannel = false;
        };

        /**
         * @brief Creates a new channel as a pty.
         *
         * @return std::expected<ChannelId, int> The channel id or an error code
         */
        std::future<std::expected<std::weak_ptr<Channel>, int>> createPtyChannel(PtyCreationOptions options);

        /**
         * @brief Create a Sftp Session object
         *
         * @return std::future<std::expected<std::weak_ptr<SftpSession>, int>>
         */
        std::future<std::expected<std::weak_ptr<SftpSession>, RemoteIo::RemoteError>> createSftpSession();

        /**
         * @brief An SFTP session as the protocol neutral file system, see createSftpSession.
         */
        std::future<std::expected<std::weak_ptr<RemoteIo::IRemoteFileSystem>, RemoteIo::RemoteError>>
        createFileSystem() override;

        std::shared_ptr<RemoteIo::TransferRateLimiter> rateLimiter() const override;

        std::string getErrorMessage();

      private:
        std::expected<std::weak_ptr<SftpSession>, RemoteIo::RemoteError> createSftpSessionInThread();

        void channelRemoveItself(Channel* channel, bool isBackElement);
        void removeAllChannels();

        void sftpSessionRemoveItself(SftpSession* sftpSession, bool isBackElement);
        void removeAllSftpSessions();

        /**
         * @brief Calls the connection loss callback once, never while the session shuts down.
         */
        void reportConnectionLoss();

        /**
         * @brief Shuts down the session and closes all channels.
         * The session is not usable after this.
         */
        void shutdown();

        void createHiddenChannel();

      private:
        std::function<void()> onConnectionLoss_;
        /** @brief Set once the loss was reported or the session shuts down. */
        std::atomic_bool connectionLossReported_{false};
        /** @brief Set before the cut, so the channels it ends know their end is the owner's doing. */
        std::atomic_bool cutOff_{false};
        std::chrono::microseconds callTimeout_{std::chrono::microseconds::max()};
        RemoteIo::ProcessingThread processingThread_;
        /** @brief Of the socket of session_, from prepareCutOff() on. */
        RemoteIo::SocketCutter socketCutter_{};
        std::shared_ptr<RemoteIo::TransferRateLimiter> rateLimiter_{RemoteIo::TransferRateLimiter::create()};
        /** @brief A transfer that waits for its turn looks again when the limits change. */
        RemoteIo::TransferRateLimiter::ChangeListener rateLimiterListener_;
        ssh::Session session_;
        /**
         * @brief The connection through a proxy that libssh was handed. libssh closes such a socket itself on some
         *        errors, so it is closed only while libssh still holds it.
         */
        OwnedSocket proxiedSocket_{};
        std::shared_ptr<Channel> hiddenChannel_;
        std::vector<std::shared_ptr<Channel>> channels_;
        std::vector<std::shared_ptr<SftpSession>> sftpSessions_;
    };

    using AskPassCallback = int (*)(char const* prompt, char* buf, std::size_t length, int, int, void* userdata);

    struct PasswordCacheEntry
    {
        std::optional<std::string> user;
        std::string host;
        std::optional<int> port;
        std::optional<std::string> password;
    };

    /**
     * @brief How long every libssh call after the connect waits for the server: the timeout @p options set, 30 s when
     *        they set none, since libssh then waits forever and file system calls rely on it to end. A ConnectTimeout
     *        of the ssh config bounds the connect only.
     */
    std::chrono::microseconds callTimeoutOf(Persistence::SshOptions const& options);

    /**
     * @brief Connects to the server of @p sessionOptions, through its proxy if any, checks its host key as
     *        verifyHostKey() does and authenticates. Nothing is asked of @p askPass and no credential is sent to the
     *        server before the host key passed. The proxy's password is asked of @p proxyAccess before anything
     *        connects, as its prompt would otherwise eat the connect timeout.
     *
     * @param askAboutHostKey Asked about a host key that no known hosts file holds, unless the options verify
     *        strictly. Empty refuses such a key.
     * @return Why there is no session.
     */
    std::expected<std::unique_ptr<Session>, std::string> makeSession(
        Persistence::SshSessionOptions const& sessionOptions,
        AskPassCallback askPass,
        void* askPassUserDataKeyPhrase,
        void* askPassUserDataPassword,
        std::vector<PasswordCacheEntry>* pwCache,
        HostKeySource const& askAboutHostKey,
        std::function<void()> onConnectionLoss,
        Proxy::ProxyAccess const& proxyAccess
    );
}