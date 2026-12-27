#pragma once

#include <frontend/local_session.hpp>
#include <frontend/local_session/session_part.hpp>
#include <frontend/session_components/connection_loss_overlay.hpp>
#include <frontend/session_components/document_tabs.hpp>
#include <frontend/session_components/file_explorer_panel.hpp>
#include <frontend/session_components/file_tracking.hpp>
#include <frontend/session_components/session_layout_initializer.hpp>
#include <frontend/session_components/session_options.hpp>
#include <frontend/session_components/terminal_panel.hpp>
#include <frontend/terminal/frontend_session_manager.hpp>
#include <frontend/test_injections.hpp>
#include <frontend/workspace.hpp>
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
    Workspace* workspace;
    ConfirmDialog* confirmDialog;
    Kind kind;
    /** @brief Whether another session handed over to this one. */
    bool replacesSession;
    std::string sessionLayoutId;
    // "opening" until the engine opened and the layout is there, then "open". A session that fails to open is removed.
    TEST_ONLY(Nui::Observed<std::string> openState{"opening"};)
    TEST_ONLY(Nui::Observed<bool> lostServer{kind == Kind::LostServer};)
    Persistence::SessionOptions engineOptions;

    Nui::Observed<std::unique_ptr<FrontendSessionManager>> frontendSessionManager{};

    /**
     * @brief What the session shows. Each part says what becomes of its state when another session takes the place of
     *        this one, see SessionParts. A new panel goes in here.
     */
    struct Parts
    {
        DocumentTabs documentTabs;
        FileExplorerPanel fileExplorerPanel;
        SessionOptions sessionOptions;
        FileTrackingPanel fileTrackingPanel;
        std::unique_ptr<TerminalPanel> terminalPanel{};
        std::unique_ptr<SessionLayoutInitializer> layoutInitializer{};
        std::unique_ptr<ConnectionLossOverlay> connectionLossOverlay{};
    };
    Parts parts;

    /** @brief What the session before this one showed, until the panel that shows it again is there. */
    std::optional<FileExplorerSnapshot> restoredExplorer{};
    RestoredTerminals restoredTerminals{};
    LayoutSnapshot restoredLayout{.layout = std::nullopt, .view = {}};

    /** @brief Lists the local copies of documents in fileTrackingPanel whenever the store lists them again. */
    std::optional<Nui::ListenRemover<Nui::Observed<std::vector<SharedData::DocumentBackup>>>> backupsListener{};

    Nui::Observed<bool> inertEverything{false};

    std::function<void(bool success, std::string const& info)> onOpened;

    /** @brief Drops the replies of the backend that arrive after this session is gone. Last, so it goes first. */
    Utility::LifetimeToken lifetime{};

    Implementation(Params params, Kind kind);

    /**
     * @brief Takes @p snapshot apart. It names every field, so one added later cannot be forgotten here.
     */
    void takeOver(SessionSnapshot snapshot);

    /**
     * @brief Fails to compile when a part has not decided what becomes of its state or the snapshot leaves one out.
     */
    static void checkDecisions(Parts& parts, SessionSnapshot& snapshot);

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
