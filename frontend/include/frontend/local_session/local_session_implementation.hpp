#pragma once

#include <frontend/local_session.hpp>
#include <frontend/session_components/command_history_panel.hpp>
#include <frontend/session_components/command_snippets_panel.hpp>
#include <frontend/session_components/connection_loss_overlay.hpp>
#include <frontend/session_components/document_tabs.hpp>
#include <frontend/session_components/file_explorer_panel.hpp>
#include <frontend/session_components/file_tracking.hpp>
#include <frontend/session_components/operation_queue.hpp>
#include <frontend/session_components/session_layout_initializer.hpp>
#include <frontend/session_components/session_options.hpp>
#include <frontend/session_components/terminal_panel.hpp>
#include <frontend/terminal/frontend_session_manager.hpp>
#include <frontend/test_injections.hpp>
#include <shared_data/documents/document_backup.hpp>
#include <utility/lifetime_token.hpp>

#include <nui/event_system/listen.hpp>
#include <nui/event_system/observed_value.hpp>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

/**
 * @brief What a LocalSession consists of, for it and Session alone.
 */
struct LocalSession::Implementation
{
    Persistence::StateHolder* stateHolder;
    FrontendEvents* events;
    ConfirmDialog* confirmDialog;
    CommandStoreClient* commandStoreClient;

    Kind kind;
    std::string initialName;
    /** @brief The name of the session in the settings, nothing for a direct connect. */
    std::optional<std::string> persistenceName;
    /** @brief What the session before this one handed over and nothing took from here yet. */
    std::optional<SessionSnapshot> resumed;
    bool replacesSession{resumed.has_value()};
    /** @brief Whether the session before this one had its panels on the page. */
    bool replacesLayout{resumed && !resumed->luminoLayout.is_null()};
    std::shared_ptr<Nui::Observed<std::string>> tabTitle;
    std::string sessionLayoutId;
    Nui::Observed<bool> isVisible;
    // "opening" until the engine opened and the layout is there, then "open". A session that fails to open is removed.
    TEST_ONLY(Nui::Observed<std::string> openState{"opening"};)
    TEST_ONLY(Nui::Observed<bool> lostServer{kind == Kind::LostServer};)
    int tabId;
    Ids::SessionTabId tab;
    /** @brief The user on the server, empty until it is known. */
    std::string remoteUsername;
    /** @brief Whether the file system of the server is open, or was when the connection was lost. */
    bool remoteFileSystemIsOpen;
    Persistence::SessionOptions engineOptions;
    std::optional<std::string> layoutName;

    DocumentTabs documentTabs;
    FileExplorerPanel fileExplorerPanel;
    OperationQueue operationQueue;
    Nui::Observed<std::unique_ptr<FrontendSessionManager>> frontendSessionManager{};
    std::unique_ptr<TerminalPanel> terminalPanel{};
    SessionOptions sessionOptions;
    FileTrackingPanel fileTrackingPanel;
    /** @brief Lists the local copies of documents in fileTrackingPanel whenever the store lists them again. */
    std::optional<Nui::ListenRemover<Nui::Observed<std::vector<SharedData::DocumentBackup>>>> backupsListener{};
    std::unique_ptr<CommandHistoryPanel> commandHistoryPanel;
    std::unique_ptr<CommandSnippetsPanel> commandSnippetsPanel;
    RestoredTerminals restoredTerminals{};
    std::unique_ptr<SessionLayoutInitializer> layoutInitializer{};
    std::unique_ptr<ConnectionLossOverlay> connectionLossOverlay{};

    Nui::Observed<bool> inertEverything{false};

    std::function<void(LocalSession const*)> closeSelf;
    std::function<void(LocalSession const*)> requestClose;
    std::function<std::string(LocalSession const* ptr, std::string const&)> disambiguateTitle;
    std::function<void(bool success, std::string const& info)> onOpened;
    std::function<void(LocalSession const*)> onConnectionLost;
    std::function<void(LocalSession const*)> requestReconnect;
    std::function<void(LocalSession const*)> onReconnectCancel;
    std::function<void(LocalSession const*)> onReconnectNow;

    /** @brief Drops the replies of the backend that arrive after this session is gone. Last, so it goes first. */
    Utility::LifetimeToken lifetime{};

    Implementation(Params params, Kind kind);

    /**
     * @brief Sends a command to the last interacted terminal; tells the user when there is none or the server is gone.
     */
    void runInTerminal(std::string const& command, bool execute);

    /**
     * @brief Lists the folder of a file Save as wrote again on the sides that show it.
     */
    void showSavedAs(Documents::Origin const& origin);

    /**
     * @brief Lists the local copies of documents in the File Tracking panel, which opens them in this session's editor
     *        and deletes them through @p store.
     */
    void wireBackups(Documents::DocumentStore& store);

    /** @brief Records what the user runs in the terminals of @p manager in the command store. */
    void captureCommandsOf(FrontendSessionManager& manager);

    /** @brief The text of each terminal in @p channels, empty for one without a channel. */
    std::vector<std::string> terminalTexts(std::vector<std::optional<Ids::ChannelId>> const& channels);

    /**
     * @brief For a session that leaves: a menu destroyed while it is open still listens for clicks on the page.
     */
    void closeMenus();

    /**
     * @brief Takes the local shells out of the session, their processes go on without it.
     *
     * @param channels Their order in the layout.
     */
    std::vector<LocalShellAdoption> ejectLocalShells(std::vector<std::optional<Ids::ChannelId>> const& channels);
};
