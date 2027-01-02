#pragma once

#include "common_fixture.hpp"

#include <proxy/support/fake_proxy.hpp>
#include <proxy/tunnel.hpp>
#include <ssh/proxy_connect.hpp>
#include <ssh/sftp_session.hpp>

#include <fmt/format.h>
#include <gtest/gtest.h>

#ifndef _WIN32
#    include <fcntl.h>
#    include <netinet/in.h>
#    include <netinet/tcp.h>
#    include <sys/resource.h>
#    include <sys/socket.h>
#    include <unistd.h>
#endif

#include <cerrno>
#include <chrono>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>

namespace SecureShell::Test
{
    using namespace std::chrono_literals;

    class ProxyConnectTests : public CommonFixture
    {
      protected:
        /**
         * @brief The mock server at @p port through @p proxy in @p mode. The SSH config is bypassed, so the config of
         *        the user running the tests cannot change the outcome.
         */
        Persistence::SshSessionOptions
        optionsThrough(unsigned short port, Proxy::Test::FakeProxy const& proxy, Persistence::ProxyMode mode)
        {
            auto options = getSessionOptions(port);
            options.sshOptions->bypassConfig = true;
            Persistence::ProxyOptions proxyOptions{};
            proxyOptions.mode = mode;
            proxyOptions.host = "127.0.0.1";
            proxyOptions.port = proxy.port();
            options.proxyOptions = proxyOptions;
            return options;
        }

        /**
         * @brief The mock server at @p port through the proxy the environment variables name, the SSH config bypassed.
         */
        Persistence::SshSessionOptions optionsFromEnvironment(unsigned short port)
        {
            auto options = getSessionOptions(port);
            options.sshOptions->bypassConfig = true;
            Persistence::ProxyOptions proxyOptions{};
            proxyOptions.mode = Persistence::ProxyMode::Environment;
            options.proxyOptions = proxyOptions;
            return options;
        }

        /**
         * @brief An environment of @p variables, and @p password as the answer of every password prompt, which also
         *        notes how many connections @p proxy had accepted by then.
         */
        Proxy::ProxyAccess accessWith(
            std::map<std::string, std::string> variables,
            std::optional<std::string> password = std::nullopt,
            Proxy::Test::FakeProxy const* proxy = nullptr
        )
        {
            return Proxy::ProxyAccess{
                .environment = [variables = std::move(variables)](std::string const& name) -> std::optional<std::string>
                {
                    const auto found = variables.find(name);
                    if (found == variables.end())
                        return std::nullopt;
                    return found->second;
                },
                .password =
                    [this, password = std::move(password), proxy](Proxy::ProxyRoute const&)
                {
                    ++passwordsAsked_;
                    if (proxy)
                        connectionsWhenAsked_ = proxy->connections();
                    return password;
                },
                .passwordRefused =
                    [this](Proxy::ProxyRoute const&)
                {
                    ++passwordsRefused_;
                },
            };
        }

        std::expected<std::unique_ptr<Session>, std::string>
        connectSession(Persistence::SshSessionOptions const& options, Proxy::ProxyAccess const& access)
        {
            return makeSession(
                options,
                +[](char const*, char* buf, std::size_t length, int, int, void*)
                {
                    static constexpr std::string_view password = "test";
                    std::strncpy(buf, password.data(), std::min(password.size(), length - 1));
                    return 0;
                },
                nullptr,
                nullptr,
                nullptr,
                trustingTheMockServer(),
                []() {},
                access
            );
        }

        /** @brief Starts @p session and reads a file's attributes over SFTP. */
        static void expectSftpWorks(Session& session)
        {
            session.start();
            const auto created = session.createSftpSession().get();
            ASSERT_TRUE(created.has_value()) << created.error().toString();
            const auto sftp = created->lock();
            ASSERT_TRUE(sftp);
            const auto information = sftp->stat(remote("/home/test/large.txt")).get();
            EXPECT_TRUE(information.has_value());
        }

        static Proxy::Test::FakeProxyScript forwardingTo(unsigned short port, Proxy::ProxyKind kind)
        {
            return Proxy::Test::FakeProxyScript{.kind = kind, .forwardTo = port};
        }

        int passwordsAsked_{0};
        int passwordsRefused_{0};
        int connectionsWhenAsked_{-1};
    };

