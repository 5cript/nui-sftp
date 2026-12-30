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
#include <frontend/session_components/command_history_panel.hpp>
#include <frontend/session_components/command_snippets_panel.hpp>
#include <frontend/session_components/operation_queue.hpp>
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
#include <ranges>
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
}

LocalSession::Implementation::Implementation(Params params, Kind kind)
    : workspace{params.workspace}
    , confirmDialog{workspace->services().confirmDialog}
    , kind{kind}
    , replacesSession{params.resumeFromSnapshot.has_value()}
    , sessionLayoutId{Nui::val::global("generateId")().as<std::string>()}
    , engineOptions{std::move(params.sessionOptions)}
    , parts{
          .documentTabs = DocumentTabs{DocumentTabs::Params{
              .store = workspace->services().documentStore,
              .confirmDialog = confirmDialog,
              .inputDialog = workspace->services().newItemAskDialog,
              .sessionLayoutId = this->sessionLayoutId,
              .owner = workspace->tabId(),
              .mayAsk =
                  [workspace = params.workspace]()
              {
                  return workspace->mayAsk();
              },
              .onMoved =
                  [this](Documents::Origin const& origin)
              {
                  showSavedAs(origin);
              },
          }},
          .fileExplorerPanel = FileExplorerPanel{FileExplorerPanel::Params{
              .stateHolder = workspace->services().stateHolder,
              .events = workspace->services().events,
              .confirmDialog = confirmDialog,
              .inputDialog = workspace->services().newItemAskDialog,
              .filePropertyDialog = workspace->services().filePropertyDialog,
              .archiveTransferDialog = workspace->services().archiveTransferDialog,
              .persistenceSessionName = workspace->persistenceName(),
              .uiOptions = params.uiOptions,
              .engineOptions = this->engineOptions,
              .isDisconnected = kind == Kind::LostServer,
          }},
          .sessionOptions = SessionOptions{
              workspace->services().stateHolder,
              workspace->services().events,
              workspace->persistenceName(),
              this->sessionLayoutId,
              confirmDialog
          },
          .fileTrackingPanel = FileTrackingPanel{FileTrackingPanel::Params{
              .confirmDialog = confirmDialog,
              .sessionLayoutId = this->sessionLayoutId,
          }},
      }
    , onOpened{std::move(params.onOpened)}
{
    // The Implementation outlives every mounted panel and never moves.
    const auto run = [this](std::string const& command, bool execute)
    {
        runInTerminal(command, execute);
    };
    workspace->commandHistoryPanel().useTerminal(run, kind == Kind::LostServer);
    workspace->commandSnippetsPanel().useTerminal(run, kind == Kind::LostServer);

    parts.fileExplorerPanel.configureLocalSides(
        [this](LocalSideModel& side)
        {
            side.setDocumentTabs(&parts.documentTabs);
        }
    );
    parts.fileTrackingPanel.setDocumentActions(
        [this](Ids::DocumentId const& documentId)
        {
            parts.documentTabs.show(documentId);
        },
        [this](Ids::DocumentId const& documentId)
        {
            parts.documentTabs.requestClose(documentId.value());
        }
    );
    if (auto* const documentStore = workspace->services().documentStore)
        wireBackups(*documentStore);

    parts.fileExplorerPanel.setup();
    // Local operations need no connection, their cards show in this queue from the start.
    parts.fileExplorerPanel.configureLocalSides(
        [this](LocalSideModel& side)
        {
            side.operationQueue(&workspace->operationQueue());
        }
    );

    if (params.resumeFromSnapshot)
        takeOver(*std::move(params.resumeFromSnapshot));
}

void LocalSession::Implementation::takeOver(SessionSnapshot snapshot)
{
    auto& [documentTabs, fileExplorer, terminals, fileTracking, layout] = snapshot;
    parts.documentTabs.showSnapshot(std::move(documentTabs));
    restoredExplorer = std::move(fileExplorer);
    restoredTerminals = {
        .texts = {terminals.serverTexts.begin(), terminals.serverTexts.end()},
        .localShells = std::move(terminals.localShells),
    };
    parts.fileTrackingPanel.showSnapshot(fileTracking);
    restoredLayout = std::move(layout);
}

