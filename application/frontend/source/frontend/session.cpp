#include <frontend/session.hpp>
#include <frontend/local_session/local_session_implementation.hpp>
#include <frontend/dialog/confirm_dialog.hpp>
#include <frontend/documents/document_store.hpp>
#include <frontend/file_explorer/remote_side_model.hpp>
#include <frontend/proto_session.hpp>
#include <frontend/server_options.hpp>
#include <frontend/session_components/remote_operation_queue.hpp>
#include <frontend/sync_dialog/backend_sync_provider.hpp>
#include <frontend/sync_dialog/sync_dialog.hpp>
#include <frontend/sync_dialog/sync_progress_dialog.hpp>
#include <frontend/terminal/file_engine.hpp>
#include <frontend/terminal/remote_engine_factory.hpp>
#include <log/log.hpp>
#include <utility/language.hpp>
#include <utility/lifetime_token.hpp>

#include <fmt/format.h>

#include <nui/event_system/event_context.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/rpc_client.hpp>

#include <filesystem>
#include <utility>
#include <variant>
#include <vector>

namespace
{
    /**
     * @brief The user an FTP session logs in as, "anonymous" for a user without a name.
     */
    std::string ftpUserName(Persistence::FtpSessionOptions const& options)
    {
        const auto name = options.loginUser().name;
        if (!name || name->empty())
            return "anonymous";
        return *name;
    }

    /**
     * @brief The server remote documents of the session are opened through, as @p user, nothing for a session
     *        without one.
     */
    std::optional<DocumentTabs::RemoteBinding> remoteBindingOf(
        Persistence::SessionOptions const& options,
        Ids::SessionId const& sessionId,
        std::string const& user
    )
    {
        if (auto const* ssh = std::get_if<Persistence::SshSessionOptions>(&options.engine))
        {
            return DocumentTabs::RemoteBinding{
                .sessionId = sessionId,
                .server = {
                    .protocol = Documents::RemoteProtocol::Sftp,
                    .host = ssh->host,
                    .port = ssh->port.value_or(22),
                    .user = user
                },
            };
        }
        if (auto const* ftp = std::get_if<Persistence::FtpSessionOptions>(&options.engine))
        {
            return DocumentTabs::RemoteBinding{
                .sessionId = sessionId,
                .server = {
                    .protocol = Documents::RemoteProtocol::Ftp,
                    .host = ftp->host,
                    .port = ftp->effectivePort(),
                    .user = user,
                    .fileNameCharacterSet = ftp->fileNameCharacterSet,
                },
            };
        }
        return std::nullopt;
    }

    /**
     * @brief Whether the remote file system opens with the session. Always for FTP, which has nothing else.
     */
    bool opensFileSystemByDefault(Persistence::SessionOptions const& options)
    {
        if (auto const* ssh = std::get_if<Persistence::SshSessionOptions>(&options.engine))
            return ssh->openSftpByDefault;
        return std::holds_alternative<Persistence::FtpSessionOptions>(options.engine);
    }
}

/**
 * @brief What a session has only while it is connected. All of it goes with the connection: the compiler does not ask
 *        here what becomes of its state, as it does for LocalSession::Implementation::Parts. State that has to survive
 *        a lost connection belongs into the Workspace.
 */
struct Session::ServerSide
{
    LocalSession::Implementation* local;
    /** @brief The operations on the server, once its file system is open. */
    std::unique_ptr<RemoteOperationQueue> remoteOperations{};
    SyncDialog syncDialog;
    SyncProgressDialog syncProgressDialog{};
    /** @brief The directories of the last synchronization, for its Recompare. */
    std::filesystem::path lastSyncLocalPath{};
    std::filesystem::path lastSyncRemotePath{};
    bool isLost{false};
    /** @brief Whether the last attempt to open the file system failed. */
    bool fileSystemFailed{false};

