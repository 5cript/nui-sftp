#include <ftp/client/login.hpp>
#include <ftp/protocol/reply_error.hpp>
#include "client_commands.hpp"
#include "client_support.hpp"

#include <optional>
#include <string>
#include <tuple>
#include <utility>

namespace FileTransferProtocol
{
    namespace
    {
        namespace asio = boost::asio;
        using RemoteIo::RemoteErrorKind;
        using Detail::ask;
        using Detail::errorOf;
        using Detail::succeeded;
        using Result = std::expected<void, RemoteIo::RemoteError>;

        /**
         * @brief @p command, whose reply has to be a 2xx.
         */
        asio::awaitable<Result> require(ControlConnection& connection, Command command)
        {
            const auto verb = command.verb;
            const auto reply = co_await ask(connection, std::move(command));
            if (!reply)
                co_return std::unexpected(reply.error());
            if (!succeeded(*reply))
                co_return std::unexpected(replyError(*reply, verb));
            co_return Result{};
        }

        /**
         * @brief ACCT after a 332, which says the login needs one.
         */
        asio::awaitable<Result> sendAccount(ControlConnection& connection, Credentials const& credentials)
        {
            if (!credentials.account)
                co_return std::unexpected(
                    errorOf(RemoteErrorKind::AuthenticationFailed, "The server asks for an account, none is set")
                );
            co_return co_await require(connection, Command{.verb = Verb::Account, .argument = *credentials.account});
        }

        /**
         * @brief USER, then PASS on a 331 and ACCT on a 332 (RFC 959 5.4). A 230 to USER needs no password.
         */
        asio::awaitable<Result> authenticate(ControlConnection& connection, Credentials const& credentials)
        {
            const auto user = co_await ask(connection, Command{.verb = Verb::User, .argument = credentials.user});
            if (!user)
                co_return std::unexpected(user.error());
            if (succeeded(*user))
                co_return Result{};
            if (user->code == 332)
                co_return co_await sendAccount(connection, credentials);
            if (user->code != 331)
                co_return std::unexpected(replyError(*user, Verb::User));

            const auto password =
                co_await ask(connection, Command{.verb = Verb::Password, .argument = credentials.password});
            if (!password)
                co_return std::unexpected(password.error());
            if (succeeded(*password))
                co_return Result{};
            if (password->code == 332)
                co_return co_await sendAccount(connection, credentials);
            co_return std::unexpected(replyError(*password, Verb::Password));
        }

        /**
         * @brief PBSZ 0 and PROT P, the data connections of a TLS session use TLS too. A refusal leaves no secure
         *        session.
         */
        asio::awaitable<Result> protectData(ControlConnection& connection)
        {
            const auto bufferSize =
                co_await require(connection, Command{.verb = Verb::ProtectionBufferSize, .argument = "0"});
            if (!bufferSize)
                co_return std::unexpected(asNoSecureConnection(bufferSize.error()));
            const auto protection =
                co_await require(connection, Command{.verb = Verb::DataProtection, .argument = "P"});
            if (!protection)
                co_return std::unexpected(asNoSecureConnection(protection.error()));
            co_return Result{};
        }

        asio::awaitable<std::expected<Features, RemoteIo::RemoteError>> askFeatures(ControlConnection& connection)
        {
            const auto reply = co_await ask(connection, Command{.verb = Verb::Features});
            if (!reply)
                co_return std::unexpected(reply.error());
            co_return Features::fromReply(*reply);
        }

        /**
         * @brief OPTS UTF8 ON, a refusal is no failure.
         */
        asio::awaitable<std::expected<bool, RemoteIo::RemoteError>> askForUtf8(ControlConnection& connection)
        {
            const auto reply = co_await ask(connection, Command{.verb = Verb::Options, .argument = "UTF8 ON"});
            if (!reply)
                co_return std::unexpected(reply.error());
            co_return succeeded(*reply);
        }

        /**
         * @brief Whether the server reads Telnet like proftpd, or takes 0xFF as a byte of a name like vsftpd and
         *        pure-ftpd. 0xFF is a letter in many character sets. vsftpd refuses the command, pure-ftpd does not
         *        answer it.
         */
        asio::awaitable<std::expected<bool, RemoteIo::RemoteError>> askForTelnet(ControlConnection& connection)
        {
            const auto reply = co_await ask(connection, Command{.verb = Verb::Noop, .behindDataMark = true});
            const bool ignored =
                !reply && reply.error().kind != RemoteErrorKind::Cancelled && connection.state() == ControlState::Open;
            if (ignored)
                co_return false;
            if (!reply)
                co_return std::unexpected(reply.error());
            co_return succeeded(*reply);
        }