    TEST(ProxyUseTests, ADirectSessionGoesThroughTheProxyOfEveryMode)
    {
        for (
            const auto mode :
            {Persistence::ProxyMode::Environment, Persistence::ProxyMode::Socks5, Persistence::ProxyMode::HttpConnect}
        )
            EXPECT_EQ(proxyUseOf(mode, SessionConnection::Direct), ProxyUse::Proxy);
    }

    TEST(ProxyUseTests, AJumpOrCommandBypassesTheProxyOfTheEnvironment)
    {
        EXPECT_EQ(proxyUseOf(Persistence::ProxyMode::Environment, SessionConnection::ProxyJump), ProxyUse::Bypass);
        EXPECT_EQ(proxyUseOf(Persistence::ProxyMode::Environment, SessionConnection::ProxyCommand), ProxyUse::Bypass);
    }

    TEST(ProxyUseTests, AJumpOrCommandRefusesTheProxyOfTheSettings)
    {
        EXPECT_EQ(proxyUseOf(Persistence::ProxyMode::Socks5, SessionConnection::ProxyJump), ProxyUse::Refuse);
        EXPECT_EQ(proxyUseOf(Persistence::ProxyMode::HttpConnect, SessionConnection::ProxyCommand), ProxyUse::Refuse);
    }

    TEST(ProxyUseTests, AConnectionTheScanCannotTellCountsAsAJump)
    {
        const std::expected<SessionConnection, std::string> unknown = std::unexpected(std::string{"Match exec"});
        EXPECT_EQ(proxyUseOf(Persistence::ProxyMode::Environment, unknown), ProxyUse::Bypass);
        EXPECT_EQ(proxyUseOf(Persistence::ProxyMode::Socks5, unknown), ProxyUse::Refuse);
        EXPECT_EQ(proxyUseOf(Persistence::ProxyMode::HttpConnect, unknown), ProxyUse::Refuse);
    }

    TEST(ConnectTimeoutTests, TheConnectTimeoutCountsAsLibsshCountsIt)
    {
        EXPECT_EQ(connectTimeoutOf(Persistence::SshOptions{}), std::chrono::seconds{10});
        Persistence::SshOptions seconds{};
        seconds.connectTimeoutSeconds = 3;
        EXPECT_EQ(connectTimeoutOf(seconds), std::chrono::seconds{3});
        Persistence::SshOptions belowOneMillisecond{};
        belowOneMillisecond.connectTimeoutUSeconds = 500;
        EXPECT_EQ(connectTimeoutOf(belowOneMillisecond), std::chrono::seconds{10});
        Persistence::SshOptions partMillisecond{};
        partMillisecond.connectTimeoutUSeconds = 1500;
        EXPECT_EQ(connectTimeoutOf(partMillisecond), std::chrono::milliseconds{1});
    }

    TEST(UnavailableJumpTests, OnlyWindowsWarnsAboutAJumpAndNamesNoCommand)
    {
        Persistence::SshOptions options{};
        options.proxyJump = "bastion.test";
        options.proxyCommand = "connect --password secret";
        EXPECT_FALSE(unavailableJumpWarning("server.test", options, Paths::LocalPlatform::Posix));

        const auto both = unavailableJumpWarning("server.test", options, Paths::LocalPlatform::Windows);
        ASSERT_TRUE(both);
        EXPECT_TRUE(both->starts_with("Proxy Command is not available on Windows")) << *both;
        EXPECT_FALSE(both->contains("secret")) << *both;

        options.proxyCommand = "none";
        const auto jump = unavailableJumpWarning("server.test", options, Paths::LocalPlatform::Windows);
        ASSERT_TRUE(jump);
        EXPECT_TRUE(jump->starts_with("Proxy Jump is not available on Windows")) << *jump;
    }

    TEST(UnavailableJumpTests, NoneAndNothingAreNoReasonToWarn)
    {
        Persistence::SshOptions options{};
        EXPECT_FALSE(unavailableJumpWarning("server.test", options, Paths::LocalPlatform::Windows));
        options.proxyJump = "None";
        options.proxyCommand = "none";
        EXPECT_FALSE(unavailableJumpWarning("server.test", options, Paths::LocalPlatform::Windows));
    }

