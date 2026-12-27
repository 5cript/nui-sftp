#include <frontend/local_session.hpp>
#include <frontend/local_session/local_session_implementation.hpp>
#include <frontend/classes.hpp>
#include <frontend/command_store/command_store_client.hpp>
#include <frontend/dialog/confirm_dialog.hpp>
#include <frontend/dialog/input_dialog.hpp>
#include <frontend/documents/document_store.hpp>
#include <frontend/events/frontend_events.hpp>
#include <frontend/file_explorer/local_side_model.hpp>
#include <frontend/notifications.hpp>
#include <frontend/server_options.hpp>
#include <frontend/terminal/disconnected_engine.hpp>
#include <frontend/terminal/executing_engine.hpp>
#include <nui-file-explorer/file_grid.hpp>
#include <log/log.hpp>
#include <utility/language.hpp>

#include <fmt/format.h>

#include <nui/event_system/event_context.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/elements/nil.hpp>
#include <nui/frontend/rpc_client.hpp>

#include <algorithm>
#include <filesystem>
#include <unordered_map>
#include <utility>

namespace
{
    /**
     * @brief What the history shows a command was run on: the ssh target, or the shell for local sessions.
     */
    std::string makeHostLabel(Persistence::SessionOptions const& engineOptions)
    {
        if (auto const* ssh = std::get_if<Persistence::SshSessionOptions>(&engineOptions.engine))
        {
            const auto user = ssh->loginUser().name;
            return user ? fmt::format("{}@{}", *user, ssh->host) : ssh->host;
        }
        if (auto const* executing = std::get_if<Persistence::ExecutingSessionOptions>(&engineOptions.engine))
            return executing->command.string();
        return {};
    }

    /**
     * @brief The name of the engine that connects to the server of @p options, which decides the default layout.
     */
    std::string serverEngineNameOf(Persistence::SessionOptions const& options)
    {
        return std::holds_alternative<Persistence::FtpSessionOptions>(options.engine) ? "ftp" : "ssh";
    }

    std::vector<std::string> withoutEmpty(std::vector<std::string> texts)
    {
        std::erase_if(
            texts,
            [](std::string const& text)
            {
                return text.empty();
            }
        );
        return texts;
    }

    template <typename Panel, typename... Arguments>
    std::unique_ptr<Panel> takenOver(std::unique_ptr<Panel> panel, Arguments... arguments)
    {
        return panel ? std::move(panel) : std::make_unique<Panel>(arguments...);
    }
}

