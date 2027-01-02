#pragma once

#include <frontend/file_explorer/side_origin.hpp>
#include <ids/ids.hpp>
#include <persistence/state/session_options.hpp>
#include <persistence/state/ui_options.hpp>
#include <shared_data/directory_entry.hpp>
#include <shared_data/dropped_item.hpp>

#include <nui-file-explorer/side.hpp>

#include <nui/event_system/observed_value.hpp>
#include <nui/frontend/element_renderer.hpp>
#include <nui/frontend/dom/element.hpp>

#include <roar/detail/pimpl_special_functions.hpp>

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace Persistence
{
    class StateHolder;
}
namespace NuiFileExplorer
{
    class FileGrid;
}
class RemoteOperationQueue;
class FileTrackingPanel;
class DocumentTabs;
struct FileExplorerSnapshot;
struct FrontendEvents;
class ConfirmDialog;
class InputDialog;
class FilePropertyDialog;
class ArchiveTransferDialog;
class LocalSideModel;
class RemoteSideModel;

/**
 * @brief Wraps `NuiFileExplorer::FileGrid` into a session_components-style
 *        widget with its own Observed DOM element.
 *        Extracted from Session as part of the session.cpp refactor (Step 4).
 */
class FileExplorerPanel
{
  public:
    /** @brief For the session that replaces this one, see SessionParts. */
    using Snapshot = FileExplorerSnapshot;

    /**
     * @brief Wiring for FileExplorerPanel.  Bundled so the call site does not
     *        degrade into a positional argument marathon as the surface grows.
     */
    struct Params
    {
        Persistence::StateHolder* stateHolder = nullptr;
        FrontendEvents* events = nullptr;
        ConfirmDialog* confirmDialog = nullptr;
        InputDialog* inputDialog = nullptr;
        FilePropertyDialog* filePropertyDialog = nullptr;
        ArchiveTransferDialog* archiveTransferDialog = nullptr;

        /**
         * @brief The name of the session in the settings, which keeps the remote favorites. Nothing for
         * direct connects.
         */
        std::optional<std::string> persistenceSessionName;

        /** @brief UI options captured at construction (favorites, hidden-files, etc.). */
        Persistence::UiOptions uiOptions{};

        /**
         * @brief Engine configuration.  The engine variant decides whether a
         *        remote side is built (SSH and FTP = both sides, local-shell/executing
         *        = local only).  Remote favorites also live inside this.
         */
        Persistence::SessionOptions engineOptions{};

        /**
         * @brief Whether the session lost its server. The side of the server then only shows its last listing and is
         *        blocked.
         */
        bool isDisconnected = false;
    };

    explicit FileExplorerPanel(Params params);
    ROAR_PIMPL_SPECIAL_FUNCTIONS(FileExplorerPanel);

    /**
     * @brief Late-phase wiring sets up the grid error handler, item-update
     *        functions, local/remote cross-linking, and the favorites
     *        persistence callbacks.  Called once, from Session's constructor
     *        body, after the FileExplorerPanel exists.
     */
    void setup();

    /**
     * @brief Sets the user, host and port the remote sides name as their origin. Syncing the change is left
     * to the caller.
     */
    void setRemoteOrigin(std::string userAndHost);

    /**
     * @brief Marks the remote side of a server that cannot check what an upload would replace, so uploads need the
     * unsafe fast mode there. Syncing the change is left to the caller.
     */
    void setUploadsNeedUnsafeFastMode(bool value);

    /**
     * @brief What a connected session lends to the sides.
     */
    struct Server
    {
        RemoteOperationQueue* operations = nullptr;
        FileTrackingPanel* fileTracking = nullptr;
        DocumentTabs* documentTabs = nullptr;
    };

    /**
     * @brief Lets the sides work with @p server, also those made later. Before a connection ends it is called with
     *        nothing.
     */
    void useServer(Server const& server);