    explicit ServerSide(LocalSession::Implementation& local)
        : local{&local}
        , syncDialog{local.confirmDialog, &local.workspace->operationQueue()}
    {
        syncDialog.setOnRecompareRequested(
            [this](SyncDialog::RecompareRequest request)
            {
                if (lastSyncLocalPath.empty() || lastSyncRemotePath.empty())
                    return;
                startSyncFlow(lastSyncLocalPath, lastSyncRemotePath, request.scan, request.diffOptions);
            }
        );
        // Every synchronization scans and compares with the settings the dialog shows.
        local.parts.fileExplorerPanel.setOnSynchronize(
            [this](std::filesystem::path localPath, std::filesystem::path remotePath)
            {
                const auto settings = syncDialog.currentSettings();
                startSyncFlow(std::move(localPath), std::move(remotePath), settings.scan, settings.diffOptions);
            }
        );
        local.parts.fileTrackingPanel.setRevealOnServer(
            [this](Paths::RemotePath const& path)
            {
                revealOnServer(path);
            }
        );
    }

    void revealOnServer(Paths::RemotePath const& path)
    {
        auto* const side = local->parts.fileExplorerPanel.revealSide(SideOrigin::Remote);
        if (side == nullptr)
            return;
        Nui::val::global("contentPanelManager").call<bool>("activateFileExplorer", local->sessionLayoutId);
        const auto parent = path.parent();
        const auto name = path.filename();
        if (!parent || !name)
            return side->path(path.value());
        side->navigateAndSelect(parent->value(), name->value());
    }

    /**
     * @brief Takes back everything the panels of the session got from here, before the connection goes.
     */
    void detach()
    {
        local->parts.fileExplorerPanel.setOnSynchronize({});
        local->parts.fileExplorerPanel.useServer({});
        local->parts.fileExplorerPanel.withdrawServerOffer();
        local->parts.fileTrackingPanel.setRevealOnServer({});
        local->parts.fileTrackingPanel.deactivate();
        local->parts.documentTabs.unbindRemote();
        lifetime.renew();
        if (remoteOperations)
            remoteOperations->disconnect();
    }

    /**
     * @brief Runs one scan-and-diff flow: replaces any existing provider, drives
     *        the progress dialog through Listing → Comparing, then opens the
     *        sync dialog with the resulting summary.
     *
     *        Callers:
     *         - file-explorer "synchronize" click (initial open), and
     *         - sync-dialog "recompare" click (uses the cached paths).
     */
    void startSyncFlow(
        std::filesystem::path localPath,
        std::filesystem::path remotePath,
        SyncDialog::ScanSettings scan,
        SharedData::Sync::DiffOptions initialDiffOptions
    )
    {
        lastSyncLocalPath = localPath;
        lastSyncRemotePath = remotePath;

        // The progress dialog holds the provider while it scans and compares, then hands it to the sync dialog.
        syncProgressDialog.open(
            std::make_shared<BackendSyncProvider>(remoteOperations.get()),
            localPath,
            remotePath,
            scan.respectIgnoreFiles,
            scan.recursive,
            scan.ignoreHidden,
            initialDiffOptions,
            [this, localPath, remotePath, scan](
                std::shared_ptr<BackendSyncProvider> provider, SharedData::Sync::DiffSnapshot snapshot
            )
            {
                syncDialog.open(std::move(provider), std::move(snapshot), localPath, remotePath, scan);
                Nui::globalEventContext.executeActiveEventsImmediately();
            }
        );
        Nui::globalEventContext.executeActiveEventsImmediately();
    }

