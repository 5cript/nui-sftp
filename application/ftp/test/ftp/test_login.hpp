#pragma once

#include "test_control_connection_tls.hpp"

#include <ftp/client/login.hpp>

#include <boost/asio/bind_cancellation_slot.hpp>
#include <boost/asio/cancellation_signal.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/use_future.hpp>
#include <fmt/format.h>
#include <gtest/gtest.h>

#include <chrono>
#include <future>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace FileTransferProtocol::Test
{
    namespace
    {
        using LoginOutcome = std::expected<LoginResult, RemoteIo::RemoteError>;

        Credentials testCredentials()
        {
            return Credentials{.user = "user", .password = "password"};
        }

        /**
         * @brief FEAT, OPTS UTF8 ON, TYPE I and PWD answered like vsftpd does.
         */
        Script& afterAuthentication(Script& script)
        {
            return script.featLike(ServerLike::Vsftpd)
                .expect("OPTS", "UTF8 ON")
                .reply("200 Always in UTF8 mode.")
                .expect("TYPE", "I")
                .reply("200 Switching to Binary mode.")
                .expect("PWD")
                .reply("257 \"/home/user\" is the current directory");
        }

        Script& credentials(Script& script)
        {
            return script.expect("USER", "user")
                .reply("331 Password required")
                .expect("PASS", "password")
                .reply("230 Logged in");
        }

        Script& protection(Script& script)
        {
            return script.expect("PBSZ", "0")
                .reply("200 PBSZ set to 0.")
                .expect("PROT", "P")
                .reply("200 PROT now Private.");
        }

        /**
         * @brief Names a case of a reply parameter by its code.
         */
        std::string nameOfReply(::testing::TestParamInfo<std::string_view> const& info)
        {
            return fmt::format("Reply{}", info.param.substr(0u, 3u));
        }

        std::vector<std::string> const& plainCommands()
        {
            static const std::vector<std::string> commands{
                "USER user", "PASS password", "FEAT", "OPTS UTF8 ON", "TYPE I", "PWD"
            };
            return commands;
        }
    }

    class LoginTests : public ControlConnectionTlsTests
    {
      protected:
        /**
         * @brief A login that is cancelled when the server reaches @p checkpoint.
         */
        LoginOutcome loginCancelledAt(std::shared_ptr<ControlConnection> const& connection, std::string checkpoint)
        {
            const auto signal = std::make_shared<asio::cancellation_signal>();
            auto loggingIn = asio::co_spawn(
                connection->strand(),
                FileTransferProtocol::logIn(connection, endpoints(), LoginOptions{.credentials = testCredentials()}),
                asio::bind_cancellation_slot(signal->slot(), asio::use_future)
            );
            if (!server_->waitForCheckpoint(checkpoint))
                throw std::runtime_error{"The server did not reach " + checkpoint};
            asio::post(
                connection->strand(),
                [signal]()
                {
                    signal->emit(asio::cancellation_type::terminal);
                }
            );
            if (loggingIn.wait_for(10s) != std::future_status::ready)
                throw std::runtime_error{"The cancelled login did not end"};
            return loggingIn.get();
        }

        LoginOutcome login(std::shared_ptr<ControlConnection> const& connection, LoginOptions options)
        {
            return run(
                connection,
                [connection, endpoints = endpoints(), options = std::move(options)]() -> asio::awaitable<LoginOutcome>
                {
                    co_return co_await FileTransferProtocol::logIn(connection, endpoints, options);
                }
            );
        }

        std::expected<Reached, RemoteIo::RemoteError>
        reached(std::shared_ptr<ControlConnection> const& connection, LoginOptions options)
        {
            return run(
                connection,
                [connection,
                    endpoints = endpoints(),
                    options = std::move(options)]() -> asio::awaitable<std::expected<Reached, RemoteIo::RemoteError>>
                {
                    co_return co_await FileTransferProtocol::reach(connection, endpoints, options);
                }
            );
        }

        LoginOptions explicitOptions(std::optional<Sha256Digest> pin = std::nullopt) const
        {
            return LoginOptions{.tlsMode = TlsMode::Explicit, .tls = settings(pin), .credentials = testCredentials()};
        }

        void expectLoginError(LoginOutcome const& outcome, RemoteIo::RemoteErrorKind kind)
        {
            ASSERT_FALSE(outcome) << "logged in";
            EXPECT_EQ(outcome.error().kind, kind) << outcome.error().toString();
        }
    };

    TEST_F(LoginTests, PlainLoginRunsTheWholeSequence)
    {
        Script script{};
        script.reply("220 Ready");
        afterAuthentication(credentials(script));
        server_->addConnection(script.expectDisconnect());
        const auto connection = makeConnection();
        const auto result = login(connection, LoginOptions{.credentials = testCredentials()});
        ASSERT_TRUE(result) << result.error().toString();
        EXPECT_EQ(result->greeting.code, 220);
        EXPECT_EQ(result->homeDirectory, "/home/user");
        EXPECT_TRUE(result->features.has("EPSV"));
        EXPECT_TRUE(result->utf8Accepted);
        EXPECT_FALSE(result->certificate);
        EXPECT_EQ(commandsAfterDisconnect(connection), plainCommands());
    }

    TEST_F(LoginTests, ExplicitTlsProtectsTheCredentialsAndTheData)
    {
        auto script = explicitTls();
        protection(credentials(script));
        afterAuthentication(script);
        server_->addConnection(script.expectDisconnect());
        const auto connection = makeConnection();
        const auto result = login(connection, explicitOptions());
        ASSERT_TRUE(result) << result.error().toString();
        ASSERT_TRUE(result->certificate);
        EXPECT_EQ(result->certificate->source, TrustSource::Authorities);
        EXPECT_EQ(result->homeDirectory, "/home/user");

        connection->close();
        ASSERT_TRUE(server_->waitUntilDisconnected());
        const auto transcript = server_->transcript();
        const auto established = std::ranges::find_if(
            transcript,
            [](TranscriptEntry const& entry)
            {
                return entry.kind == TranscriptEntry::Kind::TlsEstablished;
            }
        );
        const auto user = std::ranges::find_if(
            transcript,
            [](TranscriptEntry const& entry)
            {
                return entry.kind == TranscriptEntry::Kind::Command && entry.detail.starts_with("USER");
            }
        );
        ASSERT_NE(established, transcript.end());
        ASSERT_NE(user, transcript.end());
        EXPECT_LT(established, user);
    }

    TEST_F(LoginTests, ImplicitTlsLogsInOverTlsFromTheStart)
    {
        ASSERT_NO_FATAL_FAILURE(restartServer({.implicitTls = true}));
        Script script{};
        script.reply("220 Ready");
        afterAuthentication(protection(credentials(script)));
        server_->addConnection(script.expectDisconnect());
        const auto connection = makeConnection();
        const auto result = login(
            connection, LoginOptions{.tlsMode = TlsMode::Implicit, .tls = settings(), .credentials = testCredentials()}
        );
        ASSERT_TRUE(result) << result.error().toString();
        ASSERT_TRUE(result->certificate);
        EXPECT_EQ(commandsAfterDisconnect(connection).front(), "USER user");
    }

    TEST_F(LoginTests, UntrustedCertificateStopsBeforeTheCredentials)
    {
        server_->addConnection(explicitTls({.certificate = tlsTestPki().selfSigned}).expectDisconnect());
        const auto connection = makeConnection();
        const auto result = login(connection, explicitOptions());
        expectLoginError(result, RemoteIo::RemoteErrorKind::TrustRequired);
        ASSERT_TRUE(connection->untrustedCertificate());
        EXPECT_EQ(connection->untrustedCertificate()->publicKeySha256, publicKeyDigestOf(tlsTestPki().selfSigned));
        EXPECT_EQ(commandsAfterDisconnect(connection), (std::vector<std::string>{"AUTH TLS"}));
    }

    TEST_F(LoginTests, ReachingAServerSendsNoCredentials)
    {
        Script script{};
        script.reply("220 Ready").expect("QUIT").reply("221 Goodbye");
        server_->addConnection(script.expectDisconnect());
        const auto connection = makeConnection();

        const auto result = reached(connection, LoginOptions{.credentials = testCredentials()});

        ASSERT_TRUE(result) << result.error().toString();
        EXPECT_EQ(result->greeting.code, 220);
        EXPECT_FALSE(result->certificate);
        EXPECT_EQ(commandsAfterDisconnect(connection), (std::vector<std::string>{"QUIT"}));
    }

    TEST_F(LoginTests, ReachingAServerOverTlsShowsItsTrustedCertificate)
    {
        server_->addConnection(explicitTls().expect("QUIT").reply("221 Goodbye").expectDisconnect());
        const auto connection = makeConnection();

        const auto result = reached(connection, explicitOptions());

        ASSERT_TRUE(result) << result.error().toString();
        EXPECT_TRUE(result->certificate);
        EXPECT_EQ(commandsAfterDisconnect(connection), (std::vector<std::string>{"AUTH TLS", "QUIT"}));
    }

    TEST_F(LoginTests, ReachingAServerWithAnUntrustedCertificateAsksForTrust)
    {
        server_->addConnection(explicitTls({.certificate = tlsTestPki().selfSigned}).expectDisconnect());
        const auto connection = makeConnection();

        const auto result = reached(connection, explicitOptions());

        ASSERT_FALSE(result) << "reached over an untrusted certificate";
        EXPECT_EQ(result.error().kind, RemoteIo::RemoteErrorKind::TrustRequired) << result.error().toString();
        ASSERT_TRUE(connection->untrustedCertificate());
        EXPECT_EQ(commandsAfterDisconnect(connection), (std::vector<std::string>{"AUTH TLS"}));
    }

    TEST_F(LoginTests, ReachingAServerThatIsNotThereFails)
    {
        // A port nobody listens on any more.
        asio::io_context context{};
        asio::ip::tcp::acceptor acceptor{context, {asio::ip::make_address("127.0.0.1"), 0u}};
        const auto gone = acceptor.local_endpoint();
        acceptor.close();
        const auto connection = makeConnection();

        const auto result =
            run(connection,
                [connection, gone]() -> asio::awaitable<std::expected<Reached, RemoteIo::RemoteError>>
                {
                    co_return co_await FileTransferProtocol::reach(connection, {gone}, LoginOptions{});
                });

        ASSERT_FALSE(result) << "reached a server that is gone";
        EXPECT_EQ(result.error().kind, RemoteIo::RemoteErrorKind::NoConnection) << result.error().toString();
    }

    TEST_F(LoginTests, PinnedCertificateLogsIn)
    {
        auto script = explicitTls({.certificate = tlsTestPki().selfSigned});
        afterAuthentication(protection(credentials(script)));
        server_->addConnection(script.expectDisconnect());
        const auto connection = makeConnection();
        const auto result = login(connection, explicitOptions(publicKeyDigestOf(tlsTestPki().selfSigned)));
        ASSERT_TRUE(result) << result.error().toString();
        ASSERT_TRUE(result->certificate);
        EXPECT_EQ(result->certificate->source, TrustSource::Pin);
    }

    TEST_F(LoginTests, RefusedAuthTlsNeverSendsTheCredentials)
    {
        server_->addConnection(
            Script{}
                .reply("220 Ready")
                .expect("AUTH", "TLS")
                .reply("530 Please login with USER and PASS.")
                .expectDisconnect()
        );
        const auto connection = makeConnection();
        const auto result = login(connection, explicitOptions());
        expectLoginError(result, RemoteIo::RemoteErrorKind::NoSecureConnection);
        EXPECT_EQ(commandsAfterDisconnect(connection), (std::vector<std::string>{"AUTH TLS"}));
        EXPECT_EQ(stateOf(connection), ControlState::Dead);
    }

    class LoginWithoutPasswordTests
        : public LoginTests
        , public ::testing::WithParamInterface<std::string_view>
    {};

    TEST_P(LoginWithoutPasswordTests, UserAloneMayLogIn)
    {
        Script script{};
        script.reply("220 Ready").expect("USER", "user").reply(GetParam());
        server_->addConnection(afterAuthentication(script).expectDisconnect());
        const auto connection = makeConnection();
        const auto result = login(connection, LoginOptions{.credentials = testCredentials()});
        ASSERT_TRUE(result) << result.error().toString();
        EXPECT_EQ(commandsAfterDisconnect(connection).at(1u), "FEAT");
    }

    // 232 is a login the security exchange authorized, RFC 2228 4.
    INSTANTIATE_TEST_SUITE_P(
        UserReplies,
        LoginWithoutPasswordTests,
        ::testing::Values(
            std::string_view{"230 Logged in without a password"},
            std::string_view{"232 User logged in, authorized by security data exchange"}
        ),
        nameOfReply
    );

    TEST_F(LoginTests, PasswordAnsweredWith202IsALogin)
    {
        // 202: the command was superfluous, the login needs no password after all (RFC 959 5.4).
        Script script{};
        script.reply("220 Ready")
            .expect("USER", "user")
            .reply("331 Password required")
            .expect("PASS", "password")
            .reply("202 Already logged in");
        server_->addConnection(afterAuthentication(script).expectDisconnect());
        const auto connection = makeConnection();
        const auto result = login(connection, LoginOptions{.credentials = testCredentials()});
        ASSERT_TRUE(result) << result.error().toString();
    }

    TEST_F(LoginTests, ARefusedPasswordAnsweredLateIsStillTheServersRefusal)
    {
        // RFC 2577 5: servers delay the reply to a wrong PASS to slow down guessing.
        server_->addConnection(
            Script{}
                .reply("220 Ready")
                .expect("USER", "user")
                .reply("331 Password required")
                .expect("PASS", "password")
                .delay(std::chrono::milliseconds{300})
                .reply("530 Login incorrect.")
                .expectDisconnect()
        );
        const auto connection = makeConnection();
        const auto result = login(connection, LoginOptions{.credentials = testCredentials()});
        expectLoginError(result, RemoteIo::RemoteErrorKind::AuthenticationFailed);
        EXPECT_EQ(result.error().protocolCode, 530) << result.error().toString();
    }

    TEST_F(LoginTests, AccountIsSentWhenAskedFor)
    {
        Script script{};
        script.reply("220 Ready")
            .expect("USER", "user")
            .reply("331 Password required")
            .expect("PASS", "password")
            .reply("332 Need account for login")
            .expect("ACCT", "billing")
            .reply("230 Logged in");
        server_->addConnection(afterAuthentication(script).expectDisconnect());
        const auto connection = makeConnection();
        auto credentials = testCredentials();
        credentials.account = "billing";
        const auto result = login(connection, LoginOptions{.credentials = credentials});
        ASSERT_TRUE(result) << result.error().toString();
    }

    TEST_F(LoginTests, AccountAskedForButNoneSetFails)
    {
        server_->addConnection(
            Script{}
                .reply("220 Ready")
                .expect("USER", "user")
                .reply("331 Password required")
                .expect("PASS", "password")
                .reply("332 Need account for login")
                .expectDisconnect()
        );
        const auto connection = makeConnection();
        const auto result = login(connection, LoginOptions{.credentials = testCredentials()});
        expectLoginError(result, RemoteIo::RemoteErrorKind::AuthenticationFailed);
        EXPECT_EQ(stateOf(connection), ControlState::Closed);
    }

    struct RefusedLoginCase
    {
        std::string_view name{};
        Script script{};
        RemoteIo::RemoteErrorKind kind{};
    };

    void PrintTo(RefusedLoginCase const& refused, std::ostream* stream)
    {
        *stream << refused.name;
    }

    class LoginRefusedTests
        : public LoginTests
        , public ::testing::WithParamInterface<RefusedLoginCase>
    {};

    TEST_P(LoginRefusedTests, ServerRefusalIsMapped)
    {
        auto script = GetParam().script;
        server_->addConnection(script.expectDisconnect());
        const auto connection = makeConnection();
        const auto result = login(connection, LoginOptions{.credentials = testCredentials()});
        expectLoginError(result, GetParam().kind);
        EXPECT_NE(stateOf(connection), ControlState::Open);
    }

    namespace
    {
        Script refusedAfter(std::string_view verb, std::string_view reply)
        {
            Script script{};
            script.reply("220 Ready");
            credentials(script);
            if (verb == "FEAT")
                return std::move(script.expect("FEAT").reply(reply));
            script.featLike(ServerLike::Vsftpd).expect("OPTS", "UTF8 ON").reply("200 Fine");
            if (verb == "TYPE")
                return std::move(script.expect("TYPE", "I").reply(reply));
            return std::move(script.expect("TYPE", "I").reply("200 Fine").expect("PWD").reply(reply));
        }

        std::vector<RefusedLoginCase> refusedLogins()
        {
            Script wrongPassword{};
            wrongPassword.reply("220 Ready")
                .expect("USER", "user")
                .reply("331 Password required")
                .expect("PASS", "password")
                .reply("530 Login incorrect.");
            Script proftpdLimit{};
            proftpdLimit.reply("220 Ready")
                .expect("USER", "user")
                .reply("331 Password required")
                .expect("PASS", "password")
                .reply("530 Sorry, the maximum number of clients (3) from your host are already connected.");
            Script unknownUser{};
            unknownUser.reply("220 Ready").expect("USER", "user").reply("530 This FTP server is anonymous only.");
            Script banAfterPassword{};
            banAfterPassword.reply("220 Ready")
                .expect("USER", "user")
                .reply("331 Password required")
                .expect("PASS", "password")
                .reply("421 Too many failed login attempts, closing control connection.");
            Script oneTimePassword{};
            oneTimePassword.reply("220 Ready")
                .expect("USER", "user")
                .reply("336 Username okay, need password. Challenge is \"otp-md5 499 ke1234\"");
            Script vsftpdLimit{};
            vsftpdLimit.reply("421 There are too many connections from your internet address.");
            Script vsftpdDemandsTls{};
            vsftpdDemandsTls.reply("220 Ready")
                .expect("USER", "user")
                .reply("530 Non-anonymous sessions must use encryption.");
            Script proftpdDemandsTls{};
            proftpdDemandsTls.reply("220 Ready")
                .expect("USER", "user")
                .reply("550 SSL/TLS required on the control channel");
            Script pureFtpdDemandsTls{};
            pureFtpdDemandsTls.reply("220 Ready")
                .expect("USER", "user")
                .replyRaw(
                    "421-Sorry, cleartext sessions and weak ciphers are not accepted on this server.\r\n"
                    "421 Please reconnect using TLS security mechanisms.\r\n"
                );
            return {
                {.name = "WrongPassword",
                    .script = wrongPassword,
                    .kind = RemoteIo::RemoteErrorKind::AuthenticationFailed},
                {.name = "ConnectionLimitAfterPass",
                    .script = proftpdLimit,
                    .kind = RemoteIo::RemoteErrorKind::ConnectionLimit},
                {.name = "UserRefused", .script = unknownUser, .kind = RemoteIo::RemoteErrorKind::AuthenticationFailed},
                {.name = "BanAfterFailedLogins",
                    .script = banAfterPassword,
                    .kind = RemoteIo::RemoteErrorKind::AuthenticationFailed},
                {.name = "OneTimePasswordChallenge",
                    .script = oneTimePassword,
                    .kind = RemoteIo::RemoteErrorKind::ProtocolViolation},
                {.name = "ConnectionLimitAtTheGreeting",
                    .script = vsftpdLimit,
                    .kind = RemoteIo::RemoteErrorKind::ConnectionLimit},
                {.name = "VsftpdDemandsTls",
                    .script = vsftpdDemandsTls,
                    .kind = RemoteIo::RemoteErrorKind::NoSecureConnection},
                {.name = "ProftpdDemandsTls",
                    .script = proftpdDemandsTls,
                    .kind = RemoteIo::RemoteErrorKind::NoSecureConnection},
                {.name = "PureFtpdDemandsTls",
                    .script = pureFtpdDemandsTls,
                    .kind = RemoteIo::RemoteErrorKind::NoSecureConnection},
                {.name = "FeatClosesTheConnection",
                    .script = refusedAfter("FEAT", "421 Service not available, closing control connection."),
                    .kind = RemoteIo::RemoteErrorKind::ConnectionLost},
                {.name = "BinaryTypeRefused",
                    .script = refusedAfter("TYPE", "504 Type not implemented"),
                    .kind = RemoteIo::RemoteErrorKind::Unsupported},
                {.name = "PwdWithoutAPath",
                    .script = refusedAfter("PWD", "257 is the current directory"),
                    .kind = RemoteIo::RemoteErrorKind::Failure},
            };
        }
    }

    INSTANTIATE_TEST_SUITE_P(
        Replies,
        LoginRefusedTests,
        ::testing::ValuesIn(refusedLogins()),
        [](::testing::TestParamInfo<RefusedLoginCase> const& info)
        {
            return std::string{info.param.name};
        }
    );

    TEST_F(LoginTests, RefusedDataProtectionFailsTheLogin)
    {
        auto script = explicitTls();
        credentials(script)
            .expect("PBSZ", "0")
            .reply("200 PBSZ set to 0.")
            .expect("PROT", "P")
            .reply("536 Level not supported");
        server_->addConnection(script.expectDisconnect());
        const auto connection = makeConnection();
        const auto result = login(connection, explicitOptions());
        expectLoginError(result, RemoteIo::RemoteErrorKind::NoSecureConnection);
        EXPECT_EQ(result.error().protocolCode, 536);
        EXPECT_EQ(stateOf(connection), ControlState::Closed);
    }

    TEST_F(LoginTests, CancelledLoginSendsNoPassword)
    {
        server_->addConnection(Script{}.reply("220 Ready").expect("USER", "user").checkpoint("received").stall());
        const auto connection = makeConnection();
        expectLoginError(loginCancelledAt(connection, "received"), RemoteIo::RemoteErrorKind::Cancelled);
        EXPECT_EQ(stateOf(connection), ControlState::Closed);
        EXPECT_EQ(commandsAfterDisconnect(connection), (std::vector<std::string>{"USER user"}));
    }

    class LoginWithoutFeaturesTests
        : public LoginTests
        , public ::testing::WithParamInterface<std::string_view>
    {};

    TEST_P(LoginWithoutFeaturesTests, LogsInWithoutFeatures)
    {
        Script script{};
        script.reply("220 Ready");
        credentials(script)
            .expect("FEAT")
            .reply(GetParam())
            .expect("OPTS", "UTF8 ON")
            .reply("501 Option not understood")
            .expect("TYPE", "I")
            .reply("200 Fine")
            .expect("PWD")
            .reply("257 \"/\"");
        server_->addConnection(script.expectDisconnect());
        const auto connection = makeConnection();
        const auto result = login(connection, LoginOptions{.credentials = testCredentials()});
        ASSERT_TRUE(result) << result.error().toString();
        EXPECT_TRUE(result->features.all().empty());
        EXPECT_FALSE(result->utf8Accepted);
        EXPECT_EQ(result->homeDirectory, "/");
    }

    INSTANTIATE_TEST_SUITE_P(
        FeatReplies,
        LoginWithoutFeaturesTests,
        ::testing::Values(std::string_view{"502 Command not implemented"}, std::string_view{"451 Local error"}),
        nameOfReply
    );

    /** @brief What a server does with the command behind the Data Mark, nothing for a server that ignores it. */
    struct TelnetProbeCase
    {
        std::string name{};
        std::optional<std::string> reply{};
        /** @brief The answer comes only after the marker was sent. */
        bool late{false};
        bool readsTelnet{false};
    };

    class TelnetProbeTests
        : public LoginTests
        , public ::testing::WithParamInterface<TelnetProbeCase>
    {};

    TEST_P(TelnetProbeTests, AConnectionThatConvertsNamesLearnsWhetherTheServerReadsTelnet)
    {
        const auto names = CharacterSets::Converter::create(SharedData::CharacterSet::Windows1251);
        ASSERT_TRUE(names) << names.error();
        Script script{};
        script.reply("220 Ready");
        credentials(script).expect("FEAT").reply("502 Command not implemented").expect("\xFF\xF2NOOP");
        // A server that answers never gets a command behind the probe, it may read one command at a time.
        const bool marked = GetParam().late || !GetParam().reply;
        if (marked)
            script.expect("PWD");
        if (GetParam().reply)
            script.reply(*GetParam().reply);
        if (marked)
            script.reply("257 \"/\"");
        // "Сияющий", whose 0xFF 0xFE would be a Telnet option.
        script.expect("TYPE", "I").reply("200 Fine").expect("PWD").reply("257 \"/\xD1\xE8\xFF\xFE\xF9\xE8\xE9\"");
        server_->addConnection(script.expectDisconnect());
        const auto wait = marked ? 50ms : 15'000ms;
        const auto connection =
            ControlConnection::create(pool_.get_executor(), {.dataMarkWait = wait, .names = *names});
        const auto result = login(connection, LoginOptions{.credentials = testCredentials()});
        ASSERT_TRUE(result) << result.error().toString();
        EXPECT_EQ(connection->encoding().telnet, GetParam().readsTelnet);
        EXPECT_FALSE(result->utf8Accepted);
        EXPECT_EQ(result->homeDirectory, "/Сияющий");
        connection->close();
    }

    INSTANTIATE_TEST_SUITE_P(
        Servers,
        TelnetProbeTests,
        ::testing::Values(
            TelnetProbeCase{.name = "ReadsTelnet", .reply = "200 Fine", .readsTelnet = true},
            TelnetProbeCase{.name = "DoesNotKnowTheCommand", .reply = "500 Unknown command"},
            TelnetProbeCase{.name = "IgnoresTheCommand"},
            TelnetProbeCase{.name = "AnswersLate", .reply = "200 Fine", .late = true, .readsTelnet = true}
        ),
        [](::testing::TestParamInfo<TelnetProbeCase> const& info)
        {
            return info.param.name;
        }
    );

    /** @brief A server that names its home directory with 0xFF twice, and what it answers when that is entered. */
    struct EscapeByteInHomeCase
    {
        std::string name{};
        std::string entering{};
        std::optional<std::string> reportedThen{};
        std::string home{};
    };

    class EscapeByteInHomeTests
        : public LoginTests
        , public ::testing::WithParamInterface<EscapeByteInHomeCase>
    {};

    TEST_P(EscapeByteInHomeTests, TheHomeDirectoryIsTheOneTheServerHas)
    {
        const auto names = CharacterSets::Converter::create(SharedData::CharacterSet::Windows1251);
        ASSERT_TRUE(names) << names.error();
        Script script{};
        script.reply("220 Ready");
        credentials(script)
            .expect("FEAT")
            .reply("502 Command not implemented")
            .expect("\xFF\xF2NOOP")
            .reply("500 Unknown command")
            .expect("TYPE", "I")
            .reply("200 Fine")
            .expect("PWD")
            .reply("257 \"/\xD1\xE8\xED\xFF\xFF\"")
            .expect("CWD", "/\xD1\xE8\xED\xFF\xFF")
            .reply(GetParam().entering);
        if (GetParam().reportedThen)
            script.expect("PWD").reply(*GetParam().reportedThen);
        server_->addConnection(script.expectDisconnect());
        const auto connection = ControlConnection::create(pool_.get_executor(), {.names = *names});
        const auto result = login(connection, LoginOptions{.credentials = testCredentials()});
        ASSERT_TRUE(result) << result.error().toString();
        EXPECT_EQ(result->homeDirectory, GetParam().home);
        connection->close();
    }

    INSTANTIATE_TEST_SUITE_P(
        Servers,
        EscapeByteInHomeTests,
        ::testing::Values(
            EscapeByteInHomeCase{
                .name = "DoublesInReplies",
                .entering = "550 Failed to change directory.",
                .home = "/Синя",
            },
            EscapeByteInHomeCase{
                .name = "DoublesInRepliesAndHasADirectoryOfThatName",
                .entering = "250 Fine",
                .reportedThen = "257 \"/\xD1\xE8\xED\xFF\xFF\xFF\xFF\"",
                .home = "/Синя",
            },
            EscapeByteInHomeCase{
                .name = "SendsThePathAsItIs",
                .entering = "250 Fine",
                .reportedThen = "257 \"/\xD1\xE8\xED\xFF\xFF\"",
                .home = "/Синяя",
            }
        ),
        [](::testing::TestParamInfo<EscapeByteInHomeCase> const& info)
        {
            return info.param.name;
        }
    );

    TEST_F(LoginTests, ACharacterSetWithoutALetterAtTheTelnetEscapeByteIsNotProbedFor)
    {
        const auto names = CharacterSets::Converter::create(SharedData::CharacterSet::ShiftJis);
        ASSERT_TRUE(names) << names.error();
        Script script{};
        script.reply("220 Ready");
        credentials(script)
            .expect("FEAT")
            .reply("502 Command not implemented")
            .expect("TYPE", "I")
            .reply("200 Fine")
            .expect("PWD")
            .reply("257 \"/\x95\x5C\"");
        server_->addConnection(script.expectDisconnect());
        const auto connection = ControlConnection::create(pool_.get_executor(), {.names = *names});
        const auto result = login(connection, LoginOptions{.credentials = testCredentials()});
        ASSERT_TRUE(result) << result.error().toString();
        EXPECT_FALSE(result->utf8Accepted);
        EXPECT_EQ(result->homeDirectory, "/表");
        connection->close();
    }

    TEST_F(LoginTests, ALoginCancelledAtTheTelnetProbeEndsCancelled)
    {
        const auto names = CharacterSets::Converter::create(SharedData::CharacterSet::Windows1251);
        ASSERT_TRUE(names) << names.error();
        Script script{};
        script.reply("220 Ready");
        credentials(script)
            .expect("FEAT")
            .reply("502 Command not implemented")
            .expect("\xFF\xF2NOOP")
            .checkpoint("probed")
            .stall();
        server_->addConnection(script);
        const auto connection = ControlConnection::create(pool_.get_executor(), {.names = *names});
        expectLoginError(loginCancelledAt(connection, "probed"), RemoteIo::RemoteErrorKind::Cancelled);
        EXPECT_EQ(stateOf(connection), ControlState::Closed);
    }

    TEST_F(LoginTests, AServerThatEndsTheSessionAtTheTelnetProbeFailsTheLogin)
    {
        const auto names = CharacterSets::Converter::create(SharedData::CharacterSet::Windows1251);
        ASSERT_TRUE(names) << names.error();
        Script script{};
        script.reply("220 Ready");
        credentials(script)
            .expect("FEAT")
            .reply("502 Command not implemented")
            .expect("\xFF\xF2NOOP")
            .expect("PWD")
            .reply("421 Closing");
        server_->addConnection(script);
        const auto connection =
            ControlConnection::create(pool_.get_executor(), {.dataMarkWait = 50ms, .names = *names});
        const auto result = login(connection, LoginOptions{.credentials = testCredentials()});
        expectLoginError(result, RemoteIo::RemoteErrorKind::ConnectionLost);
    }

    TEST_F(LoginTests, TlsWithoutItsSettingsSendsNothing)
    {
        const auto connection = makeConnection();
        const auto result =
            login(connection, LoginOptions{.tlsMode = TlsMode::Explicit, .credentials = testCredentials()});
        expectLoginError(result, RemoteIo::RemoteErrorKind::Failure);
        EXPECT_TRUE(server_->transcript().empty());
    }
}
