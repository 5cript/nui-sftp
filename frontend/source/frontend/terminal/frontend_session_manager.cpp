#include <frontend/terminal/frontend_session_manager.hpp>
#include <utility/shell_integration.hpp>
#include <log/log.hpp>

#include <optional>
#include <unordered_map>

namespace
{
    struct Bootstrap
    {
        std::string line;
        std::size_t echoes;
    };

    /// The bootstrap that fits the channel: a local process announces its shell in the options and
    /// gets the hook in its environment (see withBootstrapEnvironment), a remote one only reveals its
    /// shell at runtime.
    Bootstrap bootstrapFor(ChannelCreationOptions const& channelOptions)
    {
        if (const auto* executing = dynamic_cast<ExecutingChannelCreationOptions const*>(&channelOptions))
        {
            const auto kind = ShellIntegration::detectShellKind(executing->executingOptions.command);
            return {ShellIntegration::environmentBootstrap(kind), ShellIntegration::echoCount(kind)};
        }
        return {ShellIntegration::remoteBootstrap(), ShellIntegration::echoCount(ShellIntegration::ShellKind::Unknown)};
    }

    /// Puts the hook of a local shell into its environment, the line typed later only evaluates it.
    Persistence::ExecutingSessionOptions withBootstrapEnvironment(
        Persistence::ExecutingSessionOptions options,
        Persistence::HistoryCaptureMode captureMode
    )
    {
        if (captureMode != Persistence::HistoryCaptureMode::smart)
            return options;
        const auto script = ShellIntegration::bootstrap(ShellIntegration::detectShellKind(options.command));
        if (script.empty())
            return options;
        if (!options.environment)
            options.environment.emplace();
        options.environment->insert_or_assign(std::string{ShellIntegration::bootstrapVariable}, script);
        return options;
    }
}

struct FrontendSessionManager::Implementation
{
    std::unique_ptr<TerminalEngine> primaryEngine;
    std::unique_ptr<ExecutingTerminalEngine> auxLocalShellEngine;
    std::unordered_map<Ids::ChannelId, std::unique_ptr<TerminalChannel>, Ids::IdHash> channels;
    // Owner engine for each channel — used to filter connection-loss / broadcast /
    // disposal operations so local-shell channels stay isolated from SSH transport
    // events.
    std::unordered_map<Ids::ChannelId, TerminalEngine*, Ids::IdHash> channelEngine;
    bool beingDisposed{false};
    bool disposeComplete{false};
    bool isInLockedMode{false};
    std::function<void(Ids::ChannelId, std::string const&)> onLockedUserInput;
    Persistence::HistoryCaptureMode captureMode{Persistence::HistoryCaptureMode::off};
    std::function<void(Ids::ChannelId const&, std::optional<std::string> const&, std::string const&)>
        onCommandExecuted;
    /// Target of sendToLastInteracted; updated on every keystroke, focus or tab click of any channel.
    std::optional<Ids::ChannelId> lastInteractedChannel{};

    /// Looks up the channel pointed to by a pending shared creation id.
    /// Returns nullptr if the id is not yet assigned or the channel is not found.
    TerminalChannel* findChannel(std::optional<Ids::ChannelId> const& chId)
    {
        if (!chId)
            return nullptr;
        auto found = channels.find(*chId);
        return found != channels.end() ? found->second.get() : nullptr;
    }

    /// Routes the commands of one channel to the session-wide sink. Called for every channel, also
    /// for adopted ones: their shell already carries the hook from before the reconnect.
    /// @param localShell The shell of a local-shell channel, nothing for a channel of the primary engine.
    void bindCommandCapture(
        Ids::ChannelId const& channelId,
        TerminalChannel& channel,
        std::optional<std::string> localShell = std::nullopt
    )
    {
        channel.setOnCommandExecuted([this, channelId, localShell = std::move(localShell)](std::string const& command) {
            if (onCommandExecuted)
                onCommandExecuted(channelId, localShell, command);
        });
    }

    /// Remembers this channel as the one the user typed in or focused last.
    void bindInteractionTracking(Ids::ChannelId const& channelId, TerminalChannel& channel)
    {
        channel.setOnInteracted([this, channelId]() {
            lastInteractedChannel = channelId;
        });
    }

    Implementation(
        std::unique_ptr<TerminalEngine> primaryEngine,
        std::function<void(Ids::ChannelId, std::string const&)> onLockedUserInput
    )
        : primaryEngine{std::move(primaryEngine)}
        , auxLocalShellEngine{}
        , channels{}
        , channelEngine{}
        , onLockedUserInput{std::move(onLockedUserInput)}
    {}
};

