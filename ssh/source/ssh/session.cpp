#include <ssh/session.hpp>
#include <ssh/host_key.hpp>
#include <ssh/sequential.hpp>
#include <ssh/sftp_error_conversion.hpp>
#include <ssh/sftp_session.hpp>
#include <paths/native.hpp>
#include <ssh/ssh_key.hpp>
#include <ssh/key_file.hpp>

#include <fmt/format.h>
#include <libssh/sftp.h>
#include <gimo.hpp>
#include <gimo_ext/std-expected.hpp>

#include <algorithm>
#include <chrono>

namespace SecureShell
{
    namespace
    {
        /**
         * @brief Describes why reading a key file failed, libssh only returns SSH_EOF or SSH_ERROR for it.
         * @param importResult Return value of importPublicKeyFile or importPrivateKeyFile.
         * @param keyKind "public" or "private".
         * @param keyFile The key file that was read.
         */
        std::string
        describeKeyImportFailure(int importResult, std::string_view keyKind, std::filesystem::path const& keyFile)
        {
            if (importResult == SSH_EOF)
                return fmt::format("Cannot open the {} key file '{}'", keyKind, Paths::nativeToUtf8(keyFile));
            if (keyKind == "private")
                return fmt::format(
                    "Cannot load the private key file '{}', it is not a valid key or the passphrase is wrong",
                    Paths::nativeToUtf8(keyFile)
                );
            return fmt::format("The public key file '{}' is not a valid key", Paths::nativeToUtf8(keyFile));
        }

        void removeFromContainer(auto& container, auto* ptr, bool isBackElement)
        {
            if (isBackElement && container.back().get() == ptr)
            {
                container.pop_back();
            }
            else
            {
                auto it = std::find_if(
                    container.begin(),
                    container.end(),
                    [ptr](const auto& c)
                    {
                        return c.get() == ptr;
                    }
                );
                if (it != container.end())
                    container.erase(it);
            }
        }
    }

    Session::Session(std::function<void()> onConnectionLoss)
        : onConnectionLoss_(std::move(onConnectionLoss))
        , processingThread_{}
        , rateLimiterListener_{rateLimiter_->onChange(
              [this]()
              {
                  processingThread_.wake();
              }
          )}
        , session_{}
        , channels_{}
    {}

    void Session::prepareCutOff()
    {
        if (auto cutter = RemoteIo::SocketCutter::duplicate(ssh_get_fd(session_.getCSession())); cutter)
            socketCutter_ = std::move(cutter).value();
        else
            Log::error("The connection cannot be cut off, closing it may wait for the server: {}", cutter.error());
    }

    int Session::useProxiedSocket(OwnedSocket socket)
    {
        auto handle = socket.get();
        const auto result = ssh_options_set(session_.getCSession(), SSH_OPTIONS_FD, &handle);
        if (result == SSH_OK)
            proxiedSocket_ = std::move(socket);
        return result;
    }

    void Session::settleProxiedSocket()
    {
        if (!proxiedSocket_.valid())
            return;
        auto* const session = session_.getCSession();
        if (ssh_get_fd(session) == proxiedSocket_.get())
            return;
        // Every failure after libssh took the socket marks the session as failed, one before leaves it untouched.
        if ((ssh_get_status(session) & SSH_CLOSED_ERROR) != 0)
            proxiedSocket_.release();
        else
            proxiedSocket_.close();
    }

    void Session::start()
    {
        // Without its thread the session runs nothing more, which the owner learns as a lost connection.
        processingThread_.onFailure(
            [this](std::string const&)
            {
                reportConnectionLoss();
            }
        );
        processingThread_.start(std::chrono::milliseconds{1});
        // Asked on the processing thread before every wait, libssh closes the socket on a fatal error.
        const auto watching = processingThread_.watchSocket(
            [this]()
            {
                auto* const session = session_.getCSession();
                return RemoteIo::SocketWait::Watched{
                    .socket = ssh_get_fd(session),
                    .writable = (ssh_get_poll_flags(session) & SSH_WRITE_PENDING) != 0,
                };
            }
        );
        if (!watching)
            Log::error("Channels are polled, waiting on the connection is not possible: {}", watching.error());
        createHiddenChannel();
    }