    /**
     * @brief Tells the user that the server @p host cannot check what an upload would replace, unless they asked
     *        never to be told again.
     */
    void announceUncheckedUploads(std::string const& host)
    {
        const auto consequence = [](std::string const& what, std::string const& why)
        {
            return ConfirmDialog::OpenOptions::ListElement{.text = fmt::format("{}: {}", what, why)};
        };
        local->confirmDialog->open({
            .styleVariant = ScriptNuiComponents::StyleVariant::Warning,
            .headerText = language->get("uploadDestinationCheck", "noticeHeader"),
            .text = fmt::format(fmt::runtime(language->get("uploadDestinationCheck", "noticeText")), host),
            .buttons = ConfirmDialog::Button::Ok,
            .listItems =
                {
                    consequence(
                        language->get("uploadDestinationCheck", "normalUploads"),
                        language->get("uploadDestinationCheck", "normalUploadsDescription")
                    ),
                    consequence(
                        language->get("uploadDestinationCheck", "unsafeFastUploads"),
                        language->get("uploadDestinationCheck", "unsafeFastUploadsDescription")
                    ),
                    consequence(
                        language->get("uploadDestinationCheck", "fileTrackingUploads"),
                        language->get("uploadDestinationCheck", "fileTrackingUploadsDescription")
                    ),
                },
            .neverShowAgainId = "uploadDestinationCheck",
        });
    }

    /**
     * @brief Asks whether the server of an FTP session can check what an upload would replace, marks the remote side
     *        when it cannot and tells the user when @p announce is set.
     */
    void checkUploadDestinations(FileEngine& fileEngine, bool announce)
    {
        fileEngine.capabilities(lifetime.guarded(
            [this, announce](std::optional<FileEngine::Capabilities> const& capabilities, std::string const& info)
            {
                if (!capabilities)
                {
                    Log::warn("Could not ask the server whether it can check upload destinations: {}", info);
                    return;
                }
                const bool uploadsNeedUnsafeFastMode = !capabilities->probeEntries;
                local->parts.fileExplorerPanel.setUploadsNeedUnsafeFastMode(uploadsNeedUnsafeFastMode);
                auto const* ftp = std::get_if<Persistence::FtpSessionOptions>(&local->engineOptions.engine);
                if (uploadsNeedUnsafeFastMode && announce && ftp)
                    announceUncheckedUploads(ftp->host);
                Nui::globalEventContext.executeActiveEventsImmediately();
            }
        ));
    }

    /**
     * @brief Lets the remote sides move items within the server once its file system is open, and copy them when the
     *        server can do that itself.
     */
    void allowMovesWithinServer(std::shared_ptr<FileEngine> const& fileEngine)
    {
        fileEngine->whenOpen(lifetime.guarded(
            [this, fileEngine = std::weak_ptr{fileEngine}](bool opened)
            {
                const auto engine = fileEngine.lock();
                if (!opened || !engine)
                    return;
                local->parts.fileExplorerPanel.configureRemoteSides(&RemoteSideModel::awaitCapabilities);
                askForCopies(*engine);
            }
        ));
    }

    /**
     * @brief Asks whether the server can copy files itself, and again after the next listing when nobody answers.
     */
    void askForCopies(FileEngine& fileEngine)
    {
        fileEngine.capabilities(lifetime.guarded(
            [this](std::optional<FileEngine::Capabilities> const& capabilities, std::string const& info)
            {
                auto& panel = local->parts.fileExplorerPanel;
                if (capabilities)
                {
                    return panel.configureRemoteSides(
                        [canCopy = capabilities->serverSideCopy](RemoteSideModel& side)
                        {
                            side.allowMoves(canCopy);
                        }
                    );
                }
                Log::warn("Could not ask the server whether it can copy files: {}", info);
                panel.configureRemoteSides(
                    [askAgain = lifetime.guarded(
                         [this]()
                         {
                             if (remoteOperations)
                                 askForCopies(*remoteOperations->fileEngine());
                         }
                     )](RemoteSideModel& side)
                    {
                        side.retryCapabilities(askAgain);
                    }
                );
            }
        ));
    }

    /** @brief Drops the replies of the backend that arrive after this session is gone. Last, so it goes first. */
    Utility::LifetimeToken lifetime{};
};