FrontendSessionManager::FrontendSessionManager(
    std::unique_ptr<TerminalEngine> engine,
    std::function<void(Ids::ChannelId, std::string const&)> onLockedUserInput,
    bool eagerAuxEngine
)
    : impl_{std::make_unique<Implementation>(std::move(engine), std::move(onLockedUserInput))}
{
    if (eagerAuxEngine)
    {
        // Settings::onProcessChange is wired only when createLocalShellChannel
        // runs; here we leave it empty and let the first channel creation
        // (fresh or adoption) supply it via a small patch path.
        impl_->auxLocalShellEngine = std::make_unique<ExecutingTerminalEngine>(
            ExecutingTerminalEngine::Settings{.onProcessChange = {}}
        );
        impl_->auxLocalShellEngine->open([](EngineOpenResult, std::string const&) {}, Log::Toast::Show);
    }
}

bool FrontendSessionManager::guardDisposal() const
{
    if (impl_->beingDisposed)
    {
        Log::warn("Cannot perform operation, frontend ssh manager is being disposed");
        return true;
    }
    return false;
}

void FrontendSessionManager::setLockedUserInputHandler(
    std::function<void(Ids::ChannelId, std::string const&)> handler
)
{
    impl_->onLockedUserInput = std::move(handler);
}

void FrontendSessionManager::setCaptureMode(Persistence::HistoryCaptureMode captureMode)
{
    impl_->captureMode = captureMode;
}

void FrontendSessionManager::setOnCommandExecuted(
    std::function<void(Ids::ChannelId const&, std::optional<std::string> const&, std::string const&)>
        onCommandExecuted
)
{
    impl_->onCommandExecuted = std::move(onCommandExecuted);
}

void FrontendSessionManager::forEachChannel(
    EngineFilter filter,
    std::function<bool(Ids::ChannelId const&, TerminalChannel&)> const& handler
)
{
    if (guardDisposal())
        return;

    for (auto& [channelId, channel] : impl_->channels)
    {
        if (filter != EngineFilter::AllChannels)
        {
            auto found = impl_->channelEngine.find(channelId);
            const bool isLocalShell =
                found != impl_->channelEngine.end()
                && impl_->auxLocalShellEngine
                && found->second == impl_->auxLocalShellEngine.get();
            if (filter == EngineFilter::PrimaryOnly && isLocalShell)
                continue;
            if (filter == EngineFilter::LocalShellOnly && !isLocalShell)
                continue;
        }

        if (!handler(channelId, *channel))
            break;
    }
}

void FrontendSessionManager::forEachChannel(
    std::function<bool(Ids::ChannelId const&, TerminalChannel&)> const& handler
)
{
    forEachChannel(EngineFilter::AllChannels, handler);
}

void FrontendSessionManager::connectionLossMode(bool active, EngineFilter filter)
{
    if (guardDisposal())
        return;

    // Only primary-engine channels flip global locked state — local shells
    // don't care about the SSH transport.
    if (filter == EngineFilter::PrimaryOnly || filter == EngineFilter::AllChannels)
        impl_->isInLockedMode = active;

    forEachChannel(
        filter,
        [active](Ids::ChannelId const&, TerminalChannel& channel) -> bool
        {
            channel.connectionLossMode(active);
            return true;
        }
    );
}

void FrontendSessionManager::broadcast(std::string const& msg, EngineFilter filter)
{
    if (guardDisposal())
        return;

    forEachChannel(
        filter,
        [&msg](Ids::ChannelId const&, TerminalChannel& channel) -> bool
        {
            channel.write(msg, false);
            return true;
        }
    );
}

namespace
{
    // Shared create-channel body used by both primary and aux-engine paths.
    // Wires the engine-agnostic handlers to a TerminalChannel in the manager's
    // map, tagged with @p ownerEngine for filtering later.
    struct CreateChannelContext
    {
        TerminalEngine* ownerEngine;
        Nui::val host;
        Persistence::TerminalOptions const& terminalOptions;
    };
} // namespace