void LocalSession::Implementation::checkDecisions(Parts& parts, SessionSnapshot& snapshot)
{
    using namespace SessionParts;
    [[maybe_unused]] auto& [documentTabs, fileExplorer, options, fileTracking, terminals, layout, lossOverlay] = parts;
    [[maybe_unused]] auto& [documentsSaved, explorerSaved, terminalsSaved, trackingSaved, layoutSaved] =
        snapshot;
    static_assert(
        everyPartDecides(
            List<
                UnwrappedType<decltype(documentTabs)>,
                UnwrappedType<decltype(fileExplorer)>,
                UnwrappedType<decltype(options)>,
                UnwrappedType<decltype(fileTracking)>,
                UnwrappedType<decltype(terminals)>,
                UnwrappedType<decltype(layout)>,
                UnwrappedType<decltype(lossOverlay)>>{},
            List<
                decltype(documentsSaved),
                decltype(explorerSaved),
                decltype(terminalsSaved),
                decltype(trackingSaved),
                decltype(layoutSaved)>{}
        ),
        "SessionSnapshot needs one field for each part that names a Snapshot."
    );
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
            parts.fileExplorerPanel.refreshSidesShowing(SideOrigin::Local, std::filesystem::path{folder->toUtf8()});
        return;
    }
    auto const& remote = std::get<Documents::RemoteOrigin>(origin);
    const auto folder = remote.path.parent();
    if (folder)
        parts.fileExplorerPanel.refreshSidesShowing(SideOrigin::Remote, std::filesystem::path{folder->value()});
    // A link may end in another folder.
    if (const auto targetFolder = remote.savedTo.parent(); targetFolder && targetFolder != folder)
        parts.fileExplorerPanel.refreshSidesShowing(SideOrigin::Remote, std::filesystem::path{targetFolder->value()});
}

void LocalSession::Implementation::wireBackups(Documents::DocumentStore& store)
{
    parts.fileTrackingPanel.setBackupActions({
        .canOpen =
            [this](SharedData::DocumentBackup const& backup)
        {
            return parts.documentTabs.canOpenBackup(backup);
        },
        .open =
            [this](SharedData::DocumentBackup const& backup)
        {
            parts.documentTabs.openBackup(backup);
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
                parts.fileTrackingPanel.showBackups(backups);
                Nui::globalEventContext.executeActiveEventsImmediately();
            }
        )
    );
    parts.fileTrackingPanel.showBackups(store.backups().value());
}

void LocalSession::Implementation::captureCommandsOf(FrontendSessionManager& manager)
{
    const auto captureMode =
        engineOptions.historyOptions.value().captureMode.value_or(Persistence::HistoryCaptureMode::smart);
    manager.setCaptureMode(captureMode);

    auto* const commandStoreClient = workspace->services().commandStoreClient;
    if (captureMode == Persistence::HistoryCaptureMode::off || !commandStoreClient)
        return;

    manager.setOnCommandExecuted(
        [commandStoreClient, host = makeHostLabel(engineOptions)](
            Ids::ChannelId const&, std::optional<std::string> const& localShell, std::string const& command
        )
        {
            commandStoreClient->recordExecution(localShell.value_or(host), command);
        }
    );
}

void LocalSession::Implementation::closeMenus()
{
    parts.fileExplorerPanel.closeMenus();
    workspace->operationQueue().closeMenus();
    parts.layoutInitializer->closeMenus();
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
        auto const* const meta = parts.terminalPanel->findLocalShellMeta(ejected.processId);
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
    parts.terminalPanel->clearLocalShellMeta();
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
        impl_->parts.connectionLossOverlay = std::make_unique<ConnectionLossOverlay>(ConnectionLossOverlay::Params{
            .sessionLayoutId = impl_->sessionLayoutId,
            .onReconnectClicked =
                [this]()
            {
                workspace().reconnect();
            },
            .onReconnectNowClicked =
                [this]()
            {
                workspace().reconnectNow();
            },
            .onReconnectCancelClicked =
                [this]()
            {
                workspace().cancelReconnect();
            },
        });
    }

    impl_->parts.terminalPanel = std::make_unique<TerminalPanel>(TerminalPanel::Params{
        .stateHolder = workspace().services().stateHolder,
        .confirmDialog = impl_->confirmDialog,
        .frontendSessionManager = &impl_->frontendSessionManager,
        .engineOptions = &impl_->engineOptions,
        .sessionLayoutId = impl_->sessionLayoutId,
        .lostConnectionText = isDisconnected
            ? std::string{language->get("sessionFrontend", "connectionLostTerminalMessage")}
            : std::string{},
        .savedContents = isDisconnected ? withoutEmpty(
                                               {impl_->restoredTerminals.texts.begin(),
                                                   impl_->restoredTerminals.texts.end()}
                                           )
                                         : std::vector<std::string>{},
        .onReconnectRequested =
            [this]()
        {
            workspace().reconnect();
        },
        .onCloseSelfRequested =
            [this]()
        {
            workspace().requestClose();
        },
    });

    impl_->parts.layoutInitializer = std::make_unique<SessionLayoutInitializer>(SessionLayoutInitializer::Params{
        .stateHolder = workspace().services().stateHolder,
        .confirmDialog = impl_->confirmDialog,
        .sessionLayoutId = impl_->sessionLayoutId,
        .layoutName = workspace().layoutName(),
        .engineOptions = &impl_->engineOptions,
        .frontendSessionManager = &impl_->frontendSessionManager,
        .isDisconnected = isDisconnected,
        .terminalPanel = impl_->parts.terminalPanel.get(),
        .fileExplorerPanel = &impl_->parts.fileExplorerPanel,
        .operationQueue = &workspace().operationQueue(),
        .fileTrackingPanel = &impl_->parts.fileTrackingPanel,
        .sessionOptions = &impl_->parts.sessionOptions,
        .commandHistoryPanel = &workspace().commandHistoryPanel(),
        .commandSnippetsPanel = &workspace().commandSnippetsPanel(),
        .documentTabs = &impl_->parts.documentTabs,
        .restoredTerminals = &impl_->restoredTerminals,
        .restoredLayout = impl_->restoredLayout,
        .onLayoutCreationFailed =
            [this]()
        {
            workspace().closeSelf();
        },
        TEST_ONLY(.onLayoutAdded = [this]() { impl_->openState = "open"; },)
    });
}

