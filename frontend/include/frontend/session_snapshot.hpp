#pragma once

#include <frontend/file_explorer/side_model_snapshot.hpp>
#include <frontend/session_components/command_history_panel.hpp>
#include <frontend/session_components/command_snippets_panel.hpp>
#include <frontend/session_components/file_tracking/tracking_snapshot.hpp>
#include <frontend/session_components/operation_queue/operation_queue_snapshot.hpp>

#include <ids/ids.hpp>
#include <persistence/state/session_options.hpp>
#include <persistence/state/terminal_options.hpp>
#include <persistence/state/termios.hpp>

#include <nui-file-explorer/file_grid.hpp>
#include <nui-file-explorer/flavor.hpp>
#include <nui-file-explorer/side/side_implementation.hpp>
#include <nui-file-explorer/side_view.hpp>

#include <nlohmann/json.hpp>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

/**
 * @brief Snapshot of a file-explorer side's user-visible state.
 */
struct FileExplorerSideSnapshot
{
    SideModelSnapshot model{};
    NuiFileExplorer::SideView view{};
    NuiFileExplorer::Flavor flavor{NuiFileExplorer::Flavor::Icons};
    bool showHiddenFiles{false};
    std::pair<NuiFileExplorer::SortCriterion, bool> sort{NuiFileExplorer::SortCriterion::Name, true};
    std::optional<bool> placesOpen{std::nullopt};
};

/**
 * @brief The columns of a file explorer and all its sides, also the hidden ones.
 */
struct FileExplorerSnapshot
{
    NuiFileExplorer::FileGridLayout layout{};
    /** @brief In the order of the sides in @ref layout. */
    std::vector<FileExplorerSideSnapshot> sides{};
    std::optional<NuiFileExplorer::CopiedItems> copiedItems{};
    /** @brief See FileExplorerPanel::setUploadsNeedUnsafeFastMode(). */
    bool uploadsNeedUnsafeFastMode{false};
};

/**
 * @brief Local-shell process hand-off record.  The backend ProcessStore keeps
 *        the process alive across the SSH Session destruction, so the new
 *        Session's aux engine can adopt the process by id without re-spawning.
 */
struct LocalShellAdoption
{
    /// Doubles as the ChannelId on both sides.
    Ids::ChannelId processId;
    /// Matches the layout entry "local-shell:<name>".
    std::string shellConfigName;
    /// Last-known cmdline — used for the inner Lumino tab title.
    std::string cmdline;
    Persistence::TerminalOptions terminalOptions{};
    Persistence::Termios termios{};
    Persistence::ExecutingSessionOptions execOpts{};
    /// xterm serializeAddon dump, replayed after adoption.
    std::string savedScrollback;
    /**
     * @brief Backend-chosen RPC name for stdout chunks (e.g.
     *        "execTerminalStdout_<localId>").  The adopting engine registers
     *        fresh handlers at this exact name so the backend keeps routing
     *        output correctly without knowing the frontend swapped engines.
     */
    std::string stdoutReceptacle;
    /// Backend RPC name for stderr chunks; see stdoutReceptacle.
    std::string stderrReceptacle;
};

/**
 * @brief Everything a session hands to the one that replaces it in its tab: a LocalSession when the connection is lost,
 *        a Session when it is back.
 */
struct SessionSnapshot
{
    /**
     * @brief The text of each terminal of the server, in the order of @ref luminoLayout. Empty for one that had none.
     */
    std::vector<std::string> primaryChannelScrollback;

    std::string tabTitle;

    FileExplorerSnapshot fileExplorer;

    std::string remoteUsername;
    bool sftpWasOpen{false};

    /** @brief The tab as the backend knows it, its local operations belong to it whatever session it shows. */
    Ids::SessionTabId tab;
    OperationQueueSnapshot operationQueue;
    /** @brief In the order of @ref luminoLayout. */
    std::vector<LocalShellAdoption> ejectedLocalShells;
    FileTracking::TrackingSnapshot fileTracking;

    /**
     * @brief Saved Lumino layout from contentPanelManager.getPanelLayout — passed
     *        to initializeLayout on the new Session so exactly the same set of
     *        panels respawns in the same visual arrangement.
     */
    nlohmann::json luminoLayout;
    /** @brief What the layout leaves out, see SessionLayoutInitializer::view(). */
    nlohmann::json layoutView;

    /** @brief The panels themselves, nothing in them depends on the session. */
    std::unique_ptr<CommandHistoryPanel> commandHistoryPanel{};
    std::unique_ptr<CommandSnippetsPanel> commandSnippetsPanel{};
};
