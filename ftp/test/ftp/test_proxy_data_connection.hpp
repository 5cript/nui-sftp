#pragma once

#include "test_proxy_connect.hpp"
#include "test_transfer_conformance.hpp"
#include "test_upload.hpp"

#include <ftp/client/data_connection.hpp>
#include <ftp/client/transfer.hpp>
#include <proxy/support/fake_proxy.hpp>

#include <boost/asio/bind_cancellation_slot.hpp>
#include <boost/asio/cancellation_signal.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/use_future.hpp>
#include <gtest/gtest.h>

#include <chrono>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace FileTransferProtocol::Test
{
    /**
     * @brief Data connections of a control connection that went through the fake proxy, which forwards every tunnel
     *        to the target it was asked for.
     */
    class ProxyDataConnectionTests : public UploadTests
    {
      protected:
        /**
         * @brief A control connection through @p proxy to the server, which the proxy is asked for as @p host, with
         *        @p login for the proxy.
         */
        std::shared_ptr<ControlConnection> connectedThrough(
            Proxy::Test::FakeProxy const& proxy,
            std::string host,
            std::optional<Proxy::Test::FakeLogin> const& login = std::nullopt
        )
        {
            const auto connection = makeConnection();
            const std::vector<asio::ip::tcp::endpoint> endpoints{loopback(proxy.port())};
            auto route = proxy.route();
            if (login)
            {
                route.user = login->user;
                route.password = login->password;
            }
            ProxyPassage passage{
                .route = std::move(route), .targets = {Proxy::Target{.host = std::move(host), .port = server_->port()}}
            };
            const auto greeting =
                run(connection,
                    [connection, endpoints, passage = std::move(passage)]() -> asio::awaitable<ReplyResult>
                    {
                        co_return co_await connection->connect(endpoints, std::nullopt, passage);
                    });
            expectReply(greeting, 220);
            return connection;
        }

        /**
         * @brief A TLS control connection through @p proxy with a NOOP behind the handshake, so its tickets were read.
         */
        std::shared_ptr<ControlConnection>
        securedThrough(Proxy::Test::FakeProxy const& proxy, TlsConnectionSettings const& tls)
        {
            const auto connection = connectedThrough(proxy, server_->address());
            const auto trusted = startTls(connection, tls);
            EXPECT_TRUE(trusted) << trusted.error().toString();
            expectReply(execute(connection, command(Verb::Noop)), 200);
            return connection;
        }

        /**
         * @brief A forwarding proxy of @p kind that knows the server as ftp.test. Its tunnels answer before the
         *        target's first bytes: a TLS or upload data connection waits for the client to speak first.
         */
        Proxy::Test::FakeProxyScript forwardingAsFtpTest(Proxy::ProxyKind kind) const
        {
            auto script = forwarding(kind);
            script.greetingWithReply = false;
            script.names = {{"ftp.test", server_->address()}};
            return script;
        }

        /**
         * @brief A proxy of @p script that refuses the data tunnel fails the data connection as @p kind naming the
         *        proxy, keeps EPSV for the session and leaves the control connection usable.
         */
        void expectARefusedDataTunnelKeepsExtendedPassive(
            Proxy::Test::FakeProxyScript script,
            RemoteIo::RemoteErrorKind kind
        )
        {
            server_->addConnection(
                Script{}
                    .reply("220 Ready")
                    .expect("EPSV")
                    .passive(DataPlan{})
                    .expect("NOOP")
                    .reply("200 Fine")
                    .expectDisconnect()
            );
            const auto login = script.login;
            const Proxy::Test::FakeProxy proxy{std::move(script)};
            const auto connection = connectedThrough(proxy, server_->address(), login);
            const auto choice = std::make_shared<PassiveChoice>();

            const auto data = openData(connection, quickDataOptions(), choice);

            ASSERT_FALSE(data);
            EXPECT_EQ(data.error().kind, kind) << data.error().toString();
            EXPECT_TRUE(data.error().message.contains(Proxy::describe(proxy.route()))) << data.error().toString();
            EXPECT_FALSE(choice->extendedPassiveFailed());
            expectReply(execute(connection, command(Verb::Noop)), 200);
        }

        /**
         * @brief Runs an upload whose server ends the data only long after the inactivity timeout.
         */
        void expectALateEndCompletesTheUpload(bool tls)
        {
            constexpr std::string_view content = "a file the proxy passes on slowly";
            const auto secured = tls ? std::optional{settings()} : std::nullopt;
            auto plan = DataPlan{}.expectUpload(1024u).hold();
            if (tls)
                plan.tls();
            auto script = tls ? securedPrefix() : Script{}.reply("220 Ready");
            storeWith(script, std::move(plan), "150 Ok to send data.")
                .beginData()
                .delay(1500ms)
                .stopData()
                .reply("226 Transfer complete.")
                .expectDisconnect();
            server_->addConnection(std::move(script));
            const Proxy::Test::FakeProxy proxy{forwardingAsFtpTest(Proxy::ProxyKind::Socks5)};
            const auto connection = tls ? securedThrough(proxy, *secured) : connectedThrough(proxy, server_->address());
            auto options = quickTransferOptions();
            options.data.inactivityTimeout = 500ms;
            options.data.proxiedUploadEndTimeout = 30s;

            const auto result = upload(connection, {.path = "file"}, std::string{content}, secured, options);

            ASSERT_TRUE(result) << result.error().toString();
            EXPECT_EQ(uploadedAfterDisconnect(connection), content);
        }

        /**
         * @brief Runs @p content into a data connection through the proxy that the server never ends, which has to
         *        time out, and returns how long that took.
         */
        std::chrono::steady_clock::duration timeToGiveUpOn(std::string content, DataConnectionOptions const& options)
        {
            server_->addConnection(
                Script{}
                    .reply("220 Ready")
                    .expect("EPSV")
                    .passive(DataPlan{}.expectUpload(1024u).hold())
                    .beginData()
                    .expectDisconnect()
            );
            const Proxy::Test::FakeProxy proxy{forwardingAsFtpTest(Proxy::ProxyKind::Socks5)};
            const auto connection = connectedThrough(proxy, server_->address());
            const auto data = openData(connection, options);
            if (!data)
            {
                ADD_FAILURE() << data.error().toString();
                return {};
            }
            const auto start = std::chrono::steady_clock::now();
            const auto finished =
                run(connection,
                    [data = *data,
                        content = std::move(content)]() -> asio::awaitable<std::expected<void, RemoteIo::RemoteError>>
                    {
                        if (auto written = co_await data->writeAll(asio::buffer(content)); !written)
                            co_return written;
                        co_return co_await data->finishUpload();
                    });
            const auto took = std::chrono::steady_clock::now() - start;
            EXPECT_FALSE(finished) << "the upload ended without the server's end";
            if (!finished)
                EXPECT_EQ(finished.error().kind, RemoteIo::RemoteErrorKind::TimedOut) << finished.error().toString();
            return took;
        }

        /**
         * @brief The target of the proxy's last tunnel, the data connection's.
         */
        static Proxy::Test::RequestedTarget lastTarget(Proxy::Test::FakeProxy const& proxy)
        {
            const auto requested = proxy.requestedTargets();
            EXPECT_FALSE(requested.empty());
            if (requested.empty())
                return {};
            return requested.back();
        }
    };

    TEST_F(ProxyDataConnectionTests, ExtendedPassiveDataGoesThroughTheProxyToTheServer)
    {
        server_->addConnection(
            Script{}
                .reply("220 Ready")
                .expect("EPSV")
                .passive(DataPlan{}.send("file content", 5u))
                .beginData()
                .awaitData()
                .expectDisconnect()
        );
        // The data's first bytes come in the write of the proxy's answer.
        const Proxy::Test::FakeProxy proxy{forwarding(Proxy::ProxyKind::Socks5)};
        const auto connection = connectedThrough(proxy, server_->address());

        const auto data = openData(connection);

        ASSERT_TRUE(data) << data.error().toString();
        EXPECT_EQ((*data)->remoteEndpoint(), loopback(proxy.port()));
        expectText(readAll(connection, *data), "file content");
        EXPECT_EQ(proxy.tunnels(), 2);
        const auto target = lastTarget(proxy);
        EXPECT_EQ(target.host, server_->address());
        EXPECT_NE(target.port, server_->port());
        EXPECT_EQ(commandsOf(connection), (std::vector<std::string>{"EPSV"}));
    }

    TEST_F(ProxyDataConnectionTests, PassiveDataGoesThroughTheProxyToTheServerNotToTheAnnouncedAddress)
    {
        server_->addConnection(
            Script{}
                .reply("220 Ready")
                .expect("PASV")
                .passive(
                    DataPlan{}.announceAs("227 Entering Passive Mode (203,0,113,7,{high},{low}).").send("passive")
                )
                .beginData()
                .awaitData()
                .expectDisconnect()
        );
        const Proxy::Test::FakeProxy proxy{forwarding(Proxy::ProxyKind::HttpConnect)};
        const auto connection = connectedThrough(proxy, server_->address());
        auto options = quickDataOptions();
        options.extendedPassive = ExtendedPassive::Never;

        const auto data = openData(connection, options);

        ASSERT_TRUE(data) << data.error().toString();
        expectText(readAll(connection, *data), "passive");
        EXPECT_EQ(proxy.tunnels(), 2);
        EXPECT_EQ(lastTarget(proxy).host, server_->address());
    }

    TEST_F(ProxyDataConnectionTests, TheProxyGetsTheServersNameForTheDataWhenItGotItForTheControl)
    {
        server_->addConnection(
            Script{}
                .reply("220 Ready")
                .expect("EPSV")
                .passive(DataPlan{}.send("named"))
                .beginData()
                .awaitData()
                .expectDisconnect()
        );
        const Proxy::Test::FakeProxy proxy{forwardingAsFtpTest(Proxy::ProxyKind::Socks5)};
        const auto connection = connectedThrough(proxy, "ftp.test");

        const auto data = openData(connection);

        ASSERT_TRUE(data) << data.error().toString();
        expectText(readAll(connection, *data), "named");
        const auto target = lastTarget(proxy);
        EXPECT_EQ(target.host, "ftp.test");
        EXPECT_EQ(target.addressType, 3);
    }

    TEST_F(ProxyDataConnectionTests, ATrustedPassiveAddressGoesToTheProxy)
    {
        // A server given by name may be IPv4, so PASV is allowed.
        server_->addConnection(
            Script{}
                .reply("220 Ready")
                .expect("PASV")
                .passive(DataPlan{}.send("trusted"))
                .beginData()
                .awaitData()
                .expectDisconnect()
        );
        const Proxy::Test::FakeProxy proxy{forwardingAsFtpTest(Proxy::ProxyKind::Socks5)};
        const auto connection = connectedThrough(proxy, "ftp.test");
        auto options = quickDataOptions();
        options.extendedPassive = ExtendedPassive::Never;
        options.trustPassiveAddress = true;

        const auto data = openData(connection, options);

        ASSERT_TRUE(data) << data.error().toString();
        expectText(readAll(connection, *data), "trusted");
        const auto target = lastTarget(proxy);
        EXPECT_EQ(target.host, server_->address());
        EXPECT_EQ(target.addressType, 1);
    }

    TEST_F(ProxyDataConnectionTests, ADataTunnelTheSocks5ProxyRefusesIsNoReasonToSwitchToPassive)
    {
        auto script = forwarding(Proxy::ProxyKind::Socks5);
        script.socksRefusal = 2u;
        script.refusedConnects = 1;
        script.firstRefusedConnect = 1;
        expectARefusedDataTunnelKeepsExtendedPassive(std::move(script), RemoteIo::RemoteErrorKind::ProxyRefused);
    }

    TEST_F(ProxyDataConnectionTests, ADataTunnelTheHttpProxyRefusesIsNoReasonToSwitchToPassive)
    {
        auto script = forwarding(Proxy::ProxyKind::HttpConnect);
        script.httpRefusal = "403 Forbidden";
        script.refusedConnects = 1;
        script.firstRefusedConnect = 1;
        expectARefusedDataTunnelKeepsExtendedPassive(std::move(script), RemoteIo::RemoteErrorKind::ProxyRefused);
    }

    TEST_F(ProxyDataConnectionTests, ADataTunnelWhoseProxyLoginIsRefusedIsNoReasonToSwitchToPassive)
    {
        auto script = forwarding(Proxy::ProxyKind::Socks5);
        script.login = Proxy::Test::FakeLogin{.user = "user", .password = "secret"};
        script.firstRefusedLogin = 1;
        expectARefusedDataTunnelKeepsExtendedPassive(
            std::move(script), RemoteIo::RemoteErrorKind::ProxyAuthenticationFailed
        );
    }

    TEST_F(ProxyDataConnectionTests, AProxyThatTakesNoDataConnectionIsNoReasonToSwitchToPassive)
    {
        server_->addConnection(
            Script{}
                .reply("220 Ready")
                .expect("EPSV")
                .passive(DataPlan{})
                .expect("NOOP")
                .reply("200 Fine")
                .expectDisconnect()
        );
        Proxy::Test::FakeProxy proxy{forwarding(Proxy::ProxyKind::Socks5)};
        const auto connection = connectedThrough(proxy, server_->address());
        proxy.stopListening();
        const auto choice = std::make_shared<PassiveChoice>();

        // Windows repeats a refused connect for two seconds before it reports the refusal.
        auto options = quickDataOptions();
        options.connectTimeout = 10s;

        const auto data = openData(connection, options, choice);

        ASSERT_FALSE(data);
        EXPECT_EQ(data.error().kind, RemoteIo::RemoteErrorKind::NoConnection) << data.error().toString();
        EXPECT_TRUE(data.error().message.contains(Proxy::describe(proxy.route()))) << data.error().toString();
        EXPECT_FALSE(choice->extendedPassiveFailed());
        expectReply(execute(connection, command(Verb::Noop)), 200);
        EXPECT_EQ(commandsOf(connection), (std::vector<std::string>{"EPSV", "NOOP"}));
    }

    TEST_F(ProxyDataConnectionTests, ACancelDuringTheDataTunnelsHandshakeCancelsTheOpen)
    {
        server_->addConnection(
            Script{}
                .reply("220 Ready")
                .expect("EPSV")
                .passive(DataPlan{})
                .expect("NOOP")
                .reply("200 Fine")
                .expectDisconnect()
        );
        auto script = forwarding(Proxy::ProxyKind::Socks5);
        script.stalledConnects = 1;
        script.firstStalledConnect = 1;
        Proxy::Test::FakeProxy proxy{script};
        const auto connection = connectedThrough(proxy, server_->address());
        asio::cancellation_signal cancel{};
        // Runs on the proxy's thread once the data tunnel's request arrived.
        proxy.onStall(
            [&cancel, strand = connection->strand()]()
            {
                asio::post(
                    strand,
                    [&cancel]()
                    {
                        cancel.emit(asio::cancellation_type::terminal);
                    }
                );
            }
        );
        const auto choice = std::make_shared<PassiveChoice>();

        auto opening = asio::co_spawn(
            connection->strand(),
            DataConnection::open(connection, quickDataOptions(), choice),
            asio::bind_cancellation_slot(cancel.slot(), asio::use_future)
        );

        ASSERT_EQ(opening.wait_for(20s), std::future_status::ready);
        const auto data = opening.get();
        ASSERT_FALSE(data);
        EXPECT_EQ(data.error().kind, RemoteIo::RemoteErrorKind::Cancelled) << data.error().toString();
        EXPECT_FALSE(choice->extendedPassiveFailed());
        expectReply(execute(connection, command(Verb::Noop)), 200);
    }

    TEST_F(ProxyDataConnectionTests, ARefusedDataTunnelFailsTheTransferNamingTheProxy)
    {
        server_->addConnection(
            Script{}
                .reply("220 Ready")
                .expect("EPSV")
                .passive(DataPlan{})
                .expect("NOOP")
                .reply("200 Fine")
                .expectDisconnect()
        );
        auto script = forwarding(Proxy::ProxyKind::HttpConnect);
        script.httpRefusal = "403 Forbidden";
        script.refusedConnects = 1;
        script.firstRefusedConnect = 1;
        const Proxy::Test::FakeProxy proxy{script};
        const auto connection = connectedThrough(proxy, server_->address());

        const auto result = download(connection, {.path = "file"});

        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().kind, RemoteIo::RemoteErrorKind::ProxyRefused) << result.error().toString();
        EXPECT_TRUE(result.error().message.contains(Proxy::describe(proxy.route()))) << result.error().toString();
        EXPECT_TRUE(result.error().message.contains("403")) << result.error().toString();
        expectReply(execute(connection, command(Verb::Noop)), 200);
    }

    TEST_F(ProxyDataConnectionTests, ADataPortTheProxyCannotReachFallsBackToPassive)
    {
        // As a port that cannot be connected without a proxy.
        server_->addConnection(
            Script{}
                .reply("220 Ready")
                .expect("EPSV")
                .passive(DataPlan{}.announce("127.0.0.1", closedPort()))
                .expect("PASV")
                .passive(DataPlan{}.send("through PASV"))
                .beginData()
                .awaitData()
                .expectDisconnect()
        );
        const Proxy::Test::FakeProxy proxy{forwarding(Proxy::ProxyKind::Socks5)};
        const auto connection = connectedThrough(proxy, server_->address());
        const auto choice = std::make_shared<PassiveChoice>();

        const auto data = openData(connection, quickDataOptions(), choice);

        ASSERT_TRUE(data) << data.error().toString();
        expectText(readAll(connection, *data), "through PASV");
        EXPECT_TRUE(choice->extendedPassiveFailed());
    }

    TEST_F(ProxyDataConnectionTests, AnIpVersion6ServerBehindTheProxyGetsExtendedPassiveOnly)
    {
        auto started = ScriptedFtpServer::start({.ipv6 = true});
        if (!started)
            GTEST_SKIP() << "No IPv6 loopback: " << started.error();
        server_ = std::move(started).value();
        server_->addConnection(Script{}.reply("220 Ready").expect("EPSV").reply("500 No").expectDisconnect());
        // The proxy itself is reached over IPv4.
        const Proxy::Test::FakeProxy proxy{forwarding(Proxy::ProxyKind::Socks5)};
        const auto connection = connectedThrough(proxy, server_->address());

        const auto data = openData(connection);

        ASSERT_FALSE(data);
        EXPECT_EQ(commandsOf(connection), (std::vector<std::string>{"EPSV"}));
    }

    TEST_F(ProxyDataConnectionTests, ADataTunnelThatOutlastsTheConnectTimeoutNamesTheProxy)
    {
        server_->addConnection(
            Script{}
                .reply("220 Ready")
                .expect("EPSV")
                .passive(DataPlan{})
                .expect("NOOP")
                .reply("200 Fine")
                .expectDisconnect()
        );
        auto script = forwarding(Proxy::ProxyKind::Socks5);
        script.stalledConnects = 1;
        script.firstStalledConnect = 1;
        const Proxy::Test::FakeProxy proxy{script};
        const auto connection = connectedThrough(proxy, server_->address());
        auto options = quickDataOptions();
        options.extendedPassive = ExtendedPassive::Always;
        options.connectTimeout = 300ms;

        const auto data = openData(connection, options);

        ASSERT_FALSE(data);
        EXPECT_EQ(data.error().kind, RemoteIo::RemoteErrorKind::TimedOut) << data.error().toString();
        EXPECT_TRUE(data.error().message.contains(Proxy::describe(proxy.route()))) << data.error().toString();
        expectReply(execute(connection, command(Verb::Noop)), 200);
    }

    TEST_F(ProxyDataConnectionTests, ADataConnectionThroughTheProxyResumesTheControlSession)
    {
        server_->addConnection(
            securedScript(DataPlan{}.tls({.requireResumption = true}).send("secret")).awaitData().expectDisconnect()
        );
        const Proxy::Test::FakeProxy proxy{forwardingAsFtpTest(Proxy::ProxyKind::Socks5)};
        const auto tls = settings();
        const auto connection = securedThrough(proxy, tls);
        const auto data = openData(connection);
        ASSERT_TRUE(data) << data.error().toString();

        const auto secured = secure(connection, *data, tls, true);

        ASSERT_TRUE(secured) << secured.error().toString();
        EXPECT_TRUE((*data)->resumed());
        expectText(readAll(connection, *data), "secret");
        EXPECT_EQ(proxy.tunnels(), 2);
    }

    TEST_F(ProxyDataConnectionTests, AnUploadThroughTheProxyEndsOnceTheServerTookIt)
    {
        Script script{};
        script.reply("220 Ready");
        storeWith(script, DataPlan{}.expectUpload(1u << 20u), "150 Ok to send data.")
            .beginData()
            .awaitData()
            .reply("226 Transfer complete.")
            .expectDisconnect();
        server_->addConnection(std::move(script));
        const Proxy::Test::FakeProxy proxy{forwardingAsFtpTest(Proxy::ProxyKind::HttpConnect)};
        const auto connection = connectedThrough(proxy, server_->address());
        const std::string content(300u * 1024u, 's');

        const auto result = upload(connection, {.path = "file"}, content);

        ASSERT_TRUE(result) << result.error().toString();
        EXPECT_EQ(result->bytes, content.size());
        EXPECT_EQ(uploadedAfterDisconnect(connection), content);
    }

    TEST_F(ProxyDataConnectionTests, AnUploadTheProxyPassesOnSlowlyEndsAfterTheInactivityTimeout)
    {
        expectALateEndCompletesTheUpload(false);
    }

    TEST_F(ProxyDataConnectionTests, ATlsUploadTheProxyPassesOnSlowlyEndsAfterTheInactivityTimeout)
    {
        expectALateEndCompletesTheUpload(true);
    }

    TEST_F(ProxyDataConnectionTests, AnUploadThroughTheProxyThatTheServerNeverEndsTimesOut)
    {
        auto options = quickDataOptions();
        options.inactivityTimeout = 300ms;
        options.proxiedUploadEndTimeout = 900ms;
        EXPECT_GT(timeToGiveUpOn("small", options), 2 * options.inactivityTimeout);
    }

    TEST_F(ProxyDataConnectionTests, AnEmptyUploadThroughTheProxyWaitsForItsEndNoLongerThanADirectOne)
    {
        auto options = quickDataOptions();
        options.inactivityTimeout = 300ms;
        options.proxiedUploadEndTimeout = 1min;
        EXPECT_LT(timeToGiveUpOn("", options), 30s);
    }

    TEST(UploadEndTimeoutTests, OnlyAProxyMakesTheEndOfAnUploadWaitLongerThanTheInactivityTimeout)
    {
        DataConnectionOptions options{};
        EXPECT_EQ(uploadEndTimeout(options, false), options.inactivityTimeout);
        EXPECT_EQ(uploadEndTimeout(options, true), 5min);
        options.inactivityTimeout = 10min;
        EXPECT_EQ(uploadEndTimeout(options, true), 10min);
    }

    TEST_F(ProxyDataConnectionTests, ACutUploadThroughTheProxyIsNotComplete)
    {
        // Proxies turn the client's reset into a normal end, so the server answers 226 for the cut file.
        Script script{};
        script.reply("220 Ready");
        storeWith(script, DataPlan{}.expectUpload(1024u), "150 Ok to send data.")
            .beginData()
            .awaitData()
            .abortSequence(AbortReplies::FinalOnly)
            .expect("PWD")
            .reply(currentDirectory)
            .expect("NOOP")
            .reply("200 Fine")
            .expectDisconnect();
        server_->addConnection(std::move(script));
        const Proxy::Test::FakeProxy proxy{forwardingAsFtpTest(Proxy::ProxyKind::Socks5)};
        const auto connection = connectedThrough(proxy, server_->address());
        const TransferSession session{.control = connection, .passiveChoice = std::make_shared<PassiveChoice>()};

        const auto finished =
            run(connection,
                [session]() -> asio::awaitable<UploadOutcome>
                {
                    auto started = co_await Upload::start(session, {.path = "file"}, quickTransferOptions());
                    if (!started)
                        co_return std::unexpected(std::move(started).error());
                    auto const upload = std::move(started).value();
                    if (auto written = co_await upload->write(asio::buffer(std::string_view{"partial"})); !written)
                        co_return std::unexpected(std::move(written).error());
                    upload->abort();
                    co_return co_await upload->finish();
                });

        ASSERT_FALSE(finished);
        EXPECT_EQ(finished.error().kind, RemoteIo::RemoteErrorKind::Cancelled) << finished.error().toString();
        expectReply(execute(connection, command(Verb::Noop)), 200);
    }

    TEST_F(ProxyDataConnectionTests, ADataConnectionTheServerRefusesNamesTheProxy)
    {
        // What vsftpd answers a data connection from another address than the control connection's.
        server_->addConnection(
            Script{}
                .reply("220 Ready")
                .expect("EPSV")
                .passive(DataPlan{})
                .expect("RETR", "file")
                .reply("425 Security: Bad IP connecting.")
                .expect("NOOP")
                .reply("200 Fine")
                .expectDisconnect()
        );
        const Proxy::Test::FakeProxy proxy{forwardingAsFtpTest(Proxy::ProxyKind::Socks5)};
        const auto connection = connectedThrough(proxy, server_->address());

        const auto result = download(connection, {.path = "file"});

        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().protocolCode, 425) << result.error().toString();
        EXPECT_TRUE(result.error().message.contains(Proxy::describe(proxy.route()))) << result.error().toString();
        EXPECT_TRUE(result.error().message.contains("Bad IP connecting")) << result.error().toString();
        expectReply(execute(connection, command(Verb::Noop)), 200);
    }