    /**
     * @brief Why the file system of the server is not open.
     */
    enum class ServerClosed
    {
        /** @brief The session does not open it by itself. */
        NotOpened,
        OpeningFailed
    };

    /**
     * @brief Shows on the remote sides, also on those made later, that the file system of the server is not open, with
     *        a button that takes the offer back and calls @p onOpen. Syncing the change is left to the caller.
     */
    void offerToOpenServer(ServerClosed reason, std::function<void()> onOpen);

    /**
     * @brief Takes the offer back, if there is one. Syncing the change is left to the caller.
     */
    void withdrawServerOffer();

    /**
     * @brief What "Synchronize..." of the sides calls, they have no such entry without it. Dropped for a file explorer
     *        without a remote side.
     */
    void setOnSynchronize(std::function<void(std::filesystem::path, std::filesystem::path)> onSync);

    /**
     * @brief Factory for the file-explorer DOM subtree.
     */
    Nui::ElementRenderer makeFileExplorerElement();

    /**
     * @brief Handles files dropped from the desktop that the backend read the paths of. Drops onto a local side
     *        are moved or copied there, @p suggested says which the modifier keys asked for; drops onto a remote
     *        side are uploaded.
     *
     * @param targetSide The side the files were dropped on. Nothing happens when it is not of this file explorer.
     */
    void onDrop(
        NuiFileExplorer::SideId const& targetSide,
        std::vector<SharedData::DroppedItem> entries,
        std::optional<std::string> const& subdir,
        NuiFileExplorer::DropAction suggested
    );

    /**
     * @brief Runs @p configure for the model of each local side, also for one that is made later.
     */
    void configureLocalSides(std::function<void(LocalSideModel&)> configure);

    /**
     * @brief Runs @p configure for the model of each remote side, also for one that is made later.
     */
    void configureRemoteSides(std::function<void(RemoteSideModel&)> configure);

    /**
     * @brief Shows a side of @p origin unless one is shown: next to a single column, or in the right one of two.
     *
     * @return The side, nullptr when the session has none of @p origin.
     */
    NuiFileExplorer::Side* revealSide(SideOrigin origin);

    /**
     * @brief Lists the shown sides of @p origin again, after an operation that may have changed their files.
     */
    void refreshShownSides(SideOrigin origin);

    /**
     * @brief Lists the shown sides of @p origin again that show @p directory.
     */
    void refreshSidesShowing(SideOrigin origin, std::filesystem::path const& directory);

    /**
     * @brief Shows @p directory on the sides of @p origin that show none yet.
     */
    void showFirstDirectory(SideOrigin origin, std::filesystem::path const& directory);

    /**
     * @brief Shows the default places of the remote sides, see RemoteSideModel::setRemoteHome().
     */
    void setRemoteHome(std::filesystem::path const& home, bool readUserDirectories);

    /**
     * @brief The columns and all sides as the user sees them now.
     */
    FileExplorerSnapshot captureSnapshot();

    /**
     * @brief Takes the open questions of all sides off the screen, before another file explorer replaces this one.
     */
    void closeQuestions();

    void closeMenus();

    /**
     * @brief Shows the columns and sides of @p snapshot, for a session that replaces the one it was taken from.
     */
    void restore(FileExplorerSnapshot const& snapshot);

    NuiFileExplorer::FileGrid& fileGrid();
    /**
     * @brief The first local side, also while it is hidden.
     */
    NuiFileExplorer::Side& localFileGridSide();
    NuiFileExplorer::Side* remoteFileGridSide();
    LocalSideModel& localSideModel();

    /**
     * @brief Raw access to the Observed element handle used by the Lumino
     *        file-explorer factory / deleter and by the Session's
     *        tab-add-menu listener.
     */
    Nui::Observed<std::shared_ptr<Nui::Dom::Element>>& elementObservable();

  private:
    struct Implementation;
    std::unique_ptr<Implementation> impl_;
};