LocalSession::Implementation::Implementation(Params params, Kind kind)
    : stateHolder{params.stateHolder}
    , events{params.events}
    , confirmDialog{params.confirmDialog}
    , commandStoreClient{params.commandStoreClient}
    , kind{kind}
    , initialName{std::move(params.initialName)}
    , persistenceName{params.isDirectConnect ? std::nullopt : std::optional{this->initialName}}
    , resumed{std::move(params.resumeFromSnapshot)}
    , tabTitle{std::make_shared<Nui::Observed<std::string>>(resumed ? resumed->tabTitle : this->initialName)}
    , sessionLayoutId{Nui::val::global("generateId")().as<std::string>()}
    , isVisible{params.visible}
    , tabId{params.tabId}
    , tab{resumed ? resumed->tab : Ids::generateSessionTabId()}
    , remoteUsername{resumed ? resumed->remoteUsername : std::string{}}
    , remoteFileSystemIsOpen{resumed && resumed->sftpWasOpen}
    , engineOptions{std::move(params.sessionOptions)}
    , layoutName{std::move(params.layoutName)}
    , documentTabs{DocumentTabs::Params{
          .store = params.documentStore,
          .confirmDialog = params.confirmDialog,
          .inputDialog = params.newItemAskDialog,
          .sessionLayoutId = this->sessionLayoutId,
          .owner = params.tabId,
          .mayAsk = params.mayAsk,
          .onMoved =
              [this](Documents::Origin const& origin)
          {
              showSavedAs(origin);
          },
      }}
    , fileExplorerPanel{FileExplorerPanel::Params{
          .stateHolder = params.stateHolder,
          .events = params.events,
          .confirmDialog = params.confirmDialog,
          .inputDialog = params.newItemAskDialog,
          .filePropertyDialog = params.filePropertyDialog,
          .archiveTransferDialog = params.archiveTransferDialog,
          .persistenceSessionName = this->persistenceName,
          .uiOptions = params.uiOptions,
          .engineOptions = this->engineOptions,
          .isDisconnected = kind == Kind::LostServer,
      }}
    , operationQueue{
          OperationQueue::Params{
              .stateHolder = params.stateHolder,
              .events = params.events,
              .tab = this->tab,
              .persistenceSessionName = this->persistenceName,
              .queueOptions = this->engineOptions.queueOptions.value(),
              .startsPaused = kind != Kind::LocalShell &&
                  this->engineOptions.queueOptions.value().startInPausedState.value_or(true),
              .confirmDialog = params.confirmDialog,
              .refreshSides =
                  [this](SideOrigin origin)
              {
                  fileExplorerPanel.refreshShownSides(origin);
              },
          },
          resumed ? std::optional{std::move(resumed->operationQueue)} : std::nullopt
      }
    , sessionOptions{
          params.stateHolder, params.events, this->persistenceName, this->sessionLayoutId, params.confirmDialog
      }
    , fileTrackingPanel{FileTrackingPanel::Params{
          .confirmDialog = params.confirmDialog,
          .sessionLayoutId = this->sessionLayoutId,
      }}
    , commandHistoryPanel{takenOver(
          resumed ? std::move(resumed->commandHistoryPanel) : nullptr,
          params.commandStoreClient,
          params.events,
          params.confirmDialog
      )}
    , commandSnippetsPanel{takenOver(
          resumed ? std::move(resumed->commandSnippetsPanel) : nullptr,
          params.commandStoreClient,
          params.events,
          params.confirmDialog,
          params.snippetImportDialog,
          params.snippetPresetsDialog
      )}
    , closeSelf{std::move(params.closeSelf)}
    , requestClose{std::move(params.requestClose)}
    , disambiguateTitle{std::move(params.disambiguateTitle)}
    , onOpened{std::move(params.onOpened)}
    , onConnectionLost{std::move(params.onConnectionLost)}
    , requestReconnect{std::move(params.requestReconnect)}
    , onReconnectCancel{std::move(params.onReconnectCancel)}
    , onReconnectNow{std::move(params.onReconnectNow)}
{
    // The Implementation outlives every mounted panel and never moves.
    const auto run = [this](std::string const& command, bool execute)
    {
        runInTerminal(command, execute);
    };
    commandHistoryPanel->useTerminal(run, kind == Kind::LostServer);
    commandSnippetsPanel->useTerminal(run, kind == Kind::LostServer);

    fileExplorerPanel.configureLocalSides(
        [this](LocalSideModel& side)
        {
            side.setDocumentTabs(&documentTabs);
        }
    );
    fileTrackingPanel.setDocumentActions(
        [this](Ids::DocumentId const& documentId)
        {
            documentTabs.show(documentId);
        },
        [this](Ids::DocumentId const& documentId)
        {
            documentTabs.requestClose(documentId.value());
        }
    );
    if (params.documentStore != nullptr)
        wireBackups(*params.documentStore);

    fileExplorerPanel.setup();
    // Local operations need no connection, their cards show in this queue from the start.
    fileExplorerPanel.configureLocalSides(
        [this](LocalSideModel& side)
        {
            side.operationQueue(&operationQueue);
        }
    );

    if (!resumed)
        return;
    fileTrackingPanel.showSnapshot(resumed->fileTracking);
    restoredTerminals = {
        .texts = {resumed->primaryChannelScrollback.begin(), resumed->primaryChannelScrollback.end()},
        .localShells = std::move(resumed->ejectedLocalShells),
    };
}