    void Session::createHiddenChannel()
    {
        auto fut = createPtyChannel({
            .environment = std::nullopt,
            .localeEnv = std::nullopt,
            .terminalType = "xterm-256color",
            .termios = {},
            .columns = 80,
            .rows = 24,
            .requestShell = true,
            .isHiddenChannel = true,
        });

        if (fut.wait_for(std::chrono::seconds{10}) != std::future_status::ready)
        {
            Log::error("Failed to create control/monitoring channel: timeout");
            return;
        }
        const auto result = fut.get();
        if (!result.has_value())
        {
            Log::error("Failed to create control/monitoring channel: {}", session_.getError());
            return;
        }

        const auto reading = hiddenChannel_->startReading(
            [](auto const&)
            {
                // not yet needed
            },
            [](auto const&)
            {
                // not yet needed
            },
            [this]()
            {
                reportConnectionLoss();
            }
        );
        if (!reading)
            Log::error("Failed to read the control/monitoring channel: {}", reading.error());
    }

    int Session::setCallTimeout(std::chrono::microseconds timeout)
    {
        long seconds = std::chrono::duration_cast<std::chrono::seconds>(timeout).count();
        long microseconds = (timeout - std::chrono::seconds{seconds}).count();
        if (const auto result = ssh_options_set(session_.getCSession(), SSH_OPTIONS_TIMEOUT, &seconds);
            result != SSH_OK)
            return result;
        if (const auto result = ssh_options_set(session_.getCSession(), SSH_OPTIONS_TIMEOUT_USEC, &microseconds);
            result != SSH_OK)
            return result;
        callTimeout_ = timeout;
        return SSH_OK;
    }

    void Session::cutOff() noexcept
    {
        // The loss and the channel exits that follow are the owner's doing.
        connectionLossReported_ = true;
        cutOff_ = true;
        socketCutter_.cut();
    }

    void Session::reportConnectionLoss()
    {
        if (!connectionLossReported_.exchange(true) && onConnectionLoss_)
            onConnectionLoss_();
    }

    void Session::shutdown()
    {
        connectionLossReported_ = true;
        removeAllChannels();
        removeAllSftpSessions();
        processingThread_.stop();
        // Read before ssh_disconnect(), which forgets a handed-in socket whoever closed it.
        const bool libsshHoldsProxiedSocket =
            proxiedSocket_.valid() && ssh_get_fd(session_.getCSession()) == proxiedSocket_.get();
        session_.disconnect();
        if (!libsshHoldsProxiedSocket)
            proxiedSocket_.release();
        proxiedSocket_.close();
    }

    Session::~Session()
    {
        shutdown();
    }

    void Session::removeAllChannels()
    {
        if (hiddenChannel_)
            hiddenChannel_->close(false);
        while (!channels_.empty())
        {
            channels_.back()->close(true);
        }
    }

    void Session::removeAllSftpSessions()
    {
        while (!sftpSessions_.empty())
        {
            sftpSessions_.back()->close(false);
        }
    }

    std::string Session::getErrorMessage()
    {
        return fmt::format("SSH Error (code {}): {}", session_.getErrorCode(), session_.getError());
    }

    void Session::channelRemoveItself(Channel* channel, bool isBackElement)
    {
        if (channel == hiddenChannel_.get())
        {
            hiddenChannel_.reset();
            return;
        }
        removeFromContainer(channels_, channel, isBackElement);
    }
    void Session::sftpSessionRemoveItself(SftpSession* sftpSession, bool isBackElement)
    {
        removeFromContainer(sftpSessions_, sftpSession, isBackElement);
    }