    TEST(LibsshProxyCommandTests, AProxyCommandLibsshHoldsIsSeenAndNoneIsNot)
    {
        const std::unique_ptr<ssh_session_struct, decltype(&ssh_free)> session{ssh_new(), &ssh_free};
        ASSERT_TRUE(session);
        EXPECT_FALSE(holdsProxyCommand(session.get()));
        ASSERT_EQ(ssh_options_set(session.get(), SSH_OPTIONS_PROXYCOMMAND, "nc %h %p"), SSH_OK);
        EXPECT_TRUE(holdsProxyCommand(session.get()));
        ASSERT_EQ(ssh_options_set(session.get(), SSH_OPTIONS_PROXYCOMMAND, "none"), SSH_OK);
        EXPECT_FALSE(holdsProxyCommand(session.get()));
    }

    TEST(SocketNumberTests, ASocketThatCannotGetALowerNumberIsRefusedNamingIt)
    {
        // Not open, so there is nothing to give a lower number.
        constexpr socket_t unopened = 1'000'000'001;
        const auto refused = numberedForLibssh(OwnedSocket{unopened});
        ASSERT_FALSE(refused.has_value());
        EXPECT_NE(refused.error().find("1000000001"), std::string::npos) << refused.error();
    }

#ifndef _WIN32
    TEST(SocketNumberTests, ASocketLibsshKeepsWholeIsLeftAsItIs)
    {
        OwnedSocket socket{::socket(AF_INET, SOCK_STREAM, 0)};
        ASSERT_TRUE(socket.valid());
        const auto number = socket.get();
        const auto kept = numberedForLibssh(std::move(socket));
        ASSERT_TRUE(kept.has_value()) << kept.error();
        EXPECT_EQ(kept->get(), number);
    }

    TEST(SocketNumberTests, ASocketAboveWhatLibsshKeepsWholeGetsALowerNumber)
    {
        rlimit limit{};
        ASSERT_EQ(getrlimit(RLIMIT_NOFILE, &limit), 0);
        const auto needed = static_cast<rlim_t>(largestLibsshSocket) + 2u;
        if (limit.rlim_max < needed)
            GTEST_SKIP() << "The hard limit of open descriptors is below " << needed;
        const auto saved = limit;
        limit.rlim_cur = std::max(limit.rlim_cur, needed);
        ASSERT_EQ(setrlimit(RLIMIT_NOFILE, &limit), 0);
        const auto restore = Nui::ScopeExit{[saved]() noexcept
            {
                setrlimit(RLIMIT_NOFILE, &saved);
            }};

        OwnedSocket low{::socket(AF_INET, SOCK_STREAM, 0)};
        ASSERT_TRUE(low.valid());
        OwnedSocket high{fcntl(low.get(), F_DUPFD, largestLibsshSocket + 1)};
        // macOS raises the limit, but has a lower one of its own for each process.
        if (!high.valid() && (errno == EMFILE || errno == EINVAL))
            GTEST_SKIP() << "The system gives this process no descriptor above " << largestLibsshSocket;
        ASSERT_TRUE(high.valid());
        low.close();
        const auto highNumber = high.get();

        const auto moved = numberedForLibssh(std::move(high));
        ASSERT_TRUE(moved.has_value()) << moved.error();
        EXPECT_LE(moved->get(), largestLibsshSocket);
        EXPECT_EQ(fcntl(highNumber, F_GETFD), -1) << "The socket above the limit stayed open";
        int type = 0;
        socklen_t length = sizeof(type);
        EXPECT_EQ(getsockopt(moved->get(), SOL_SOCKET, SO_TYPE, &type, &length), 0);
        EXPECT_EQ(type, SOCK_STREAM);
    }
#endif

    TEST_F(ProxyConnectTests, ASessionWorksThroughASocks5ProxyThatSendsTheBannerWithItsReply)
    {
        CREATE_SERVER_AND_JOINER(Sftp);
        auto script = forwardingTo(serverStartResult->port, Proxy::ProxyKind::Socks5);
        script.greetingWithReply = true;
        Proxy::Test::FakeProxy proxy{script};

        auto session = connectSession(
            optionsThrough(serverStartResult->port, proxy, Persistence::ProxyMode::Socks5), accessWith({})
        );
        ASSERT_TRUE(session.has_value()) << session.error();
        expectSftpWorks(**session);

        EXPECT_EQ(proxy.tunnels(), 1);
        const auto targets = proxy.requestedTargets();
        ASSERT_EQ(targets.size(), 1u);
        EXPECT_EQ(targets.front().port, serverStartResult->port);
    }