void FrontendSessionManager::createChannel(
    Nui::val host,
    Persistence::TerminalOptions const& options,
    ChannelCreationOptions const& channelOptions,
    std::function<void(std::optional<Ids::ChannelId>, std::string const& info)> onChannelCreated,
    std::function<void(Ids::ChannelId const&)> onChannelLoss
)
{
    if (guardDisposal())
        return;

    using namespace std::string_literals;

    if (impl_->isInLockedMode)
    {
        Log::warn("Cannot create channel, frontend ssh manager is in locked mode");
        onChannelCreated(std::nullopt, "Cannot create channel, connection is lost");
        return;
    }

    Log::info("Creating channel on primary engine");

    // Shared so both the data-arrival callbacks and the creation callback can
    // reference the final channel id before it is known.
    auto channelId = std::make_shared<std::optional<Ids::ChannelId>>(std::nullopt);
    auto* primary = impl_->primaryEngine.get();

    std::optional<ExecutingChannelCreationOptions> localShellOptions{};
    if (const auto* executing = dynamic_cast<ExecutingChannelCreationOptions const*>(&channelOptions))
    {
        localShellOptions = *executing;
        localShellOptions->executingOptions =
            withBootstrapEnvironment(executing->executingOptions, impl_->captureMode);
    }

    primary->createChannel(
        localShellOptions ? static_cast<ChannelCreationOptions const&>(*localShellOptions) : channelOptions,
        [this, channelId](std::string const& data, Utility::OutputReceipt receipt)
        {
            if (auto* channel = impl_->findChannel(*channelId))
                channel->writeOutput(data, std::move(receipt));
        },
        [this, channelId](std::string const& data, Utility::OutputReceipt receipt)
        {
            if (auto* channel = impl_->findChannel(*channelId))
                channel->writeStderr(data, std::move(receipt));
        },
        lifetime_.guarded(
            [this, channelId, onChannelCreated, host, options, primary, bootstrap = bootstrapFor(channelOptions)](
                std::optional<Ids::ChannelId> const& creationResult, std::string const& info
            )
            {
                if (!creationResult)
                {
                    onChannelCreated(std::nullopt, info);
                    return;
                }
                Log::info("Primary channel created.");

                *channelId = creationResult;

                [[maybe_unused]] auto [channelIter, _] = impl_->channels.emplace(
                    **channelId,
                    std::make_unique<TerminalChannel>(
                        primary, **channelId, impl_->onLockedUserInput, impl_->captureMode
                    )
                );
                if (channelIter == impl_->channels.end())
                {
                    Log::error("Failed to create channel");
                    onChannelCreated(std::nullopt, "Failed to create channel");
                    return;
                }
                impl_->channelEngine[**channelId] = primary;
                impl_->bindCommandCapture(**channelId, *channelIter->second);
                impl_->bindInteractionTracking(**channelId, *channelIter->second);

                Log::info("Opening channel");
                channelIter->second->open(
                    host,
                    options,
                    lifetime_.guarded(
                        [this, onChannelCreated, chId = **channelId, host, bootstrap](
                            bool success, std::string const& info
                        ) mutable
                        {
                            if (!success)
                            {
                                onChannelCreated(std::nullopt, info);
                                return;
                            }
                            host.call<void>("setAttribute", "data-channelid"s, chId.value());
                            // A fresh shell has no preexec hook yet; installShellIntegration is a no-op
                            // unless the capture mode is smart.
                            if (auto* channel = impl_->findChannel(chId))
                                channel->installShellIntegration(bootstrap.line, bootstrap.echoes);
                            onChannelCreated(chId, info);
                        }
                    )
                );
            }
        ),
        [this, onChannelLoss](Ids::ChannelId const& lostChannelId)
        {
            Log::info("Channel lost: '{}'", lostChannelId.value());
            onChannelLoss(lostChannelId);
            // In locked mode the terminal stays visible so the user can save its
            // contents or press Enter to close.  Destroying the TerminalChannel
            // here would leave the xterm onData callback with a dangling this
            // pointer.  dispose() will clean it up when the session actually closes.
            if (!impl_->isInLockedMode)
                closeChannel(lostChannelId);
        }
    );
}