LocalSession::~LocalSession() = default;

Workspace& LocalSession::workspace()
{
    return *impl_->workspace;
}

Workspace const& LocalSession::workspace() const
{
    return *impl_->workspace;
}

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
                    workspace().rename(cmdline);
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
        impl_->restoredLayout.layout ? std::optional{impl_->restoredTerminals.texts.size()} : std::nullopt;
    useTerminals(
        std::make_unique<FrontendSessionManager>(
            std::make_unique<DisconnectedEngine>(DisconnectedEngine::Settings{
                .engineName = serverEngineNameOf(impl_->engineOptions),
                .terminalCount = terminalCount,
                .onUserInput =
                    [this](std::string const& input)
                {
                    impl_->parts.terminalPanel->onInputWithoutConnection(input);
                },
            }),
            /*eagerAuxEngine=*/true
        )
    );
    impl_->parts.documentTabs.showConnection(Documents::Connection::NotConnected);
    if (auto const& user = workspace().knownServer().user; !user.empty())
        showServerUser(user);
    restoreExplorer();
    openLocalFilesystem();
    showPanels();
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
    workspace().closeSelf();
    return false;
}

void LocalSession::showPanels()
{
    // The panels of a session that replaces another one put the focus back where it was.
    if (!impl_->replacesSession)
        impl_->frontendSessionManager.value()->focusFirst();
    impl_->parts.layoutInitializer->initialize();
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
                impl_->parts.fileExplorerPanel.showFirstDirectory(
                    SideOrigin::Local, response["path"].as<std::string>()
                );
            }
        )
    );
}

void LocalSession::restoreExplorer()
{
    if (const auto explorer = std::exchange(impl_->restoredExplorer, std::nullopt))
        impl_->parts.fileExplorerPanel.restore(*explorer);
}

void LocalSession::showServerUser(std::string const& user)
{
    workspace().knownServer().user = user;
    impl_->parts.fileExplorerPanel.setRemoteOrigin(serverAddressOf(impl_->engineOptions, user));
}

void LocalSession::releaseServer()
{}

void LocalSession::closePopups()
{
    // The answers would go to this session.
    impl_->parts.fileExplorerPanel.closeQuestions();
    impl_->closeMenus();
}

void LocalSession::end(std::function<void()> onEnded)
{
    impl_->inertEverything = true;
    Nui::globalEventContext.executeActiveEventsImmediately();
    // The operations on the server end with it, their cards wait for the next connection.
    releaseServer();
    impl_->frontendSessionManager.value()->dispose(std::move(onEnded));
}

SessionSnapshot LocalSession::handOver(std::function<void()> onEnded)
{
    Log::info("The session '{}' hands over to the next one", workspace().name());
    closePopups();
    impl_->parts.terminalPanel->closeEndedLocalShells();

    const auto terminals = impl_->parts.layoutInitializer->terminalIds();
    SessionSnapshot snapshot{
        .documentTabs = impl_->parts.documentTabs.snapshot(),
        .fileExplorer = impl_->parts.fileExplorerPanel.captureSnapshot(),
        .terminals =
            {
                .serverTexts = terminals.server |
                    std::views::transform(
                        [this](Ids::TerminalId const& id)
                        {
                            return impl_->parts.terminalPanel->textOf(id);
                        }
                    ) |
                    std::ranges::to<std::vector>(),
                .localShells = impl_->ejectLocalShells(terminals.localShells),
            },
        .fileTracking = impl_->parts.fileTrackingPanel.snapshot(),
        .layout = impl_->parts.layoutInitializer->snapshot(),
    };

    // Before the panels go, a terminal that leaves the page would end its shell.
    end(std::move(onEnded));
    Nui::val::global("contentPanelManager").call<void>("removePanel", impl_->sessionLayoutId);
    return snapshot;
}