    TEST_F(ProxyConnectTests, ASessionWorksThroughAnHttpProxy)
    {
        CREATE_SERVER_AND_JOINER(Sftp);
        auto script = forwardingTo(serverStartResult->port, Proxy::ProxyKind::HttpConnect);
        script.greetingWithReply = false;
        Proxy::Test::FakeProxy proxy{script};

        auto session = connectSession(
            optionsThrough(serverStartResult->port, proxy, Persistence::ProxyMode::HttpConnect), accessWith({})
        );
        ASSERT_TRUE(session.has_value()) << session.error();
        expectSftpWorks(**session);
        EXPECT_EQ(proxy.tunnels(), 1);
    }

    TEST_F(ProxyConnectTests, TheProxyOfTheEnvironmentCarriesASessionThatTakesIt)
    {
        CREATE_SERVER_AND_JOINER(Sftp);
        Proxy::Test::FakeProxy proxy{forwardingTo(serverStartResult->port, Proxy::ProxyKind::Socks5)};
        auto options = optionsFromEnvironment(serverStartResult->port);

        auto session =
            connectSession(options, accessWith({{"ALL_PROXY", fmt::format("socks5h://127.0.0.1:{}", proxy.port())}}));
        ASSERT_TRUE(session.has_value()) << session.error();
        expectSftpWorks(**session);
        EXPECT_EQ(proxy.tunnels(), 1);
    }

    TEST_F(ProxyConnectTests, ASessionWithoutProxySettingsIgnoresAllProxy)
    {
        CREATE_SERVER_AND_JOINER(Sftp);
        Proxy::Test::FakeProxy proxy{forwardingTo(serverStartResult->port, Proxy::ProxyKind::Socks5)};
        auto options = getSessionOptions(serverStartResult->port);
        options.sshOptions->bypassConfig = true;

        auto session =
            connectSession(options, accessWith({{"ALL_PROXY", fmt::format("socks5h://127.0.0.1:{}", proxy.port())}}));
        ASSERT_TRUE(session.has_value()) << session.error();
        expectSftpWorks(**session);
        EXPECT_EQ(proxy.connections(), 0);
    }

    TEST_F(ProxyConnectTests, ASessionOnNoProxyIgnoresAllProxy)
    {
        CREATE_SERVER_AND_JOINER(Sftp);
        Proxy::Test::FakeProxy proxy{forwardingTo(serverStartResult->port, Proxy::ProxyKind::Socks5)};

        auto session = connectSession(
            optionsThrough(serverStartResult->port, proxy, Persistence::ProxyMode::None),
            accessWith({{"ALL_PROXY", fmt::format("socks5h://127.0.0.1:{}", proxy.port())}})
        );
        ASSERT_TRUE(session.has_value()) << session.error();
        expectSftpWorks(**session);
        EXPECT_EQ(proxy.connections(), 0);
    }

    TEST_F(ProxyConnectTests, TheProxyPasswordIsAskedBeforeAnythingConnects)
    {
        CREATE_SERVER_AND_JOINER(Sftp);
        auto script = forwardingTo(serverStartResult->port, Proxy::ProxyKind::Socks5);
        script.login = Proxy::Test::FakeLogin{.user = "proxyuser", .password = "proxysecret"};
        Proxy::Test::FakeProxy proxy{script};
        auto options = optionsThrough(serverStartResult->port, proxy, Persistence::ProxyMode::Socks5);
        options.proxyOptions->user = "proxyuser";

        auto session = connectSession(options, accessWith({}, "proxysecret", &proxy));
        ASSERT_TRUE(session.has_value()) << session.error();
        expectSftpWorks(**session);
        EXPECT_EQ(passwordsAsked_, 1);
        EXPECT_EQ(connectionsWhenAsked_, 0);
        EXPECT_EQ(passwordsRefused_, 0);
    }

    TEST_F(ProxyConnectTests, ARefusedProxyPasswordIsReportedAndForgotten)
    {
        CREATE_SERVER_AND_JOINER(Sftp);
        auto script = forwardingTo(serverStartResult->port, Proxy::ProxyKind::HttpConnect);
        script.login = Proxy::Test::FakeLogin{.user = "proxyuser", .password = "proxysecret"};
        Proxy::Test::FakeProxy proxy{script};
        auto options = optionsThrough(serverStartResult->port, proxy, Persistence::ProxyMode::HttpConnect);
        options.proxyOptions->user = "proxyuser";

        const auto session = connectSession(options, accessWith({}, "wrong", &proxy));
        ASSERT_FALSE(session.has_value());
        EXPECT_NE(session.error().find("HTTP proxy 127.0.0.1"), std::string::npos) << session.error();
        EXPECT_EQ(passwordsRefused_, 1);
        EXPECT_EQ(proxy.tunnels(), 0);
    }