void FrontendSessionManager::createLocalShellChannel(
    Nui::val host,
    Persistence::TerminalOptions const& terminalOptions,
    Persistence::ExecutingSessionOptions const& shellOptions,
    Persistence::Termios const& termios,
    std::function<void(Ids::ChannelId const&, std::string)> onProcessChange,
    std::function<void(std::optional<Ids::ChannelId>, std::string const& info)> onChannelCreated,
    std::function<void(Ids::ChannelId const&)> onChannelLoss
)
{
    if (guardDisposal())
        return;

    using namespace std::string_literals;

    // Lazy-create the aux engine. First caller wires onProcessChange; subsequent
    // calls reuse the same engine (single-aux-engine design — see plan).
    // When the engine was eager-constructed (reconnect flow) it starts with an
    // empty onProcessChange — patch it in here the first time a real callback
    // is available.
    if (!impl_->auxLocalShellEngine)
    {
        Log::info("Lazily constructing aux local-shell engine");
        impl_->auxLocalShellEngine = std::make_unique<ExecutingTerminalEngine>(
            ExecutingTerminalEngine::Settings{.onProcessChange = onProcessChange}
        );
        impl_->auxLocalShellEngine->open([](EngineOpenResult, std::string const&) {}, Log::Toast::Show);
    }
    else
    {
        impl_->auxLocalShellEngine->setOnProcessChange(onProcessChange);
    }

    Log::info("Creating channel on aux local-shell engine");

    ExecutingChannelCreationOptions execOptions;
    execOptions.executingOptions = withBootstrapEnvironment(shellOptions, impl_->captureMode);
    execOptions.termios = termios;

    auto channelId = std::make_shared<std::optional<Ids::ChannelId>>(std::nullopt);
    auto* aux = impl_->auxLocalShellEngine.get();

    aux->createChannel(
        execOptions,
        [this, channelId](std::string const& data, Utility::OutputReceipt receipt)
        {
            if (auto* channel = impl_->findChannel(*channelId))
                channel->writeOutput(data, std::move(receipt));
        },
        [this, channelId](std::string const& data, Utility::OutputReceipt receipt)
        {
            if (auto* channel = impl_->findChannel(*channelId))
                channel->writeStderr(data, std::move(receipt));
        },
        lifetime_.guarded(
            [this,
                channelId,
                onChannelCreated,
                host,
                terminalOptions,
                aux,
                bootstrap = bootstrapFor(execOptions),
                localShell = shellOptions.command.string()](
                std::optional<Ids::ChannelId> const& creationResult, std::string const& info
            )
            {
                if (!creationResult)
                {
                    onChannelCreated(std::nullopt, info);
                    return;
                }
                Log::info("Local-shell channel created.");

                *channelId = creationResult;

                [[maybe_unused]] auto [channelIter, _] = impl_->channels.emplace(
                    **channelId,
                    std::make_unique<TerminalChannel>(aux, **channelId, impl_->onLockedUserInput, impl_->captureMode)
                );
                if (channelIter == impl_->channels.end())
                {
                    Log::error("Failed to create local-shell channel");
                    onChannelCreated(std::nullopt, "Failed to create local-shell channel");
                    return;
                }
                impl_->channelEngine[**channelId] = aux;
                impl_->bindCommandCapture(**channelId, *channelIter->second, localShell);
                impl_->bindInteractionTracking(**channelId, *channelIter->second);

                Log::info("Opening local-shell channel");
                channelIter->second->open(
                    host,
                    terminalOptions,
                    lifetime_.guarded(
                        [this, onChannelCreated, chId = **channelId, host, bootstrap](
                            bool success, std::string const& info
                        ) mutable
                        {
                            if (!success)
                            {
                                onChannelCreated(std::nullopt, info);
                                return;
                            }
                            host.call<void>("setAttribute", "data-channelid"s, chId.value());
                            if (auto* channel = impl_->findChannel(chId))
                                channel->installShellIntegration(bootstrap.line, bootstrap.echoes);
                            onChannelCreated(chId, info);
                        }
                    )
                );
            }
        ),
        [this, onChannelLoss](Ids::ChannelId const& lostChannelId)
        {
            Log::info("Local-shell channel lost (process exit): '{}'", lostChannelId.value());
            onChannelLoss(lostChannelId);
            // A process exit is not a transport loss — always tear down the
            // TerminalChannel regardless of the SSH connection-loss flag.
            closeChannel(lostChannelId);
        }
    );
}

TerminalChannel* FrontendSessionManager::channel(Ids::ChannelId const& channelId)
{
    if (impl_->beingDisposed)
    {
        Log::warn("Cannot get channel, frontend ssh manager is being disposed");
        return nullptr;
    }

    Log::debug("Getting channel: '{}'", channelId.value());
    auto found = impl_->channels.find(channelId);
    return found != impl_->channels.end() ? found->second.get() : nullptr;
}

TerminalEngine* FrontendSessionManager::engineOf(Ids::ChannelId const& channelId)
{
    if (impl_->beingDisposed)
        return nullptr;
    auto found = impl_->channelEngine.find(channelId);
    return found != impl_->channelEngine.end() ? found->second : nullptr;
}