void LocalSession::Implementation::runInTerminal(std::string const& command, bool execute)
{
    if (kind == Kind::LostServer)
    {
        Notifications::warning(std::string{language->get("sessionFrontend", "disconnectedCannotRun")});
        return;
    }
    auto* const manager = frontendSessionManager.value().get();
    if (!manager || !manager->sendToLastInteracted(command, execute))
        Notifications::warning(std::string{language->get("sessionFrontend", "noTerminalToRunIn")});
}

void LocalSession::Implementation::showSavedAs(Documents::Origin const& origin)
{
    if (auto const* const local = std::get_if<Paths::LocalPath>(&origin))
    {
        if (const auto folder = local->parent())
            fileExplorerPanel.refreshSidesShowing(SideOrigin::Local, std::filesystem::path{folder->toUtf8()});
        return;
    }
    auto const& remote = std::get<Documents::RemoteOrigin>(origin);
    const auto folder = remote.path.parent();
    if (folder)
        fileExplorerPanel.refreshSidesShowing(SideOrigin::Remote, std::filesystem::path{folder->value()});
    // A link may end in another folder.
    if (const auto targetFolder = remote.savedTo.parent(); targetFolder && targetFolder != folder)
        fileExplorerPanel.refreshSidesShowing(SideOrigin::Remote, std::filesystem::path{targetFolder->value()});
}

void LocalSession::Implementation::wireBackups(Documents::DocumentStore& store)
{
    fileTrackingPanel.setBackupActions({
        .canOpen =
            [this](SharedData::DocumentBackup const& backup)
        {
            return documentTabs.canOpenBackup(backup);
        },
        .open =
            [this](SharedData::DocumentBackup const& backup)
        {
            documentTabs.openBackup(backup);
        },
        .remove =
            [&store](
                Ids::DocumentBackupId const& backupId,
                std::function<void(std::optional<std::string> const& error)> onRemoved
            )
        {
            store.removeBackup(backupId, std::move(onRemoved));
        },
    });
    backupsListener.emplace(
        Nui::smartListen(
            store.backups(),
            [this](std::vector<SharedData::DocumentBackup> const& backups)
            {
                fileTrackingPanel.showBackups(backups);
                Nui::globalEventContext.executeActiveEventsImmediately();
            }
        )
    );
    fileTrackingPanel.showBackups(store.backups().value());
}

void LocalSession::Implementation::captureCommandsOf(FrontendSessionManager& manager)
{
    const auto captureMode =
        engineOptions.historyOptions.value().captureMode.value_or(Persistence::HistoryCaptureMode::smart);
    manager.setCaptureMode(captureMode);

    if (captureMode == Persistence::HistoryCaptureMode::off || !commandStoreClient)
        return;

    manager.setOnCommandExecuted(
        [this, host = makeHostLabel(engineOptions)](
            Ids::ChannelId const&, std::optional<std::string> const& localShell, std::string const& command
        )
        {
            commandStoreClient->recordExecution(localShell.value_or(host), command);
        }
    );
}

std::vector<std::string>
LocalSession::Implementation::terminalTexts(std::vector<std::optional<Ids::ChannelId>> const& channels)
{
    std::vector<std::string> texts{};
    for (auto const& channelId : channels)
    {
        auto* const channel = channelId ? frontendSessionManager.value()->channel(*channelId) : nullptr;
        texts.push_back(channel ? channel->getAllTextContent() : std::string{});
    }
    return texts;
}

void LocalSession::Implementation::closeMenus()
{
    fileExplorerPanel.closeMenus();
    operationQueue.closeMenus();
    layoutInitializer->closeMenus();
}