    TEST_F(ProxyConnectTests, ADeclinedProxyPasswordConnectsNothing)
    {
        CREATE_SERVER_AND_JOINER(Sftp);
        auto script = forwardingTo(serverStartResult->port, Proxy::ProxyKind::Socks5);
        script.login = Proxy::Test::FakeLogin{.user = "proxyuser", .password = "proxysecret"};
        Proxy::Test::FakeProxy proxy{script};
        auto options = optionsThrough(serverStartResult->port, proxy, Persistence::ProxyMode::Socks5);
        options.proxyOptions->user = "proxyuser";

        const auto session = connectSession(options, accessWith({}, std::nullopt, &proxy));
        ASSERT_FALSE(session.has_value());
        EXPECT_NE(session.error().find("No password was given"), std::string::npos) << session.error();
        EXPECT_EQ(proxy.connections(), 0);
    }

    TEST_F(ProxyConnectTests, AnAccessWithoutPasswordPromptDeclinesThePassword)
    {
        CREATE_SERVER_AND_JOINER(Sftp);
        auto script = forwardingTo(serverStartResult->port, Proxy::ProxyKind::Socks5);
        script.login = Proxy::Test::FakeLogin{.user = "proxyuser", .password = "proxysecret"};
        Proxy::Test::FakeProxy proxy{script};
        auto options = optionsThrough(serverStartResult->port, proxy, Persistence::ProxyMode::Socks5);
        options.proxyOptions->user = "proxyuser";

        const auto session = connectSession(
            options,
            Proxy::ProxyAccess{
                .environment = [](std::string const&)
                {
                    return std::optional<std::string>{};
                }
            }
        );
        ASSERT_FALSE(session.has_value());
        EXPECT_NE(session.error().find("No password was given"), std::string::npos) << session.error();
        EXPECT_EQ(proxy.connections(), 0);
    }

    TEST_F(ProxyConnectTests, APasswordTheRouteHasIsNeitherAskedForNorForgotten)
    {
        CREATE_SERVER_AND_JOINER(Sftp);
        auto script = forwardingTo(serverStartResult->port, Proxy::ProxyKind::Socks5);
        script.login = Proxy::Test::FakeLogin{.user = "proxyuser", .password = "proxysecret"};
        Proxy::Test::FakeProxy proxy{script};
        auto options = optionsFromEnvironment(serverStartResult->port);
        const auto withPassword = [&](std::string const& password)
        {
            return accessWith(
                {{"ALL_PROXY", fmt::format("socks5h://proxyuser:{}@127.0.0.1:{}", password, proxy.port())}},
                "asked",
                &proxy
            );
        };

        const auto refused = connectSession(options, withPassword("wrong"));
        ASSERT_FALSE(refused.has_value());
        EXPECT_NE(refused.error().find("from ALL_PROXY"), std::string::npos) << refused.error();
        auto session = connectSession(options, withPassword("proxysecret"));
        ASSERT_TRUE(session.has_value()) << session.error();
        expectSftpWorks(**session);
        EXPECT_EQ(passwordsAsked_, 0);
        EXPECT_EQ(passwordsRefused_, 0);
    }

    TEST_F(ProxyConnectTests, AProxyRefusalIsReportedNamingTheProxy)
    {
        CREATE_SERVER_AND_JOINER(Sftp);
        auto script = forwardingTo(serverStartResult->port, Proxy::ProxyKind::Socks5);
        script.socksRefusal = 5u;
        script.refusedConnects = 1;
        Proxy::Test::FakeProxy proxy{script};

        const auto session = connectSession(
            optionsThrough(serverStartResult->port, proxy, Persistence::ProxyMode::Socks5), accessWith({})
        );
        ASSERT_FALSE(session.has_value());
        EXPECT_NE(
            session.error().find(
                fmt::format(
                    "Failed to connect through the SOCKS5 proxy (names looked up by the proxy) "
                    "127.0.0.1:{}",
                    proxy.port()
                )
            ),
            std::string::npos
        ) << session.error();
    }