void LocalSession::shutdown(std::function<void()> onShutdown)
{
    Log::info("Session shutdown started.");
    closePopups();
    end(
        [this, onShutdown = std::move(onShutdown)]()
        {
            Nui::val::global("contentPanelManager").call<void>("removePanel", impl_->sessionLayoutId);
            Log::info("Session shutdown complete.");
            onShutdown();
        }
    );
}

void LocalSession::showConnectionLoss()
{
    if (impl_->parts.connectionLossOverlay)
        impl_->parts.connectionLossOverlay->show();
}

void LocalSession::startReconnectUi()
{
    if (!impl_->parts.connectionLossOverlay)
        return;
    impl_->parts.connectionLossOverlay->startReconnectUi();
    impl_->parts.documentTabs.showConnection(Documents::Connection::Reconnecting);
}

void LocalSession::stopReconnectUi()
{
    if (!impl_->parts.connectionLossOverlay)
        return;
    impl_->parts.connectionLossOverlay->stopReconnectUi();
    impl_->parts.documentTabs.showConnection(Documents::Connection::NotConnected);
}

void LocalSession::showReconnectAttempt(int attempt, std::chrono::seconds wait)
{
    if (!impl_->parts.connectionLossOverlay)
        return;
    impl_->parts.connectionLossOverlay->setReconnectUiAttempt(attempt);
    impl_->parts.connectionLossOverlay->setReconnectUiCountdown(static_cast<int>(wait.count()));
}

std::string LocalSession::layoutId() const
{
    return impl_->sessionLayoutId;
}

void LocalSession::focusTerminal()
{
    impl_->frontendSessionManager.value()->focusFirst();
}

void LocalSession::refreshShownSides(SideOrigin origin)
{
    impl_->parts.fileExplorerPanel.refreshShownSides(origin);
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

Persistence::SessionOptions const& LocalSession::engineOptions() const
{
    return impl_->engineOptions;
}

std::optional<nlohmann::json> LocalSession::getLayout() const
{
    return impl_->parts.layoutInitializer->getLayout(LayoutPurpose::Saved);
}

void LocalSession::showDocument(Ids::DocumentId const& id)
{
    impl_->parts.documentTabs.show(id);
}

bool LocalSession::hasSide(NuiFileExplorer::SideId const& side)
{
    return impl_->parts.fileExplorerPanel.fileGrid().findSide(side) != nullptr;
}

void LocalSession::onDrop(
    NuiFileExplorer::SideId const& targetSide,
    std::vector<SharedData::DroppedItem> entries,
    std::optional<std::string> const& subdir,
    NuiFileExplorer::DropAction suggested
)
{
    impl_->parts.fileExplorerPanel.onDrop(targetSide, std::move(entries), subdir, suggested);
}

Nui::ElementRenderer LocalSession::dialogs()
{
    return impl_->parts.connectionLossOverlay ? (*impl_->parts.connectionLossOverlay)() : Nui::nil();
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
        // The same for every session of a workspace, a test sees one session that loses its server and gets it back.
        TEST_ATTRIBUTE("session-id", workspace().id().value())
        TEST_ATTRIBUTE("name", workspace().name())
        TEST_ATTRIBUTE("title", workspace().title())
        TEST_ATTRIBUTE("selected", workspace().isVisible())
        TEST_ATTRIBUTE("state", impl_->openState)
        TEST_ATTRIBUTE("connection-lost", impl_->lostServer)
        class_ = observe(workspace().isVisible()).generate([this]() {
            return classes("terminal-session", workspace().isVisible().value() ? "terminal-session-visible" : "terminal-session-hidden");
        }),
        !(reference = [this](std::weak_ptr<Nui::Dom::BasicElement>&& elem) {
            try {
                impl_->parts.layoutInitializer->attachLayoutHost(std::move(elem));
            } catch (const std::exception& e) {
                Log::error("Error while initializing layout in layout host: {}", e.what());
            }
        }),
        "inert"_attr = observe(impl_->inertEverything).generate([this]() -> std::optional<std::string> {
            return impl_->inertEverything.value() ? std::optional<std::string>{"true"} : std::nullopt;
        })
    }(
        impl_->parts.layoutInitializer->tabAddMenuRenderer(),
        dialogs()
    );
    // clang-format on
}