bool FrontendSessionManager::isLocalShellChannel(Ids::ChannelId const& channelId)
{
    if (!impl_->auxLocalShellEngine)
        return false;
    return engineOf(channelId) == impl_->auxLocalShellEngine.get();
}

void FrontendSessionManager::closeChannel(Ids::ChannelId const& channelId)
{
    if (guardDisposal())
        return;

    if (auto found = impl_->channels.find(channelId); found != impl_->channels.end())
    {
        Log::info("Closing channel: '{}'", channelId.value());
        found->second->dispose(
            lifetime_.guarded(
                [this, channelId]()
                {
                    impl_->channels.erase(channelId);
                    impl_->channelEngine.erase(channelId);
                    if (impl_->lastInteractedChannel == channelId)
                        impl_->lastInteractedChannel.reset();
                }
            ),
            true // also close backend resources immediately
        );
    }
}

void FrontendSessionManager::closeAllChannels()
{
    if (guardDisposal())
        return;

    Log::info("Closing all channels");
    for (auto& [channelId, channel] : impl_->channels)
    {
        Log::info("Disposing channel as part of closeAllChannels: '{}'", channelId.value());
        channel->dispose(
            []()
            {
                Log::info("Disposed channel as part of closeAllChannels");
            },
            true // also close backend resources immediately
        );
    }
    impl_->channels.clear();
    impl_->channelEngine.clear();
}

TerminalEngine& FrontendSessionManager::engine()
{
    return *impl_->primaryEngine;
}

ExecutingTerminalEngine* FrontendSessionManager::auxiliaryLocalShellEngine()
{
    return impl_->auxLocalShellEngine.get();
}

void FrontendSessionManager::adoptLocalShellChannel(
    Nui::val host,
    LocalShellAdoption const& adoption,
    std::function<void(Ids::ChannelId const&, std::string)> onProcessChange,
    std::function<void(std::optional<Ids::ChannelId>, std::string const& info)> onChannelCreated,
    std::function<void(Ids::ChannelId const&)> onChannelLoss
)
{
    using namespace std::string_literals;

    if (guardDisposal())
        return;

    // The aux engine must exist by the time we adopt (eager-constructed on
    // SSH sessions — see createSshEngine).  Keep a sharp check rather than
    // silently creating one: a missing aux engine at this point signals a
    // sequencing bug in the reconnect flow.
    if (!impl_->auxLocalShellEngine)
    {
        Log::error("adoptLocalShellChannel called but aux engine is absent — adoption skipped");
        onChannelCreated(std::nullopt, "Aux local-shell engine not constructed");
        return;
    }

    // Wire the onProcessChange so subsequent title changes on THIS adopted
    // channel reach Lumino.  Existing adopted channels keep whatever callback
    // was in effect when they were previously created — this call is idempotent
    // for matching callbacks but would overwrite for different ones (expected
    // because all local-shell channels in a Session share the same title path).
    impl_->auxLocalShellEngine->setOnProcessChange(onProcessChange);

    auto* aux = impl_->auxLocalShellEngine.get();
    const auto channelId = adoption.processId;

    const bool adopted = aux->adoptChannel(
        adoption,
        [this, channelId](std::string const& data, Utility::OutputReceipt receipt)
        {
            if (auto* channel = impl_->findChannel(channelId))
                channel->writeOutput(data, std::move(receipt));
        },
        [this, channelId](std::string const& data, Utility::OutputReceipt receipt)
        {
            if (auto* channel = impl_->findChannel(channelId))
                channel->writeStderr(data, std::move(receipt));
        },
        [this, onChannelLoss](Ids::ChannelId const& lostChannelId)
        {
            Log::info("Adopted local-shell channel lost (process exit): '{}'", lostChannelId.value());
            onChannelLoss(lostChannelId);
            closeChannel(lostChannelId);
        }
    );

    if (!adopted)
    {
        onChannelCreated(std::nullopt, "aux engine refused adoption (duplicate id?)");
        return;
    }

    [[maybe_unused]] auto [channelIter, _] = impl_->channels.emplace(
        channelId,
        std::make_unique<TerminalChannel>(aux, channelId, impl_->onLockedUserInput, impl_->captureMode)
    );
    if (channelIter == impl_->channels.end())
    {
        Log::error("Failed to wrap adopted local-shell channel in a TerminalChannel");
        onChannelCreated(std::nullopt, "Failed to wrap adopted local-shell channel");
        return;
    }
    impl_->channelEngine[channelId] = aux;
    // No bootstrap here: the process kept running through the reconnect, so its shell still carries
    // the hook that was installed when the channel was originally created.
    impl_->bindCommandCapture(channelId, *channelIter->second, adoption.execOpts.command.string());
    impl_->bindInteractionTracking(channelId, *channelIter->second);

    channelIter->second->open(
        host,
        adoption.terminalOptions,
        [onChannelCreated, channelId, host, adoption](bool success, std::string const& info) mutable {
            if (!success)
            {
                onChannelCreated(std::nullopt, info);
                return;
            }
            host.call<void>("setAttribute", "data-channelid"s, channelId.value());
            onChannelCreated(channelId, info);
        }
    );

    // Replay the pre-disconnect scrollback into the freshly-opened xterm so
    // the user sees visual continuity.  Must happen AFTER open() returns
    // synchronously because replayContent needs the xterm termId to exist.
    if (auto* channel = impl_->findChannel(channelId); channel && !adoption.savedScrollback.empty())
        channel->replayContent(adoption.savedScrollback);
}