    TEST_F(ProxyConnectTests, AProxyNobodyListensOnIsReportedNamingIt)
    {
        CREATE_SERVER_AND_JOINER(Sftp);
        auto options = getSessionOptions(serverStartResult->port);
        options.sshOptions->bypassConfig = true;
        Persistence::ProxyOptions proxyOptions{};
        proxyOptions.mode = Persistence::ProxyMode::HttpConnect;
        proxyOptions.host = "127.0.0.1";
        // Nothing listens on port 1.
        proxyOptions.port = 1;
        options.proxyOptions = proxyOptions;

        const auto session = connectSession(options, accessWith({}));
        ASSERT_FALSE(session.has_value());
        EXPECT_NE(
            session.error().find(
                "Failed to connect through the HTTP proxy 127.0.0.1:1 from settings: Could not connect"
            ),
            std::string::npos
        ) << session.error();
    }

    TEST_F(ProxyConnectTests, AStallingProxyFailsTheConnectAfterTheConnectTimeout)
    {
        CREATE_SERVER_AND_JOINER(Sftp);
        auto script = forwardingTo(serverStartResult->port, Proxy::ProxyKind::HttpConnect);
        script.stall = true;
        Proxy::Test::FakeProxy proxy{script};
        auto options = optionsThrough(serverStartResult->port, proxy, Persistence::ProxyMode::HttpConnect);
        options.sshOptions->connectTimeoutSeconds = 1;

        const auto start = std::chrono::steady_clock::now();
        const auto session = connectSession(options, accessWith({}));
        ASSERT_FALSE(session.has_value());
        EXPECT_GE(std::chrono::steady_clock::now() - start, 1s);
        EXPECT_NE(session.error().find("HTTP proxy 127.0.0.1"), std::string::npos) << session.error();
    }

    TEST_F(ProxyConnectTests, EverySessionGetsATunnelOfItsOwn)
    {
        CREATE_SERVER_AND_JOINER(Sftp);
        Proxy::Test::FakeProxy proxy{forwardingTo(serverStartResult->port, Proxy::ProxyKind::Socks5)};
        const auto options = optionsThrough(serverStartResult->port, proxy, Persistence::ProxyMode::Socks5);

        // At once: the mock server takes no second client after the first one left.
        auto first = connectSession(options, accessWith({}));
        ASSERT_TRUE(first.has_value()) << first.error();
        auto second = connectSession(options, accessWith({}));
        ASSERT_TRUE(second.has_value()) << second.error();
        expectSftpWorks(**first);
        expectSftpWorks(**second);
        EXPECT_EQ(proxy.tunnels(), 2);
    }

    TEST_F(ProxyConnectTests, ASocketLibsshNeverTookIsClosed)
    {
        CREATE_SERVER_AND_JOINER(Sftp);
        Proxy::Test::FakeProxy proxy{forwardingTo(serverStartResult->port, Proxy::ProxyKind::Socks5)};
        auto options = optionsThrough(serverStartResult->port, proxy, Persistence::ProxyMode::Socks5);
        // libssh cannot expand the path, so its connect fails before it takes the socket.
        options.sshOptions->knownHostsFile = isolateDirectory_.path() / "known%zhosts";

        const auto session = connectSession(options, accessWith({}));
        ASSERT_FALSE(session.has_value());
        EXPECT_EQ(proxy.tunnels(), 1);
        EXPECT_TRUE(proxy.waitUntilNoTunnelIsOpen(5s));
    }

#ifndef _WIN32
    TEST_F(ProxyConnectTests, TheProxiedSocketFollowsTheNoDelayOption)
    {
        CREATE_SERVER_AND_JOINER(Sftp);
        Proxy::Test::FakeProxy proxy{forwardingTo(serverStartResult->port, Proxy::ProxyKind::Socks5)};

        for (const auto noDelay : {std::optional<bool>{}, std::optional<bool>{false}})
        {
            auto options = optionsThrough(serverStartResult->port, proxy, Persistence::ProxyMode::Socks5);
            options.sshOptions->noDelay = noDelay;
            auto session = connectSession(options, accessWith({}));
            ASSERT_TRUE(session.has_value()) << session.error();

            int value = -1;
            socklen_t length = sizeof(value);
            const auto socket = ssh_get_fd(static_cast<ssh::Session&>(**session).getCSession());
            ASSERT_EQ(getsockopt(socket, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<char*>(&value), &length), 0);
            EXPECT_EQ(value != 0, noDelay.value_or(true));
        }
    }