std::vector<LocalShellAdoption>
LocalSession::Implementation::ejectLocalShells(std::vector<std::optional<Ids::ChannelId>> const& channels)
{
    auto& manager = *frontendSessionManager.value();
    auto* const engine = manager.auxiliaryLocalShellEngine();
    if (!engine)
        return {};

    // The texts first, a shell that left has no terminal any more.
    std::unordered_map<Ids::ChannelId, std::string, Ids::IdHash> texts{};
    manager.forEachChannel(
        FrontendSessionManager::EngineFilter::LocalShellOnly,
        [&texts](Ids::ChannelId const& channelId, TerminalChannel& channel)
        {
            texts.emplace(channelId, channel.getAllTextContent());
            return true;
        }
    );

    std::vector<LocalShellAdoption> shells{};
    for (auto const& ejected : engine->ejectAllChannels())
    {
        auto const* const meta = terminalPanel->findLocalShellMeta(ejected.processId);
        if (!meta)
        {
            Log::warn("The local shell '{}' has no settings, it is dropped", ejected.processId.value());
            continue;
        }
        shells.push_back({
            .processId = ejected.processId,
            .shellConfigName = meta->shellConfigName,
            .cmdline = meta->cmdline,
            .terminalOptions = meta->terminalOptions,
            .termios = meta->termios,
            .execOpts = meta->execOpts,
            .savedScrollback = std::move(texts[ejected.processId]),
            .stdoutReceptacle = ejected.stdoutReceptacle,
            .stderrReceptacle = ejected.stderrReceptacle,
        });
    }
    terminalPanel->clearLocalShellMeta();
    std::ranges::stable_sort(
        shells,
        {},
        [&channels](LocalShellAdoption const& shell)
        {
            return std::ranges::distance(channels.begin(), std::ranges::find(channels, shell.processId));
        }
    );
    return shells;
}

LocalSession::Kind LocalSession::kindOf(Persistence::SessionOptions const& options)
{
    if (std::holds_alternative<Persistence::ExecutingSessionOptions>(options.engine))
        return Kind::LocalShell;
    return Kind::LostServer;
}

LocalSession::LocalSession(Params params)
    : LocalSession{kindOf(params.sessionOptions), std::move(params)}
{
    if (impl_->kind == Kind::LocalShell)
        startLocalShell();
    else
        showLostSession();
}

LocalSession::LocalSession(Params params, ForServer)
    : LocalSession{Kind::Server, std::move(params)}
{}

