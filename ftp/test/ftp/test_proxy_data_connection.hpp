#pragma once

#include "test_proxy_connect.hpp"
#include "test_upload.hpp"

#include <ftp/client/data_connection.hpp>
#include <ftp/client/transfer.hpp>
#include <proxy/support/fake_proxy.hpp>

#include <boost/asio/ip/tcp.hpp>
#include <gtest/gtest.h>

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
         * @brief A control connection through @p proxy to the server, which the proxy is asked for as @p host.
         */
        std::shared_ptr<ControlConnection> connectedThrough(Proxy::Test::FakeProxy const& proxy, std::string host)
        {
            const auto connection = makeConnection();
            const std::vector<asio::ip::tcp::endpoint> endpoints{loopback(proxy.port())};
            ProxyPassage passage{
                .route = proxy.route(), .targets = {Proxy::Target{.host = std::move(host), .port = server_->port()}}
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
         * @brief A proxy of @p script that refuses the data tunnel fails the data connection naming the proxy, keeps
         *        EPSV for the session and leaves the control connection usable.
         */
        void expectARefusedDataTunnelKeepsExtendedPassive(Proxy::Test::FakeProxyScript script)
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
            script.refusedConnects = 1;
            script.firstRefusedConnect = 1;
            const Proxy::Test::FakeProxy proxy{std::move(script)};
            const auto connection = connectedThrough(proxy, server_->address());
            const auto choice = std::make_shared<PassiveChoice>();

            const auto data = openData(connection, quickDataOptions(), choice);

            ASSERT_FALSE(data);
            EXPECT_EQ(data.error().kind, RemoteIo::RemoteErrorKind::ProxyRefused) << data.error().toString();
            EXPECT_TRUE(data.error().message.contains(Proxy::describe(proxy.route()))) << data.error().toString();
            EXPECT_FALSE(choice->extendedPassiveFailed());
            expectReply(execute(connection, command(Verb::Noop)), 200);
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
        expectARefusedDataTunnelKeepsExtendedPassive(std::move(script));
    }

    TEST_F(ProxyDataConnectionTests, ADataTunnelTheHttpProxyRefusesIsNoReasonToSwitchToPassive)
    {
        auto script = forwarding(Proxy::ProxyKind::HttpConnect);
        script.httpRefusal = "403 Forbidden";
        expectARefusedDataTunnelKeepsExtendedPassive(std::move(script));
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
}