    TEST_F(ProxyConnectTests, ASocketLibsshClosedOnAFailedWriteIsNotClosedAgain)
    {
        CREATE_SERVER_AND_JOINER(Sftp);
        Proxy::Test::FakeProxy proxy{forwardingTo(serverStartResult->port, Proxy::ProxyKind::Socks5)};
        auto session = connectSession(
            optionsThrough(serverStartResult->port, proxy, Persistence::ProxyMode::Socks5), accessWith({})
        );
        ASSERT_TRUE(session.has_value()) << session.error();
        auto* const libsshSession = static_cast<ssh::Session&>(**session).getCSession();

        const auto socket = ssh_get_fd(libsshSession);

        // Not started, so the write below is the first to meet the reset, and libssh closes the socket on it.
        proxy.cutTunnels();
        std::ignore = ssh_send_ignore(libsshSession, "after the cut");
        ASSERT_EQ(ssh_get_fd(libsshSession), SSH_INVALID_SOCKET) << "libssh kept the socket after the failed write";
        // A file gets the lowest free number, the socket's once the free ones below it are taken.
        const auto path = Paths::nativeToUtf8(isolateDirectory_.path() / "opened-after-the-cut");
        std::vector<int> files{};
        for (int attempt = 0; attempt < 1024 && (files.empty() || files.back() < socket); ++attempt)
            files.push_back(::open(path.c_str(), O_CREAT | O_RDWR, 0600));
        const auto closeFiles = Nui::ScopeExit{[&files]() noexcept
            {
                for (const auto file : files)
                    ::close(file);
            }};
        ASSERT_EQ(files.back(), socket);
        session->reset();

        EXPECT_NE(fcntl(socket, F_GETFD), -1) << "The session closed a file that got the number of its socket";
    }

    TEST_F(ProxyConnectTests, ASocketLibsshClosedDuringTheConnectIsNotClosedAgain)
    {
        CREATE_SERVER_AND_JOINER(Sftp);
        auto script = forwardingTo(serverStartResult->port, Proxy::ProxyKind::Socks5);
        script.greetingWithReply = false;
        Proxy::Test::FakeProxy proxy{script};
        Proxy::ProxyRoute route{};
        route.host = "127.0.0.1";
        route.port = proxy.port();
        route.source = "settings";
        auto tunnel = Proxy::connectThroughBlocking(
            route, Proxy::Target{.host = "127.0.0.1", .port = serverStartResult->port}, 5s
        );
        ASSERT_TRUE(tunnel.has_value()) << tunnel.error().message;
        const auto socket = tunnel->socket;

        // The steps of makeSession(), with the tunnel reset before libssh's connect sees it.
        auto session = std::make_unique<Session>([]() {});
        auto* const libsshSession = static_cast<ssh::Session&>(*session).getCSession();
        ASSERT_EQ(ssh_options_set(libsshSession, SSH_OPTIONS_HOST, "127.0.0.1"), SSH_OK);
        int processConfig = 0;
        ASSERT_EQ(ssh_options_set(libsshSession, SSH_OPTIONS_PROCESS_CONFIG, &processConfig), SSH_OK);
        ASSERT_EQ(session->useProxiedSocket(OwnedSocket{socket}), SSH_OK);
        proxy.cutTunnels();
        ASSERT_NE(ssh_connect(libsshSession), SSH_OK);
        ASSERT_EQ(ssh_get_fd(libsshSession), SSH_INVALID_SOCKET) << "libssh kept the socket of the reset tunnel";

        // A file gets the lowest free number, the socket's once the free ones below it are taken.
        const auto path = Paths::nativeToUtf8(isolateDirectory_.path() / "opened-after-the-reset");
        std::vector<int> files{};
        for (int attempt = 0; attempt < 1024 && (files.empty() || files.back() < socket); ++attempt)
            files.push_back(::open(path.c_str(), O_CREAT | O_RDWR, 0600));
        const auto closeFiles = Nui::ScopeExit{[&files]() noexcept
            {
                for (const auto file : files)
                    ::close(file);
            }};
        ASSERT_EQ(files.back(), socket);
        session->settleProxiedSocket();
        session.reset();

        EXPECT_NE(fcntl(socket, F_GETFD), -1) << "The session closed a file that got the number of its socket";
    }