LocalSession::LocalSession(Kind kind, Params params)
    : impl_{std::make_unique<Implementation>(std::move(params), kind)}
{
    const bool isDisconnected = kind == Kind::LostServer;
    if (isDisconnected)
    {
        impl_->connectionLossOverlay = std::make_unique<ConnectionLossOverlay>(ConnectionLossOverlay::Params{
            .sessionLayoutId = impl_->sessionLayoutId,
            .onReconnectClicked =
                [this]()
            {
                reconnect();
            },
            .onReconnectNowClicked =
                [this]()
            {
                if (impl_->onReconnectNow)
                    impl_->onReconnectNow(this);
            },
            .onReconnectCancelClicked =
                [this]()
            {
                if (impl_->onReconnectCancel)
                    impl_->onReconnectCancel(this);
            },
        });
    }

    impl_->terminalPanel = std::make_unique<TerminalPanel>(TerminalPanel::Params{
        .stateHolder = impl_->stateHolder,
        .confirmDialog = impl_->confirmDialog,
        .frontendSessionManager = &impl_->frontendSessionManager,
        .engineOptions = &impl_->engineOptions,
        .sessionLayoutId = impl_->sessionLayoutId,
        .lostConnectionText = isDisconnected
            ? std::string{language->get("sessionFrontend", "connectionLostTerminalMessage")}
            : std::string{},
        .savedContents = isDisconnected && impl_->resumed ? withoutEmpty(impl_->resumed->primaryChannelScrollback)
                                                          : std::vector<std::string>{},
        .onReconnectRequested =
            [this]()
        {
            reconnect();
        },
        .onCloseSelfRequested =
            [this]()
        {
            requestClose();
        },
    });

    std::optional<nlohmann::json> restoredLayout{};
    if (impl_->resumed && !impl_->resumed->luminoLayout.is_null())
        restoredLayout = std::move(impl_->resumed->luminoLayout);
    impl_->layoutInitializer = std::make_unique<SessionLayoutInitializer>(SessionLayoutInitializer::Params{
        .stateHolder = impl_->stateHolder,
        .confirmDialog = impl_->confirmDialog,
        .sessionLayoutId = impl_->sessionLayoutId,
        .layoutName = impl_->layoutName,
        .engineOptions = &impl_->engineOptions,
        .frontendSessionManager = &impl_->frontendSessionManager,
        .isDisconnected = isDisconnected,
        .terminalPanel = impl_->terminalPanel.get(),
        .fileExplorerPanel = &impl_->fileExplorerPanel,
        .operationQueue = &impl_->operationQueue,
        .fileTrackingPanel = &impl_->fileTrackingPanel,
        .sessionOptions = &impl_->sessionOptions,
        .commandHistoryPanel = impl_->commandHistoryPanel.get(),
        .commandSnippetsPanel = impl_->commandSnippetsPanel.get(),
        .documentTabs = &impl_->documentTabs,
        .restoredTerminals = &impl_->restoredTerminals,
        .restoredLayout = std::move(restoredLayout),
        .restoredView = impl_->resumed ? std::move(impl_->resumed->layoutView) : nlohmann::json{},
        .onLayoutCreationFailed =
            [this]()
        {
            closeSelf();
        },
        TEST_ONLY(.onLayoutAdded = [this]() { impl_->openState = "open"; },)
    });
}

LocalSession::~LocalSession() = default;

LocalSession::Implementation& LocalSession::implementation()
{
    return *impl_;
}

LocalSession::Implementation const& LocalSession::implementation() const
{
    return *impl_;
}

void LocalSession::startLocalShell()
{
    Log::info("Creating executing engine");
    useTerminals(
        std::make_unique<FrontendSessionManager>(
            std::make_unique<ExecutingTerminalEngine>(ExecutingTerminalEngine::Settings{
                .onProcessChange =
                    [this](Ids::ChannelId const& channelId, std::string const& cmdline)
                {
                    Log::info("Tab title changed for channel '{}'", channelId.value());
                    rename(cmdline);
                    Nui::val::global("contentPanelManager")
                        .call<void>("renameTerminalById", impl_->sessionLayoutId, channelId.value(), cmdline);
                    Nui::globalEventContext.executeActiveEventsImmediately();
                },
            })
        )
    );
    impl_->frontendSessionManager.value()->open(
        [this](EngineOpenResult result, std::string const& info)
        {
            if (reportOpened(result, info))
                showPanels();
        }
    );
    openLocalFilesystem();
}

void LocalSession::showLostSession()
{
    const auto terminalCount =
        impl_->replacesLayout ? std::optional{impl_->restoredTerminals.texts.size()} : std::nullopt;
    useTerminals(
        std::make_unique<FrontendSessionManager>(
            std::make_unique<DisconnectedEngine>(DisconnectedEngine::Settings{
                .engineName = serverEngineNameOf(impl_->engineOptions),
                .terminalCount = terminalCount,
                .onUserInput =
                    [this](std::string const& input)
                {
                    impl_->terminalPanel->onInputWithoutConnection(input);
                },
            }),
            /*eagerAuxEngine=*/true
        )
    );
    impl_->documentTabs.showConnection(Documents::Connection::NotConnected);
    if (!impl_->remoteUsername.empty())
        showServerUser(impl_->remoteUsername);
    restoreExplorer();
    openLocalFilesystem();
    showPanels();
    impl_->resumed.reset();
}