void FrontendSessionManager::focusFirst()
{
    if (guardDisposal())
        return;

    if (!impl_->channels.empty())
        impl_->channels.begin()->second->focus();
}

bool FrontendSessionManager::sendToLastInteracted(std::string const& data, bool execute)
{
    if (guardDisposal())
        return false;

    auto* channel = impl_->findChannel(impl_->lastInteractedChannel);
    if (!channel && !impl_->channels.empty())
        channel = impl_->channels.begin()->second.get();
    if (!channel)
        return false;

    channel->focus();
    channel->pasteAsUser(data, execute);
    return true;
}

void FrontendSessionManager::open(
    std::function<void(EngineOpenResult, std::string const&)> onOpen,
    Log::Toast failureToast
)
{
    if (guardDisposal())
        return;

    Log::info("Opening session");
    impl_->primaryEngine->open(
        [this, onOpen = std::move(onOpen), failureToast](EngineOpenResult result, std::string const& info)
        {
            if (result == EngineOpenResult::Opened)
                return onOpen(result, info);
            if (result == EngineOpenResult::LoginCancelled)
                Log::debug("The login of the session was cancelled");
            else
                Log::error(failureToast, "Failed to open session: '{}'", info);
            dispose(
                [onOpen, result, info]()
                {
                    onOpen(result, info);
                }
            );
        },
        failureToast
    );
}

void FrontendSessionManager::dispose(std::function<void()> onComplete)
{
    if (impl_->disposeComplete)
    {
        onComplete();
        return;
    }

    if (impl_->beingDisposed)
    {
        Log::warn("Frontend ssh manager, dispose already in progress");
        onComplete();
        return;
    }

    impl_->beingDisposed = true;

    // Don't close backend channels individually — they are cleaned up by each
    // engine's own dispose, which tears down the transport (SSH) or terminates
    // each child process (Executing).
    for (auto& [channelId, channel] : impl_->channels)
    {
        Log::info("Disposing channel as part of frontend ssh manager dispose: '{}'", channelId.value());
        channel->dispose(
            []()
            {
                Log::info("Disposed channel as part of frontend ssh manager dispose");
            },
            false
        );
    }

    // Compose: primary engine first, then aux (if present).
    auto finalStep = lifetime_.guarded(
        [this, onComplete = std::move(onComplete)]()
        {
            Log::info("Frontend ssh manager disposed.");
            impl_->disposeComplete = true;
            onComplete();
        }
    );

    // Guarded: the engines answer after this manager may be gone, as when its destructor disposed it.
    auto disposeAux = lifetime_.guarded(
        [this, finalStep = std::move(finalStep)]() mutable
        {
            if (!impl_->auxLocalShellEngine)
            {
                finalStep();
                return;
            }
            Log::info("Disposing aux local-shell engine.");
            impl_->auxLocalShellEngine->dispose(
                [finalStep = std::move(finalStep)]() mutable
                {
                    Log::info("Aux local-shell engine disposed.");
                    finalStep();
                }
            );
        }
    );

    Log::info("Disposing primary engine.");
    impl_->primaryEngine->dispose(std::move(disposeAux));
}

FrontendSessionManager::~FrontendSessionManager()
{
    dispose([]() {});
}

ROAR_PIMPL_SPECIAL_FUNCTIONS_IMPL_NO_DTOR(FrontendSessionManager);