    TEST_F(ProxyConnectTests, AProxyCommandBypassesTheProxyOfTheEnvironment)
    {
        CREATE_SERVER_AND_JOINER(Sftp);
        Proxy::Test::FakeProxy proxy{forwardingTo(serverStartResult->port, Proxy::ProxyKind::Socks5)};
        auto options = optionsFromEnvironment(serverStartResult->port);
        options.sshOptions->proxyCommand =
            fmt::format("bash -c 'exec 3<>/dev/tcp/127.0.0.1/{}; cat <&3 & exec cat >&3'", serverStartResult->port);

        auto session =
            connectSession(options, accessWith({{"ALL_PROXY", fmt::format("socks5h://127.0.0.1:{}", proxy.port())}}));
        ASSERT_TRUE(session.has_value()) << session.error();
        expectSftpWorks(**session);
        EXPECT_EQ(proxy.connections(), 0);
    }

    TEST_F(ProxyConnectTests, AProxyJumpBypassesTheProxyOfTheEnvironment)
    {
        CREATE_SERVER_AND_JOINER(Sftp);
        Proxy::Test::FakeProxy proxy{forwardingTo(serverStartResult->port, Proxy::ProxyKind::Socks5)};
        auto options = optionsFromEnvironment(serverStartResult->port);
        // Nothing listens on port 1, the jump fails on its own.
        options.sshOptions->proxyJump = "127.0.0.1:1";

        const auto session =
            connectSession(options, accessWith({{"ALL_PROXY", fmt::format("socks5h://127.0.0.1:{}", proxy.port())}}));
        ASSERT_FALSE(session.has_value());
        EXPECT_EQ(session.error().find(proxyWithJumpRefusal), std::string::npos) << session.error();
        EXPECT_EQ(proxy.connections(), 0);
    }

    TEST_F(ProxyConnectTests, AProxyCommandIsRefusedWithASocks5ProxyOfTheSettings)
    {
        CREATE_SERVER_AND_JOINER(Sftp);
        Proxy::Test::FakeProxy proxy{forwardingTo(serverStartResult->port, Proxy::ProxyKind::Socks5)};
        auto options = optionsThrough(serverStartResult->port, proxy, Persistence::ProxyMode::Socks5);
        options.sshOptions->proxyCommand = "exec false";

        const auto session = connectSession(options, accessWith({}));
        ASSERT_FALSE(session.has_value());
        EXPECT_TRUE(session.error().starts_with(fmt::format("Failed to connect: {}", proxyWithJumpRefusal)))
            << session.error();
        EXPECT_EQ(proxy.connections(), 0);
    }

    TEST_F(ProxyConnectTests, AProxyJumpIsRefusedWithAnHttpProxyOfTheSettings)
    {
        CREATE_SERVER_AND_JOINER(Sftp);
        Proxy::Test::FakeProxy proxy{forwardingTo(serverStartResult->port, Proxy::ProxyKind::HttpConnect)};
        auto options = optionsThrough(serverStartResult->port, proxy, Persistence::ProxyMode::HttpConnect);
        options.sshOptions->proxyJump = "jumper@127.0.0.1:1";

        const auto session = connectSession(options, accessWith({}));
        ASSERT_FALSE(session.has_value());
        EXPECT_NE(session.error().find(proxyWithJumpRefusal), std::string::npos) << session.error();
        EXPECT_EQ(proxy.connections(), 0);
    }
#endif

#ifdef __linux__
    TEST_F(ProxyConnectTests, ClosedSessionsLeaveNoDescriptorOpen)
    {
        CREATE_SERVER_AND_JOINER(Sftp);
        Proxy::Test::FakeProxy proxy{forwardingTo(serverStartResult->port, Proxy::ProxyKind::Socks5)};
        const auto options = optionsThrough(serverStartResult->port, proxy, Persistence::ProxyMode::Socks5);
        const auto openDescriptors = []()
        {
            return std::distance(
                std::filesystem::directory_iterator{"/proc/self/fd"}, std::filesystem::directory_iterator{}
            );
        };

        const auto before = openDescriptors();
        {
            // At once: the mock server takes no second client after the first one left.
            std::vector<std::unique_ptr<Session>> sessions{};
            for (int count = 0; count < 5; ++count)
            {
                auto session = connectSession(options, accessWith({}));
                ASSERT_TRUE(session.has_value()) << session.error();
                expectSftpWorks(**session);
                sessions.push_back(*std::move(session));
            }
        }
        ASSERT_TRUE(proxy.waitUntilNoTunnelIsOpen(5s));
        EXPECT_EQ(openDescriptors(), before);
    }
#endif
}