void LocalSession::useTerminals(std::unique_ptr<FrontendSessionManager> manager)
{
    impl_->captureCommandsOf(*manager);
    impl_->frontendSessionManager = std::move(manager);
}

bool LocalSession::reportOpened(EngineOpenResult result, std::string const& info)
{
    const bool success = result == EngineOpenResult::Opened;
    if (impl_->onOpened)
        std::exchange(impl_->onOpened, {})(success, info);
    if (success)
    {
        Log::info("Session opened successfully: {}", info);
        return true;
    }
    // A login the user cancelled closes the session without a word.
    if (result != EngineOpenResult::LoginCancelled)
    {
        impl_->confirmDialog->open({
            .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
            .headerText = language->get("sessionFrontend", "sessionCreationFailedHeader"),
            .text = fmt::format(
                fmt::runtime(language->get("sessionFrontend", "sessionCreationFailedText")), language->translate(info)
            ),
            .buttons = ConfirmDialog::Button::Ok,
            .neverShowAgainId = "sessionCreationFailed",
        });
    }
    closeSelf();
    return false;
}

void LocalSession::showPanels()
{
    // The panels of a session that replaces another one put the focus back where it was.
    if (!impl_->replacesSession)
        impl_->frontendSessionManager.value()->focusFirst();
    impl_->layoutInitializer->initialize();
}

void LocalSession::openLocalFilesystem()
{
    Nui::RpcClient::callWithBackChannel(
        "RpcFilesystem::getHome",
        impl_->lifetime.guarded(
            [this](Nui::val response)
            {
                if (!response.hasOwnProperty("success"))
                {
                    Log::error("Invalid response from RpcFilesystem::getHome");
                    return;
                }
                if (!response["success"].as<bool>())
                {
                    Log::error("Failed to get home directory: {}", response["error"].as<std::string>());
                    return;
                }
                if (!response.hasOwnProperty("path"))
                {
                    Log::error("Invalid response from RpcFilesystem::getHome: missing 'path'");
                    impl_->confirmDialog->open({
                        .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
                        .headerText = language->get("sessionFrontend", "getHomeDirectoryFailed"),
                        .text = language->get("remoteSideModel", "invalidResponseFromBackend"),
                        .buttons = ConfirmDialog::Button::Ok,
                        .neverShowAgainId = "getHomeDirectoryFailed",
                    });
                    return;
                }
                impl_->fileExplorerPanel.showFirstLocalDirectory(response["path"].as<std::string>());
            }
        )
    );
}

void LocalSession::restoreExplorer()
{
    if (impl_->resumed)
        impl_->fileExplorerPanel.restore(impl_->resumed->fileExplorer);
}

void LocalSession::showServerUser(std::string const& user)
{
    impl_->remoteUsername = user;
    impl_->fileExplorerPanel.setRemoteOrigin(serverAddressOf(impl_->engineOptions, user));
}

void LocalSession::rename(std::string const& desired)
{
    *impl_->tabTitle = impl_->disambiguateTitle(this, desired);
}

void LocalSession::releaseServer()
{}