#ifndef _WIN32
    /**
     * @brief Transfers against every selected server through a fake proxy of @p kind, which forwards to the server as
     *        a real proxy does: each data connection a tunnel of its own.
     */
    template <Proxy::ProxyKind kind>
    class TransferThroughProxyConformance : public TransferConformance
    {
      protected:
        std::expected<LoginResult, RemoteIo::RemoteError>
        login(std::shared_ptr<ControlConnection> const& connection, LoginOptions loginOptions) override
        {
            const std::vector<asio::ip::tcp::endpoint> endpoints{loopback(proxy_.port())};
            ProxyPassage passage{
                .route = proxy_.route(), .targets = {Proxy::Target{.host = endpoint_.address, .port = port()}}
            };
            return onStrand(
                connection,
                [connection, endpoints, loginOptions = std::move(loginOptions), passage = std::move(passage)]()
                    -> asio::awaitable<std::expected<LoginResult, RemoteIo::RemoteError>>
                {
                    co_return co_await logIn(connection, endpoints, loginOptions, passage);
                }
            );
        }

        /**
         * @brief Uploads and downloads in turn, each data connection resuming the control connection's TLS session
         *        where the server does that.
         */
        void expectTransfersThroughTheProxy()
        {
            const auto resumes = mode() != TlsMode::None && profile_.expectations.resumesDataSessions;
            constexpr int rounds = 3;
            for (int round = 0; round < rounds; ++round)
            {
                const auto name = fmt::format("proxied-{}.bin", round);
                const auto content = uploadContent(100'000u + static_cast<std::size_t>(round));
                const auto uploaded = upload({.path = pathOf(name)}, content);
                ASSERT_TRUE(uploaded) << name << ": " << uploaded.error().toString();
                EXPECT_EQ(uploaded->resumedSession, resumes) << name;
                const auto downloaded = download({.path = pathOf(name), .expectedSize = content.size()});
                ASSERT_TRUE(downloaded) << name << ": " << downloaded.error().toString();
                EXPECT_TRUE(downloaded->content == content) << name;
                EXPECT_EQ(downloaded->result.resumedSession, resumes) << name;
            }
            // A TLS login was refused its certificate once before, through a tunnel of its own.
            const auto controlTunnels = mode() == TlsMode::None ? 1 : 2;
            EXPECT_EQ(proxy_.tunnels(), controlTunnels + 2 * rounds);
            for (auto const& requested : proxy_.requestedTargets())
                EXPECT_EQ(requested.host, endpoint_.address);
        }

        /**
         * @brief An upload cut through the proxy is reported as cut, although the server may take it as complete,
         *        and continues with REST.
         */
        void expectACutUploadIsNotComplete()
        {
            const auto content = uploadContent(4u << 20u);
            const auto path = pathOf("cut.bin");
            constexpr std::size_t written = 1u << 20u;
            const auto cut = onStrand(
                connection_,
                [session = session_, path, content]() -> asio::awaitable<UploadOutcome>
                {
                    auto started = co_await Upload::start(session, {.path = path}, transferOptions());
                    if (!started)
                        co_return std::unexpected(std::move(started).error());
                    auto const upload = std::move(started).value();
                    constexpr std::size_t chunkSize = 256u * 1024u;
                    for (std::size_t offset = 0u; offset < written; offset += chunkSize)
                    {
                        if (auto sent = co_await upload->write(asio::buffer(content.data() + offset, chunkSize));
                            !sent)
                            co_return std::unexpected(std::move(sent).error());
                    }
                    upload->abort();
                    co_return co_await upload->finish();
                }
            );
            ASSERT_FALSE(cut);
            EXPECT_EQ(cut.error().kind, RemoteIo::RemoteErrorKind::Cancelled) << cut.error().toString();
            ASSERT_NO_FATAL_FAILURE(expectUsableLogin());
            const auto sizeReply = execute(Command{.verb = Verb::Size, .argument = path});
            ASSERT_TRUE(sizeReply) << sizeReply.error().toString();
            const auto kept = parseSizeReply(*sizeReply);
            ASSERT_TRUE(kept) << kept.error().toString();
            EXPECT_LE(*kept, written);
            const auto rest = upload({.path = path, .offset = *kept}, content.substr(*kept));
            ASSERT_TRUE(rest) << rest.error().toString();
            ASSERT_NO_FATAL_FAILURE(expectDownload({.path = path, .expectedSize = content.size()}, content));
        }

      private:
        static Proxy::Test::FakeProxyScript script()
        {
            auto proxyScript = forwarding(kind);
            // An upload's data connection and a TLS one wait for the client to speak first.
            proxyScript.greetingWithReply = false;
            return proxyScript;
        }

      protected:
        Proxy::Test::FakeProxy proxy_{script()};
    };

    class Socks5TransferConformance : public TransferThroughProxyConformance<Proxy::ProxyKind::Socks5>
    {};

    class HttpTransferConformance : public TransferThroughProxyConformance<Proxy::ProxyKind::HttpConnect>
    {};

    TEST_P(Socks5TransferConformance, TransfersThroughTheProxy)
    {
        expectTransfersThroughTheProxy();
    }

    TEST_P(Socks5TransferConformance, ACutUploadThroughTheProxyIsNotComplete)
    {
        expectACutUploadIsNotComplete();
    }

    TEST_P(HttpTransferConformance, TransfersThroughTheProxy)
    {
        expectTransfersThroughTheProxy();
    }

    TEST_P(HttpTransferConformance, ACutUploadThroughTheProxyIsNotComplete)
    {
        expectACutUploadIsNotComplete();
    }

    namespace
    {
        std::string proxyConformanceName(::testing::TestParamInfo<std::tuple<std::string, TlsMode>> const& info)
        {
            const auto mode = std::get<1>(info.param);
            if (mode == TlsMode::Explicit)
                return std::get<0>(info.param) + "Explicit";
            if (mode == TlsMode::Implicit)
                return std::get<0>(info.param) + "Implicit";
            return std::get<0>(info.param) + "Plain";
        }
    }

    INSTANTIATE_TEST_SUITE_P(
        Conformance,
        Socks5TransferConformance,
        ::testing::Combine(
            ::testing::ValuesIn(selectedServers()),
            ::testing::Values(TlsMode::None, TlsMode::Explicit, TlsMode::Implicit)
        ),
        proxyConformanceName
    );

    INSTANTIATE_TEST_SUITE_P(
        Conformance,
        HttpTransferConformance,
        ::testing::Combine(
            ::testing::ValuesIn(selectedServers()),
            ::testing::Values(TlsMode::None, TlsMode::Explicit, TlsMode::Implicit)
        ),
        proxyConformanceName
    );
#endif
}
