#pragma once

#include <frontend/file_explorer/side_model_snapshot.hpp>
#include <frontend/session_components/file_tracking/tracking_snapshot.hpp>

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
    SideModelSnapshot model;
    NuiFileExplorer::SideView view;
    NuiFileExplorer::Flavor flavor;
    bool showHiddenFiles;
    std::pair<NuiFileExplorer::SortCriterion, bool> sort;
    std::optional<bool> placesOpen;
};

/**
 * @brief The columns of a file explorer and all its sides, also the hidden ones.
 */
struct FileExplorerSnapshot
{
    NuiFileExplorer::FileGridLayout layout;
    /** @brief In the order of the sides in @ref layout. */
    std::vector<FileExplorerSideSnapshot> sides;
    std::optional<NuiFileExplorer::CopiedItems> copiedItems;
    /** @brief See FileExplorerPanel::setUploadsNeedUnsafeFastMode(). */
    bool uploadsNeedUnsafeFastMode;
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
    Persistence::TerminalOptions terminalOptions;
    Persistence::Termios termios;
    Persistence::ExecutingSessionOptions execOpts;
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
 * @brief The terminals of a session, in the order of its layout.
 */
struct TerminalsSnapshot
{
    /** @brief The text of each terminal of the server, empty for one that had none. */
    std::vector<std::string> serverTexts;
    std::vector<LocalShellAdoption> localShells;
};

struct DocumentOpens;

/**
 * @brief The documents that are being opened. Their answers go to the session that has them.
 */
struct DocumentTabsSnapshot
{
    std::shared_ptr<DocumentOpens> opens;
};

struct LayoutSnapshot
{
    /** @brief The arrangement of the panels, nothing for a session that had none yet. */
    std::optional<nlohmann::json> layout;
    /** @brief The titles of the terminals and where the focus is, which the layout leaves out. */
    nlohmann::json view;
};

/**
 * @brief What a session hands to the one that replaces it: a LocalSession when the connection is lost, a Session when
 *        it is back. One field for each part of the session that saves its state, see SessionParts.
 *
 * State that has to survive a lost connection goes in here or into the Workspace. The structs in this
 * file have no default values: a field that is not filled is an error in the frontend then, instead of state that is
 * gone after a loss. Those of the file explorer library have some, nothing reports a field of theirs that was forgotten.
 */
struct SessionSnapshot
{
    DocumentTabsSnapshot documentTabs;
    FileExplorerSnapshot fileExplorer;
    TerminalsSnapshot terminals;
    FileTracking::TrackingSnapshot fileTracking;
    LayoutSnapshot layout;
};