SessionSnapshot LocalSession::handOver(std::function<void()> onEnded)
{
    Log::info("The session '{}' hands over to the next one of its tab", impl_->initialName);
    // The operations on the server end with it, their cards wait in the snapshot for the next connection.
    releaseServer();
    // The answers would go to this session.
    impl_->fileExplorerPanel.closeQuestions();
    impl_->closeMenus();

    const auto terminals = impl_->layoutInitializer->terminalIds();
    SessionSnapshot snapshot{
        .primaryChannelScrollback = impl_->terminalTexts(terminals.server),
        .tabTitle = impl_->tabTitle->value(),
        .fileExplorer = impl_->fileExplorerPanel.captureSnapshot(),
        .remoteUsername = impl_->remoteUsername,
        .sftpWasOpen = impl_->remoteFileSystemIsOpen,
        .tab = impl_->tab,
        .operationQueue = impl_->operationQueue.snapshot(),
        .ejectedLocalShells = impl_->ejectLocalShells(terminals.localShells),
        .fileTracking = impl_->fileTrackingPanel.snapshot(),
        .luminoLayout = impl_->layoutInitializer->getLayout(LayoutPurpose::Snapshot).value_or(nlohmann::json{}),
        .layoutView = impl_->layoutInitializer->view(),
    };

    impl_->inertEverything = true;
    impl_->fileTrackingPanel.deactivate();
    // Before the panels go, a terminal that leaves the page would end its shell.
    impl_->frontendSessionManager.value()->dispose(std::move(onEnded));
    Nui::val::global("contentPanelManager").call<void>("removePanel", impl_->sessionLayoutId);

    snapshot.commandHistoryPanel = std::move(impl_->commandHistoryPanel);
    snapshot.commandSnippetsPanel = std::move(impl_->commandSnippetsPanel);
    return snapshot;
}

void LocalSession::shutdown(std::function<void()> onShutdown)
{
    Log::info("Session shutdown started.");
    impl_->inertEverything = true;
    impl_->closeMenus();
    Nui::globalEventContext.executeActiveEventsImmediately();

    releaseServer();
    impl_->fileTrackingPanel.deactivate();
    const auto cancelLocalOperations = [tab = impl_->tab]()
    {
        Nui::RpcClient::callWithBackChannel("LocalOperationQueue::cancelAllOf", [](Nui::val) {}, tab.value());
    };
    cancelLocalOperations();
    impl_->operationQueue.discardInterrupted();
    impl_->frontendSessionManager.value()->dispose(
        [this, cancelLocalOperations, onShutdown = std::move(onShutdown)]()
        {
            // The server may have started local operations for a synchronization until it was gone.
            cancelLocalOperations();
            Nui::val::global("contentPanelManager").call<void>("removePanel", impl_->sessionLayoutId);
            Log::info("Session shutdown complete.");
            onShutdown();
        }
    );
}

void LocalSession::closeSelf()
{
    if (impl_->closeSelf)
        impl_->closeSelf(this);
}

void LocalSession::requestClose()
{
    if (!impl_->requestClose)
        return closeSelf();
    impl_->requestClose(this);
}

void LocalSession::reconnect()
{
    if (!impl_->connectionLossOverlay || impl_->connectionLossOverlay->isReconnectCycleActive())
        return Log::warn("The session is not reconnected, it has its server or tries to reach it already");
    if (impl_->requestReconnect)
        impl_->requestReconnect(this);
}

void LocalSession::showConnectionLoss()
{
    if (impl_->connectionLossOverlay)
        impl_->connectionLossOverlay->show();
}

void LocalSession::startReconnectUi()
{
    if (!impl_->connectionLossOverlay)
        return;
    impl_->connectionLossOverlay->startReconnectUi();
    impl_->documentTabs.showConnection(Documents::Connection::Reconnecting);
}

void LocalSession::stopReconnectUi()
{
    if (!impl_->connectionLossOverlay)
        return;
    impl_->connectionLossOverlay->stopReconnectUi();
    impl_->documentTabs.showConnection(Documents::Connection::NotConnected);
}

void LocalSession::setReconnectUiAttempt(int attempt)
{
    if (impl_->connectionLossOverlay)
        impl_->connectionLossOverlay->setReconnectUiAttempt(attempt);
}

void LocalSession::setReconnectUiCountdown(int seconds)
{
    if (impl_->connectionLossOverlay)
        impl_->connectionLossOverlay->setReconnectUiCountdown(seconds);
}

std::string LocalSession::name() const
{
    return impl_->initialName;
}

std::string LocalSession::layoutId() const
{
    return impl_->sessionLayoutId;
}