Session::Session(Params params)
    : LocalSession{std::move(params), ForServer{}}
    , server_{std::make_unique<ServerSide>(implementation())}
{
    auto engine = makeRemoteTerminalEngine(
        implementation().engineOptions,
        workspace().id(),
        [this]()
        {
            onConnectionLoss();
        }
    );
    if (!engine)
    {
        Log::error("A session on a server was to open with the options of a local one");
        return;
    }

    Log::info("Creating {} engine", engine->engineName());
    useTerminals(std::make_unique<FrontendSessionManager>(std::move(engine), /*eagerAuxEngine=*/true));
    implementation().frontendSessionManager.value()->open(
        [this](EngineOpenResult result, std::string const& info)
        {
            if (reportOpened(result, info))
                onConnected();
        }
    );
}

namespace
{
    LocalSession::Params withOptionsOf(ProtoSession& proto, LocalSession::Params params)
    {
        params.sessionOptions = proto.takeSessionOptions();
        params.uiOptions = proto.takeUiOptions();
        return params;
    }
}

Session::Session(Params params, std::unique_ptr<ProtoSession> proto)
    : LocalSession{withOptionsOf(*proto, std::move(params)), ForServer{}}
    , server_{std::make_unique<ServerSide>(implementation())}
{
    // The proto only opened the connection, every terminal is made here.
    useTerminals(proto->takeFrontendSessionManager());
    if (auto* const remoteSession = implementation().frontendSessionManager.value()->engine().remoteSession())
    {
        remoteSession->setOnConnectionLoss(
            [this]()
            {
                onConnectionLoss();
            }
        );
    }
    if (reportOpened(EngineOpenResult::Opened, "with the connection that came back"))
        onConnected();
}

Session::~Session() = default;

std::optional<Ids::SessionId> Session::remoteSessionId() const
{
    auto* const manager = implementation().frontendSessionManager.value().get();
    auto* const remoteSession = manager ? manager->engine().remoteSession() : nullptr;
    if (remoteSession == nullptr)
        return std::nullopt;
    return remoteSession->sessionId();
}

void Session::onConnected()
{
    auto& local = implementation();
    if (const auto user = workspace().knownServer().user; !user.empty())
    {
        enterServer(user);
    }
    else if (auto const* const ftp = std::get_if<Persistence::FtpSessionOptions>(&local.engineOptions.engine))
    {
        enterServer(ftpUserName(*ftp));
    }
    else if (auto const* const ssh = std::get_if<Persistence::SshSessionOptions>(&local.engineOptions.engine))
    {
        // Without a name in the options the login uses the one of the user of this machine.
        Nui::RpcClient::callWithBackChannel(
            "RpcSystem::getUsername",
            server_->lifetime.guarded(
                [this, ssh](Nui::val response)
                {
                    std::string username = "errorName";
                    if (response.hasOwnProperty("username"))
                        username = response["username"].as<std::string>();
                    enterServer(ssh->loginUser().name.value_or(username));
                }
            )
        );
    }
    showPanels();
}

void Session::enterServer(std::string const& user)
{
    auto& local = implementation();
    // A session that lost its server before it knew its user never showed the server.
    const bool isResumed = local.replacesSession && !workspace().knownServer().user.empty();
    workspace().rename(serverAddressOf(local.engineOptions, user));
    showServerUser(user);
    if (isResumed ? workspace().knownServer().fileSystemIsOpen : opensFileSystemByDefault(local.engineOptions))
        openFileSystem(user, isResumed);
    else
        offerFileSystem(user);
    openLocalFilesystem();
    restoreExplorer();
    if (isResumed && server_->remoteOperations)
        server_->remoteOperations->resumeInterrupted();
}