        /**
         * @brief Connects, waits for the greeting and makes the TLS handshake of @p options, all before credentials.
         */
        asio::awaitable<std::expected<Reached, RemoteIo::RemoteError>> secure(
            std::shared_ptr<ControlConnection> const& connection,
            std::vector<asio::ip::tcp::endpoint> endpoints,
            LoginOptions const& options,
            std::optional<ProxyPassage> proxy
        )
        {
            if (options.tlsMode != TlsMode::None && !options.tls)
                co_return std::unexpected(errorOf(RemoteErrorKind::Failure, "TLS was asked for without its settings"));

            Reached reached{};
            auto implicitTls = options.tlsMode == TlsMode::Implicit ? options.tls : std::nullopt;
            auto greeting =
                co_await connection->connect(std::move(endpoints), std::move(implicitTls), std::move(proxy));
            if (!greeting)
                co_return std::unexpected(greeting.error());
            reached.greeting = std::move(*greeting);

            if (options.tlsMode == TlsMode::Explicit)
            {
                if (const auto trusted = co_await connection->startTls(*options.tls); !trusted)
                    co_return std::unexpected(trusted.error());
            }
            reached.certificate = connection->trustedCertificate();
            co_return reached;
        }

        asio::awaitable<std::expected<LoginResult, RemoteIo::RemoteError>> establish(
            std::shared_ptr<ControlConnection> const& connection,
            std::vector<asio::ip::tcp::endpoint> endpoints,
            LoginOptions const& options,
            std::optional<ProxyPassage> proxy
        )
        {
            const bool secured = options.tlsMode != TlsMode::None;
            auto reached = co_await secure(connection, std::move(endpoints), options, std::move(proxy));
            if (!reached)
                co_return std::unexpected(reached.error());
            LoginResult result{};
            result.greeting = std::move(reached->greeting);
            result.certificate = std::move(reached->certificate);

            if (const auto authenticated = co_await authenticate(*connection, options.credentials); !authenticated)
                co_return std::unexpected(authenticated.error());

            if (secured)
            {
                if (const auto protectedData = co_await protectData(*connection); !protectedData)
                    co_return std::unexpected(protectedData.error());
            }

            auto features = co_await askFeatures(*connection);
            if (!features)
                co_return std::unexpected(features.error());
            result.features = std::move(*features);

            if (Detail::telnetEscapeLetter(connection->encoding()))
            {
                const auto telnet = co_await askForTelnet(*connection);
                if (!telnet)
                    co_return std::unexpected(telnet.error());
                connection->serverReadsTelnet(*telnet);
            }
            if (!connection->encoding().names)
            {
                const auto utf8 = co_await askForUtf8(*connection);
                if (!utf8)
                    co_return std::unexpected(utf8.error());
                result.utf8Accepted = *utf8;
            }

            if (const auto binary =
                    co_await require(*connection, Command{.verb = Verb::RepresentationType, .argument = "I"});
                !binary)
                co_return std::unexpected(binary.error());

            auto home = co_await Detail::workingDirectory(*connection);
            if (!home)
                co_return std::unexpected(home.error());
            result.homeDirectory = std::move(*home);
            co_return result;
        }
    }

    asio::awaitable<std::expected<LoginResult, RemoteIo::RemoteError>> logIn(
        std::shared_ptr<ControlConnection> connection,
        std::vector<asio::ip::tcp::endpoint> endpoints,
        LoginOptions options,
        std::optional<ProxyPassage> proxy
    )
    {
        auto result = co_await establish(connection, std::move(endpoints), options, std::move(proxy));
        if (!result)
            connection->close();
        co_return result;
    }

    asio::awaitable<std::expected<Reached, RemoteIo::RemoteError>> reach(
        std::shared_ptr<ControlConnection> connection,
        std::vector<asio::ip::tcp::endpoint> endpoints,
        LoginOptions options,
        std::optional<ProxyPassage> proxy
    )
    {
        auto reached = co_await secure(connection, std::move(endpoints), options, std::move(proxy));
        if (reached)
            std::ignore = co_await ask(*connection, Command{.verb = Verb::Quit});
        connection->close();
        co_return reached;
    }
}