    std::future<std::expected<std::weak_ptr<Channel>, int>> Session::createPtyChannel(PtyCreationOptions options)
    {
        using Created = std::expected<std::weak_ptr<Channel>, int>;
        return processingThread_.pushPromiseTask(
            [this, options = std::move(options)]() mutable -> Created
            {
                auto ptyChannel = std::make_unique<ssh::Channel>(session_);
                auto& channel = *ptyChannel;
                auto result = Detail::sequential(
                    [&channel]()
                    {
                        if (!channel.isOpen())
                            return channel.openSession();
                        return 0;
                    },
                    [&channel, &environment = options.environment, &localeEnv = options.localeEnv]()
                    {
                        if (environment.has_value())
                        {
                            for (auto const& [key, value] : *environment)
                            {
                                if (channel.requestEnv(key.c_str(), value.c_str()) != 0)
                                    return -1;
                            }
                        }
                        if (localeEnv.has_value())
                        {
                            if (!environment || environment->find("LANG") == environment->end())
                                std::ignore = channel.requestEnv("LANG", localeEnv->c_str());
                            if (!environment || environment->find("LC_ALL") == environment->end())
                                std::ignore = channel.requestEnv("LC_ALL", localeEnv->c_str());
                        }
                        return 0;
                    },
                    [&channel, &options]()
                    {
                        const auto requestModes = options.termios.toSshPtyMode();
                        return channel.requestPty(
                            options.terminalType.c_str(),
                            options.columns,
                            options.rows,
                            requestModes.data(),
                            requestModes.size()
                        );
                    },
                    [&channel, &options]()
                    {
                        if (!options.requestShell)
                            return 0;
                        return channel.requestShell();
                    }
                );

                if (result.result != SSH_OK)
                {
                    return std::unexpected(session_.getErrorCode());
                }

                auto sharedChannel =
                    std::make_shared<Channel>(this, processingThread_.createStrand(), std::move(ptyChannel));
                if (options.isHiddenChannel)
                    hiddenChannel_ = sharedChannel;
                else
                    channels_.push_back(sharedChannel);
                return sharedChannel;
            },
            []() -> Created
            {
                return std::unexpected(SSH_ERROR);
            }
        );
    }

    std::expected<std::weak_ptr<SftpSession>, RemoteIo::RemoteError> Session::createSftpSessionInThread()
    {
        SftpSession::NativeSession sftp{sftp_new(session_.getCSession()), &sftp_free};
        if (!sftp)
        {
            return std::unexpected(toRemoteError(
                SftpError{
                    .message = session_.getError(),
                    .sshError = session_.getErrorCode(),
                    .sftpError = 0,
                }
            ));
        }

        auto result = sftp_init(sftp.get());
        if (result != SSH_OK)
        {
            return std::unexpected(toRemoteError(
                SftpError{
                    .message = session_.getError(),
                    .sshError = session_.getErrorCode(),
                    .sftpError = sftp_get_error(sftp.get()),
                }
            ));
        }

        // Kept before the caller hears of it, who may shut the session down and walk the list right away.
        auto sftpSession = std::make_shared<SftpSession>(this, processingThread_.createStrand(), std::move(sftp));
        sftpSessions_.push_back(sftpSession);
        return sftpSession;
    }

    std::future<std::expected<std::weak_ptr<SftpSession>, RemoteIo::RemoteError>> Session::createSftpSession()
    {
        return processingThread_.pushPromiseTask(
            [this]()
            {
                return createSftpSessionInThread();
            }
        );
    }

    std::shared_ptr<RemoteIo::TransferRateLimiter> Session::rateLimiter() const
    {
        return rateLimiter_;
    }

    std::future<std::expected<std::weak_ptr<RemoteIo::IRemoteFileSystem>, RemoteIo::RemoteError>>
    Session::createFileSystem()
    {
        return processingThread_.pushPromiseTask(
            [this]()
            {
                return createSftpSessionInThread() >>=
                    gimo::and_map(
                        [](std::weak_ptr<SftpSession> const& sftpSession) -> std::weak_ptr<RemoteIo::IRemoteFileSystem>
                        {
                            return sftpSession;
                        }
                    );
            }
        );
    }

    std::chrono::microseconds callTimeoutOf(Persistence::SshOptions const& options)
    {
        constexpr auto withoutTimeout = std::chrono::seconds{30};
        return configuredTimeoutOf(options).value_or(withoutTimeout);
    }