void Session::openFileSystem(std::string const& user, bool isResumed)
{
    auto& local = implementation();
    auto* const remoteSession = local.frontendSessionManager.value()->engine().remoteSession();
    if (!remoteSession)
        return Log::error("The engine of a session on a server has no connection");

    Log::info("Opening the remote file system");
    workspace().knownServer().fileSystemIsOpen = true;
    auto fileEngine = std::make_shared<FileEngine>(remoteSession);

    // A reconnect only marks the remote side again, the user heard about it when the session started.
    if (std::holds_alternative<Persistence::FtpSessionOptions>(local.engineOptions.engine))
        server_->checkUploadDestinations(*fileEngine, !isResumed);
    else
        server_->allowMovesWithinServer(fileEngine);

    if (auto binding = remoteBindingOf(local.engineOptions, remoteSession->sessionId(), user))
    {
        // Documents read and save through the file system channel, the backend finds them none before it is open.
        fileEngine->whenOpen(server_->lifetime.guarded(
            [&local, binding = *std::move(binding)](bool opened)
            {
                if (opened)
                    return local.parts.documentTabs.bindRemote(binding);
                local.parts.documentTabs.showConnection(Documents::Connection::NotConnected);
            }
        ));
    }
    server_->remoteOperations = std::make_unique<RemoteOperationQueue>(RemoteOperationQueue::Params{
        .cards = &workspace().operationQueue(),
        .fileEngine = fileEngine,
        .sessionId = remoteSession->sessionId(),
        .workspaceId = workspace().id(),
    });
    local.parts.fileExplorerPanel.useServer({
        .operations = server_->remoteOperations.get(),
        .fileTracking = &local.parts.fileTrackingPanel,
        .documentTabs = &local.parts.documentTabs,
    });
    local.parts.fileTrackingPanel.activate(remoteSession->sessionId());
    fileEngine->whenOpen(server_->lifetime.guarded(
        [this, user](bool opened)
        {
            onFileSystemAnswer(user, opened);
        }
    ));
}

void Session::offerFileSystem(std::string const& user)
{
    implementation().parts.fileExplorerPanel.offerToOpenServer(
        FileExplorerPanel::ServerClosed::NotOpened,
        server_->lifetime.guarded(
            [this, user]()
            {
                openFileSystem(user, /*isResumed=*/false);
            }
        )
    );
}

void Session::onFileSystemAnswer(std::string const& user, bool opened)
{
    auto& panel = implementation().parts.fileExplorerPanel;
    const bool hadFailed = std::exchange(server_->fileSystemFailed, !opened);
    if (opened)
    {
        panel.withdrawServerOffer();
        // What a restored side shows is from before the failure, a side without a directory gets its first one below.
        if (hadFailed)
            panel.refreshShownSides(SideOrigin::Remote);
        showRemoteDirectory(*server_->remoteOperations->fileEngine(), user);
    }
    else
    {
        panel.offerToOpenServer(
            FileExplorerPanel::ServerClosed::OpeningFailed,
            server_->lifetime.guarded(
                [this]()
                {
                    server_->remoteOperations->fileEngine()->open();
                }
            )
        );
    }
    Nui::globalEventContext.executeActiveEventsImmediately();
}

void Session::showRemoteDirectory(FileEngine& fileEngine, std::string const& user)
{
    auto& panel = implementation().parts.fileExplorerPanel;
    auto const* const transferOptions = transferOptionsOf(implementation().engineOptions);
    if (transferOptions->defaultDirectory)
    {
        panel.showFirstDirectory(
            SideOrigin::Remote,
            fmt::format(fmt::runtime(transferOptions->defaultDirectory->generic_string()), fmt::arg("user", user))
        );
    }
    fileEngine.homeDirectory(server_->lifetime.guarded(
        [&panel, readUserDirectories = transferOptions->readUserDirectories.value_or(true)](
            std::optional<std::filesystem::path> const& home, std::string const& info
        )
        {
            // The session before this one or the user may have navigated already.
            if (!home)
            {
                Log::error("Failed to determine the remote home directory: {}", info);
                return panel.showFirstDirectory(SideOrigin::Remote, "/");
            }
            panel.setRemoteHome(*home, readUserDirectories);
            panel.showFirstDirectory(SideOrigin::Remote, *home);
        }
    ));
}

void Session::onConnectionLoss()
{
    if (std::exchange(server_->isLost, true))
        return;
    Log::info("The connection of the session '{}' is lost", workspace().name());
    workspace().onConnectionLost(*this);
}

void Session::releaseServer()
{
    server_->detach();
}

Nui::ElementRenderer Session::dialogs()
{
    return Nui::Elements::fragment(server_->syncDialog(), server_->syncProgressDialog());
}