std::weak_ptr<Nui::Observed<std::string>> LocalSession::tabTitle() const
{
    return impl_->tabTitle;
}

int LocalSession::tabId() const
{
    return impl_->tabId;
}

void LocalSession::visible(bool value)
{
    impl_->isVisible = value;
    Nui::globalEventContext.executeActiveEventsImmediately();
    if (value)
        impl_->frontendSessionManager.value()->focusFirst();
}

bool LocalSession::visible() const
{
    return impl_->isVisible.value();
}

std::optional<Ids::SessionId> LocalSession::remoteSessionId() const
{
    return std::nullopt;
}

std::optional<LocalSession::LoginUser> LocalSession::loginUser() const
{
    if (auto const* ssh = std::get_if<Persistence::SshSessionOptions>(&impl_->engineOptions.engine))
        return LoginUser{ssh->loginUser()};
    if (auto const* ftp = std::get_if<Persistence::FtpSessionOptions>(&impl_->engineOptions.engine))
        return LoginUser{ftp->loginUser()};
    return std::nullopt;
}

std::optional<std::string> LocalSession::persistenceName() const
{
    return impl_->persistenceName;
}

Persistence::SessionOptions const& LocalSession::engineOptions() const
{
    return impl_->engineOptions;
}

std::optional<nlohmann::json> LocalSession::getLayout() const
{
    return impl_->layoutInitializer->getLayout(LayoutPurpose::Saved);
}

void LocalSession::showDocument(Ids::DocumentId const& id)
{
    impl_->documentTabs.show(id);
}

bool LocalSession::hasSide(NuiFileExplorer::SideId const& side)
{
    return impl_->fileExplorerPanel.fileGrid().findSide(side) != nullptr;
}

void LocalSession::onDrop(
    NuiFileExplorer::SideId const& targetSide,
    std::vector<SharedData::DroppedItem> entries,
    std::optional<std::string> const& subdir,
    NuiFileExplorer::DropAction suggested
)
{
    impl_->fileExplorerPanel.onDrop(targetSide, std::move(entries), subdir, suggested);
}

Nui::ElementRenderer LocalSession::dialogs()
{
    return impl_->connectionLossOverlay ? (*impl_->connectionLossOverlay)() : Nui::nil();
}

Nui::ElementRenderer LocalSession::operator()()
{
    using namespace Nui;
    using namespace Nui::Elements;
    using namespace Nui::Attributes;
    using Nui::Elements::div; // because of the global div.

    // clang-format off
    return div{
        TEST_ID("session")
        // The same for every session of a tab, a test sees one session that loses its server and gets it back.
        TEST_ATTRIBUTE("session-id", impl_->tab.value())
        TEST_ATTRIBUTE("name", impl_->initialName)
        TEST_ATTRIBUTE("title", *impl_->tabTitle)
        TEST_ATTRIBUTE("selected", impl_->isVisible)
        TEST_ATTRIBUTE("state", impl_->openState)
        TEST_ATTRIBUTE("connection-lost", impl_->lostServer)
        class_ = observe(impl_->isVisible).generate([this]() {
            return classes("terminal-session", impl_->isVisible.value() ? "terminal-session-visible" : "terminal-session-hidden");
        }),
        !(reference = [this](std::weak_ptr<Nui::Dom::BasicElement>&& elem) {
            try {
                impl_->layoutInitializer->attachLayoutHost(std::move(elem));
            } catch (const std::exception& e) {
                Log::error("Error while initializing layout in layout host: {}", e.what());
            }
        }),
        "inert"_attr = observe(impl_->inertEverything).generate([this]() -> std::optional<std::string> {
            return impl_->inertEverything.value() ? std::optional<std::string>{"true"} : std::nullopt;
        })
    }(
        impl_->layoutInitializer->tabAddMenuRenderer(),
        dialogs()
    );
    // clang-format on
}
