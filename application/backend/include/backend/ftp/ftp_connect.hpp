#pragma once

#include <backend/ftp/certificate_trust.hpp>
#include <backend/ftp/certificate_trust_store.hpp>
#include <backend/ftp/ftp_engine_context.hpp>
#include <backend/session.hpp>
#include <ftp/client/login.hpp>
#include <ftp/client/tls.hpp>
#include <ftp/remote/ftp_connection.hpp>
#include <persistence/state/ftp_options.hpp>
#include <persistence/state/session_options.hpp>
#include <proxy/proxy_access.hpp>

#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>

/**
 * @brief How the backend logs in to an FTP server: the saved options of the session as options of the client, the
 *        password, the login and why it failed.
 */
namespace FtpConnect
{
    /**
     * @brief Asks for the password with the text of a prompt, nothing when the prompt was cancelled.
     */
    using PasswordSource = std::function<std::optional<std::string>(std::string const& prompt)>;

    /**
     * @brief Whether @p user logs in anonymously, without a password: no name, or "anonymous" or "ftp" in any case.
     */
    bool isAnonymous(Persistence::FtpUser const& user);

    /**
     * @brief The text of the password prompt, "Password for alice@ftp.example.com:".
     */
    std::string passwordPrompt(std::string const& user, std::string const& host);

    /**
     * @brief The credentials of @p user. The password of an anonymous login is filled in, any other is empty. An empty
     *        account is none.
     */
    FileTransferProtocol::Credentials credentialsOf(Persistence::FtpUser const& user);

    /**
     * @brief The options of the TLS context of a session: the authorities of the system and the minimum version.
     */
    FileTransferProtocol::TlsContextOptions tlsContextOptionsOf(Persistence::FtpOptions const& options);

    /**
     * @brief The client options of @p session, whose references are resolved, logging in as its loginUser() with
     *        credentialsOf() it. Unset options keep the defaults of the client. A timeout raised above its default
     *        moves the backstops of the operations and the stream calls back by as much for each of their steps that
     *        waits with it, so they end only what hangs.
     *
     * @param tlsContext Checks the certificate of the server, needed unless the session is plain.
     * @return The options, or which saved option is out of range.
     */
    std::expected<FileTransferProtocol::FtpConnectionOptions, std::string> connectionOptionsOf(
        Persistence::FtpSessionOptions const& session,
        std::shared_ptr<FileTransferProtocol::TlsContext> tlsContext
    );

    /**
     * @brief Why the login to the server of @p session failed, in words for the user. A certificate that is not
     *        trusted comes with its SHA-256 fingerprint.
     */
    std::string loginFailureMessage(
        FileTransferProtocol::LoginFailure const& failure,
        Persistence::FtpSessionOptions const& session
    );

    /**
     * @brief Logs in to the server of @p session on the threads of @p engine. Over TLS the key @p trustStore holds for
     *        the server is pinned: only a certificate with it is taken. A login with a password or over TLS reaches the
     *        server first, without credentials: a certificate that was refused is put to @p askPlatform, and to
     *        @p askTrust, whose answer goes to @p trustStore, when the system does not trust it either or another key
     *        is trusted for the server. The server is then reached again with the key of the certificate pinned. A
     *        certificate the authorities or the system vouch for, refused for its key alone and trusted always, has
     *        the store forget the key of the server instead, so they are trusted for it again. Then @p askPassword
     *        is asked unless the login is anonymous. Blocks until the login ended, within the login limits of the
     *        connection. Neither on an engine thread nor on a processing thread.
     *
     *        The system is asked once per connect and its verdict is a pinned key from then on: a server that shows
     *        another key later in the session, as after a renewal of its certificate, loses the session, and the
     *        next connect asks the system again.
     *
     *        The proxy of the session's proxy options carries every connection. Its password, for a proxy user
     *        without one, is asked from @p proxyAccess before anything connects, and forgotten there when the proxy
     *        refuses it.
     *
     * @param onConnectionLoss Called once when the session is lost after the start of the connection, on its
     *        processing thread, or from within start() for a loss before it.
     * @param stop Ends the connect, a login that runs within a moment, from any thread.
     * @return The logged in connection, or why the connect failed or stopped.
     */
    std::expected<SessionConnection, std::string> connect(
        FtpEngineContext& engine,
        Persistence::FtpSessionOptions const& session,
        PasswordSource const& askPassword,
        Proxy::ProxyAccess const& proxyAccess,
        CertificateTrustStore& trustStore,
        TrustSource const& askTrust,
        PlatformTrust const& askPlatform,
        std::function<void()> onConnectionLoss,
        std::stop_token const& stop = {}
    );
}