    namespace
    {
        /**
         * @brief The known hosts file the options name: the set one, else known_hosts of a set SSH directory.
         *        libssh takes its default from the home directory of the user, whatever its SSH directory is.
         *
         * @return Nothing leaves it to libssh.
         */
        std::optional<std::string> knownHostsFileOf(Persistence::SshOptions const& sshOptions)
        {
            if (sshOptions.knownHostsFile)
                return Paths::nativeToUtf8(*sshOptions.knownHostsFile);
            if (sshOptions.sshDirectory)
                return Paths::nativeToUtf8(*sshOptions.sshDirectory / "known_hosts");
            return std::nullopt;
        }
    }

    std::expected<std::unique_ptr<Session>, std::string> makeSession(
        Persistence::SshSessionOptions const& sessionOptions,
        AskPassCallback askPass,
        void* askPassUserDataKeyPhrase,
        void* askPassUserDataPassword,
        std::vector<PasswordCacheEntry>* pwCache,
        HostKeySource const& askAboutHostKey,
        std::function<void()> onConnectionLoss,
        Proxy::ProxyAccess const& proxyAccess
    )
    {
        auto session = std::make_unique<Session>(std::move(onConnectionLoss));

        const auto sshOptions = sessionOptions.sshOptions.value();
        const auto loginUser = sessionOptions.loginUser();
        const auto knownHostsFile = knownHostsFileOf(sshOptions);

#ifndef _WIN32
        // TODO: Implement this for Windows (its complicated, because there is no one single agent)
        const bool tryAgent =
            sshOptions.tryAgentForAuthentication ? sshOptions.tryAgentForAuthentication.value() : false;
#endif

        if (const auto warning =
                unavailableJumpWarning(sessionOptions.host, sshOptions, Paths::compiledLocalPlatform()))
            Log::warn("{}", *warning);

        std::optional<std::string> lastAttemptedAppliedOption = "";
        // Only verifyHostKey() sets it: a sequence that ends before it leaves the key unchecked, not passed.
        bool hostKeyPassed = false;
        std::optional<std::string> hostKeyRefusal{};
        std::optional<JumpHostVerification> jumpHostVerification{};
        std::optional<std::string> proxyFailure{};
        bool connectFailed = false;

        auto result = Detail::sequential(
            [&]
            {
                lastAttemptedAppliedOption = "Log Verbosity";
                if (sshOptions.logVerbosity)
                {
                    return static_cast<ssh::Session&>(*session).setOption(
                        SSH_OPTIONS_LOG_VERBOSITY, static_cast<int>(sshOptions.logVerbosity.value())
                    );
                }
                return 0;
            },
            [&]
            {
                lastAttemptedAppliedOption = "Port";
                int port = 22;
                if (sessionOptions.port)
                    port = sessionOptions.port.value();
                return static_cast<ssh::Session&>(*session).setOption(SSH_OPTIONS_PORT, port);
            },
            [&]
            {
                lastAttemptedAppliedOption = "Host";
                return static_cast<ssh::Session&>(*session).setOption(SSH_OPTIONS_HOST, sessionOptions.host.c_str());
            },
            [&]
            {
                if (loginUser.name.has_value())
                {
                    lastAttemptedAppliedOption = "User";
                    return static_cast<ssh::Session&>(*session).setOption(
                        SSH_OPTIONS_USER, loginUser.name.value().c_str()
                    );
                }
                return 0;
            },
            [&]
            {
                if (sshOptions.sshDirectory.has_value())
                {
                    lastAttemptedAppliedOption = "SSH Directory";
                    return static_cast<ssh::Session&>(*session).setOption(
                        SSH_OPTIONS_SSH_DIR, Paths::nativeToUtf8(sshOptions.sshDirectory.value()).c_str()
                    );
                }
                return 0;
            },
            [&]
            {
                if (sshOptions.identities.has_value())
                {
                    lastAttemptedAppliedOption = "Identities";
                    for (const auto& identity : sshOptions.identities.value())
                    {
                        auto res =
                            static_cast<ssh::Session&>(*session).setOption(SSH_OPTIONS_ADD_IDENTITY, identity.c_str());
                        if (res != 0)
                            return res;
                    }
                }
                return 0;
            },
            [&]
            {
                if (knownHostsFile)
                {
                    lastAttemptedAppliedOption = "Known Hosts File";
                    return static_cast<ssh::Session&>(*session).setOption(
                        SSH_OPTIONS_KNOWNHOSTS, knownHostsFile->c_str()
                    );
                }
                return 0;
            },
            [&]
            {
                if (sshOptions.connectTimeoutSeconds.has_value())
                {
                    lastAttemptedAppliedOption = "Connect Timeout Seconds";
                    long timeout = sshOptions.connectTimeoutSeconds.value();
                    return static_cast<ssh::Session&>(*session).setOption(SSH_OPTIONS_TIMEOUT, &timeout);
                }
                return 0;
            },
            [&]
            {
                if (sshOptions.connectTimeoutUSeconds.has_value())
                {
                    lastAttemptedAppliedOption = "Connect Timeout Microseconds";
                    long timeout = sshOptions.connectTimeoutUSeconds.value();
                    return static_cast<ssh::Session&>(*session).setOption(SSH_OPTIONS_TIMEOUT_USEC, &timeout);
                }
                return 0;
            },
            [&]
            {
                if (sshOptions.keyExchangeAlgorithms.has_value())
                {
                    lastAttemptedAppliedOption = "Key Exchange Algorithms";
                    return static_cast<ssh::Session&>(*session).setOption(
                        SSH_OPTIONS_KEY_EXCHANGE, sshOptions.keyExchangeAlgorithms.value().c_str()
                    );
                }
                return 0;
            },
            [&]
            {
                if (sshOptions.compressionClientToServer.has_value())
                {
                    lastAttemptedAppliedOption = "Compression Client to Server";
                    return static_cast<ssh::Session&>(*session).setOption(
                        SSH_OPTIONS_COMPRESSION_C_S, sshOptions.compressionClientToServer.value() ? "yes" : "no"
                    );
                }
                return 0;
            },
            [&]
            {
                if (sshOptions.compressionServerToClient.has_value())
                {
                    lastAttemptedAppliedOption = "Compression Server to Client";
                    return static_cast<ssh::Session&>(*session).setOption(
                        SSH_OPTIONS_COMPRESSION_S_C, sshOptions.compressionServerToClient.value() ? "yes" : "no"
                    );
                }
                return 0;
            },
            [&]
            {
                if (sshOptions.compressionLevel.has_value())
                {
                    lastAttemptedAppliedOption = "Compression Level";
                    return static_cast<ssh::Session&>(*session).setOption(
                        SSH_OPTIONS_COMPRESSION_LEVEL, sshOptions.compressionLevel.value()
                    );
                }
                return 0;
            },
            [&]
            {
                if (sshOptions.proxyCommand)
                {
                    lastAttemptedAppliedOption = "Proxy Command";
                    return static_cast<ssh::Session&>(*session).setOption(
                        SSH_OPTIONS_PROXYCOMMAND, sshOptions.proxyCommand.value().c_str()
                    );
                }
                return 0;
            },
            [&]
            {
                if (sshOptions.proxyJump)
                {
                    lastAttemptedAppliedOption = "Proxy Jump";
                    return static_cast<ssh::Session&>(*session).setOption(
                        SSH_OPTIONS_PROXYJUMP, sshOptions.proxyJump.value().c_str()
                    );
                }
                return 0;
            },
            [&]
            {
                if (sshOptions.gssapiServerIdentity)
                {
                    lastAttemptedAppliedOption = "GSSAPI Server Identity";
                    return static_cast<ssh::Session&>(*session).setOption(
                        SSH_OPTIONS_GSSAPI_SERVER_IDENTITY, sshOptions.gssapiServerIdentity.value().c_str()
                    );
                }
                return 0;
            },
            [&]
            {
                if (sshOptions.gssapiDelegateCredentials)
                {
                    lastAttemptedAppliedOption = "GSSAPI Delegate Credentials";
                    return static_cast<ssh::Session&>(*session).setOption(
                        SSH_OPTIONS_GSSAPI_DELEGATE_CREDENTIALS, sshOptions.gssapiDelegateCredentials.value() ? 1 : 0
                    );
                }
                return 0;
            },
            [&]
            {
                if (sshOptions.gssapiClientIdentity)
                {
                    lastAttemptedAppliedOption = "GSSAPI Client Identity";
                    return static_cast<ssh::Session&>(*session).setOption(
                        SSH_OPTIONS_GSSAPI_CLIENT_IDENTITY, sshOptions.gssapiClientIdentity.value().c_str()
                    );
                }
                return 0;
            },
            [&]
            {
                // On unless turned off: with Nagle a small request after another one waits for the delayed
                // ACK of the first, 40 ms at a time, which made 64 downloads of 1 MiB take 1.3 s instead of 0.18 s.
                lastAttemptedAppliedOption = "No Delay";
                int noDelay = sshOptions.noDelay.value_or(true) ? 1 : 0;
                return static_cast<ssh::Session&>(*session).setOption(SSH_OPTIONS_NODELAY, &noDelay);
            },
            [&]
            {
                // I dont quite understand this option. "use pubkey auth in auto pubkey auth"???
                // Also the KBDINT auth and GSSAPI auth options for ssh_userauth_publickey_auto arent implemented.
                if (sessionOptions.sshOptions->usePublicKeyAutoAuth && *sessionOptions.sshOptions->usePublicKeyAutoAuth)
                {
                    lastAttemptedAppliedOption = "Use Public Key Auto Auth";
                    int pubkeyAuth = 1;
                    return static_cast<ssh::Session&>(*session).setOption(SSH_OPTIONS_PUBKEY_AUTH, &pubkeyAuth);
                }
                return 0;
            },
            [&]
            {
                if (sshOptions.bypassConfig)
                {
                    lastAttemptedAppliedOption = "Bypass Config";
                    int processConfig = sshOptions.bypassConfig.value() ? 0 : 1;
                    return static_cast<ssh::Session&>(*session).setOption(SSH_OPTIONS_PROCESS_CONFIG, &processConfig);
                }
                return 0;
            },
            [&]
            {
                if (sshOptions.identityAgent)
                {
                    lastAttemptedAppliedOption = "Identity Agent";
                    return static_cast<ssh::Session&>(*session).setOption(
                        SSH_OPTIONS_IDENTITY_AGENT, Paths::nativeToUtf8(sshOptions.identityAgent.value()).c_str()
                    );
                }
                return 0;
            },
            [&]
            {
                lastAttemptedAppliedOption = "Proxy Jump Host Keys";
                jumpHostVerification = JumpHostVerification::begin(
                    static_cast<ssh::Session&>(*session).getCSession(), knownHostsFile.value_or(std::string{})
                );
                return jumpHostVerification ? SSH_OK : SSH_ERROR;
            },
            [&]
            {
                lastAttemptedAppliedOption = "Proxy";
                auto proxied = connectThroughProxy(
                    static_cast<ssh::Session&>(*session).getCSession(), sessionOptions, proxyAccess
                );
                if (!proxied)
                {
                    proxyFailure = std::move(proxied).error();
                    return SSH_ERROR;
                }
                if (!*proxied)
                    return SSH_OK;
                // The proxy took part of the connect timeout, after the connect setCallTimeout() comes again.
                if (const auto result = session->setCallTimeout((*proxied)->timeLeft); result != SSH_OK)
                    return result;
                return session->useProxiedSocket(std::move((*proxied)->socket));
            },
            [&]
            {
                // clear last attempted option, option setting succeeded, so remove it for the error message
                lastAttemptedAppliedOption = std::nullopt;
                const auto connected = static_cast<ssh::Session&>(*session).connect();
                session->settleProxiedSocket();
                connectFailed = connected != SSH_OK;
                return connected;
            },
            [&]
            {
                // libssh does not check the key on its own, and its StrictHostKeyChecking is not set from the
                // options: verifyHostKey() turns it on for its lookup.
                const auto verified = verifyHostKey(
                    static_cast<ssh::Session&>(*session).getCSession(),
                    sshOptions.strictHostKeyCheck.value_or(false),
                    askAboutHostKey
                );
                hostKeyPassed = verified.has_value();
                if (!verified)
                    hostKeyRefusal = verified.error();
                return hostKeyPassed ? SSH_OK : SSH_ERROR;
            },
            [&]
            {
                // After the connect, which keeps the 10 s libssh gives it without a timeout.
                return session->setCallTimeout(callTimeoutOf(sshOptions));
            },
#ifdef _WIN32
            []()
#else
            [tryAgent, &session]()
#endif
            {
#ifdef _WIN32
                return static_cast<int>(SSH_AUTH_AGAIN);
#else
                if (!tryAgent)
                    return static_cast<int>(SSH_AUTH_AGAIN);

                const auto result = ssh_userauth_agent(static_cast<ssh::Session&>(*session).getCSession(), nullptr);
                switch (result)
                {
                    case SSH_AUTH_SUCCESS:
                        return static_cast<int>(SSH_AUTH_SUCCESS);
                    // The other methods are tried next, so only the final outcome is an error.
                    case SSH_AUTH_DENIED:
                        Log::debug("Agent authentication denied");
                        return static_cast<int>(SSH_AUTH_DENIED);
                    case SSH_AUTH_ERROR:
                        Log::warn("Agent authentication error");
                        return static_cast<int>(SSH_AUTH_ERROR);
                    case SSH_AUTH_PARTIAL:
                        Log::debug("Partial agent authentication");
                        return static_cast<int>(SSH_AUTH_PARTIAL);
                    case SSH_AUTH_AGAIN:
                        Log::debug("Agent authentication again");
                        return static_cast<int>(SSH_AUTH_AGAIN);
                    default:
                        Log::warn("Unknown agent authentication result {}", result);
                        return result;
                }
#endif
            }
        );

        if (connectFailed && jumpHostVerification)
        {
            if (const auto refusal = jumpHostVerification->takeRefusal(); refusal)
            {
                // The warning of a changed key, here in the thread of the connect: libssh met the key in its own.
                if (refusal->question.problem != HostKeyProblem::Unknown && askAboutHostKey)
                    askAboutHostKey(refusal->question);
                return std::unexpected(fmt::format("Failed to connect: {}", refusal->reason));
            }
        }

        if (proxyFailure)
            return std::unexpected(*std::move(proxyFailure));

        if (hostKeyRefusal)
            return std::unexpected(fmt::format("Failed to connect: {}", *hostKeyRefusal));

        if (result.result == SSH_ERROR)
        {
            return std::unexpected(
                fmt::format(
                    "Failed to connect: {}\nLast attempted option to set: {}",
                    session->getErrorMessage(),
                    lastAttemptedAppliedOption.value_or("None, all options applied successfully")
                )
            );
        }

        // Nothing authenticates to a server whose host key did not pass, however the sequence ended.
        if (!hostKeyPassed)
            return std::unexpected(std::string{"Failed to connect: The host key of the server was not checked."});

        if (result.result != SSH_AUTH_SUCCESS && sshOptions.usePublicKeyAutoAuth &&
            sshOptions.usePublicKeyAutoAuth.value())
        {
            result = Detail::sequential(
                [&]
                {
                    return static_cast<ssh::Session&>(*session).userauthPublickeyAuto();
                }
            );
        }

        std::optional<std::string> keyFailure{};
        if (result.result != SSH_AUTH_SUCCESS && loginUser.sshKeyPrivate)
        {
            const auto sshKeyPrivate = loginUser.sshKeyPrivate.value();
            const auto maybeSshKeyPublic = loginUser.sshKeyPublic;

            SshKey publicKey{};
            SshKey privateKey{};
            result = Detail::sequential(
                [maybeSshKeyPublic, &publicKey]()
                {
                    if (maybeSshKeyPublic)
                    {
                        return importPublicKeyFile(*maybeSshKeyPublic, &publicKey.underlyingReferenced());
                    }
                    return SSH_OK;
                },
                [&publicKey, &session]()
                {
                    if (publicKey)
                    {
                        return ssh_userauth_try_publickey(
                            static_cast<ssh::Session&>(*session).getCSession(),
                            nullptr, // Username. SHOULD BE NULL, most servers dont allow different usernames.
                            publicKey.underlying()
                        );
                    }
                    return SSH_OK;
                },
                [&sshKeyPrivate, &privateKey, askPass, askPassUserDataKeyPhrase]()
                {
                    return importPrivateKeyFile(
                        sshKeyPrivate, nullptr, askPass, askPassUserDataKeyPhrase, &privateKey.underlyingReferenced()
                    );
                },
                [&privateKey, &session]()
                {
                    return static_cast<ssh::Session&>(*session).userauthPublickey(privateKey.underlying());
                }
            );

            if (result.index == 1 && result.result != SSH_OK)
                keyFailure = describeKeyImportFailure(result.result, "public", *maybeSshKeyPublic);
            else if (result.index == 2 && result.result == SSH_AUTH_DENIED)
                keyFailure = fmt::format("The server does not accept the public key '{}'", Paths::nativeToUtf8(*maybeSshKeyPublic));
            else if (result.index == 3 && result.result != SSH_OK)
                keyFailure = describeKeyImportFailure(result.result, "private", sshKeyPrivate);
        }

        const auto usePasswordAuth = !sshOptions.usePasswordAuth || sshOptions.usePasswordAuth.value();
        if (result.result != SSH_AUTH_SUCCESS && usePasswordAuth)
        {
            std::string buf(1024, '\0');
            result = Detail::sequential(
                [&]
                {
                    if (pwCache)
                    {
                        std::optional<std::string> pwFromCache{};
                        for (const auto& cache : *pwCache)
                        {
                            if (cache.user == loginUser.name && cache.host == sessionOptions.host &&
                                cache.port == sessionOptions.port)
                            {
                                pwFromCache = cache.password;
                                break;
                            }
                        }

                        if (pwFromCache.has_value())
                        {
                            buf = pwFromCache.value();
                            Detail::secureWipe(*pwFromCache);
                            pwFromCache.reset();
                            const auto result = static_cast<ssh::Session&>(*session).userauthPassword(buf.data());
                            if (result == SSH_AUTH_SUCCESS)
                                return (int)SSH_AUTH_SUCCESS;
                        }
                    }

                    const auto r = askPass("Password: ", buf.data(), buf.size(), 0, 0, askPassUserDataPassword);
                    if (r == 0)
                    {
                        const auto result = static_cast<ssh::Session&>(*session).userauthPassword(buf.data());
                        if (result == SSH_AUTH_SUCCESS)
                        {
                            if (pwCache)
                                pwCache->emplace_back(loginUser.name, sessionOptions.host, sessionOptions.port, buf);
                            return (int)SSH_AUTH_SUCCESS;
                        }
                    }
                    return (int)SSH_AUTH_DENIED;
                }
            );
            Detail::secureWipe(buf);
        }

        if (keyFailure && result.result == SSH_EOF)
            return std::unexpected(fmt::format("Failed to authenticate: {}", *keyFailure));

        if (result.result != SSH_AUTH_SUCCESS)
        {
            std::string authResult = "";
            switch (result.result)
            {
                case SSH_AUTH_DENIED:
                    authResult = "Authentication denied";
                    break;
                case SSH_AUTH_ERROR:
                    authResult = "Authentication error";
                    break;
                case SSH_AUTH_PARTIAL:
                    authResult = "Partial authentication";
                    break;
                case SSH_AUTH_AGAIN:
                    authResult = "Authentication again";
                    break;
                default:
                    authResult = fmt::format("Unknown authentication result {}", result.result);
                    break;
            }
            if (keyFailure)
                return std::unexpected(fmt::format("Failed to authenticate: {}\n{}", authResult, *keyFailure));
            return std::unexpected(fmt::format("Failed to authenticate: {}", authResult));
        }

        // Before the session is handed out: a cut may come from any thread from then on.
        session->prepareCutOff();
        return session;
    }
}