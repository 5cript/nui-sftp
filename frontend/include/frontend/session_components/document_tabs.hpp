#pragma once

#include <frontend/documents/document_origin.hpp>
#include <frontend/session_components/editor_opening.hpp>
#include <frontend/session_snapshot.hpp>
#include <ids/ids.hpp>
#include <paths/local_path.hpp>
#include <paths/remote_path.hpp>
#include <shared_data/documents/document_backup.hpp>

#include <nui/frontend/val.hpp>
#include <roar/detail/pimpl_special_functions.hpp>

#include <functional>
#include <memory>
#include <string>

namespace Documents
{
    class DocumentStore;
    enum class Connection;
}
namespace SharedData
{
    struct DirectoryEntry;
}
class ConfirmDialog;
class InputDialog;

/**
 * @brief The document tabs of a session. The documents belong to the store, a session only shows those of its slot,
 *        in tabs of its layout, which make their views here.
 */
class DocumentTabs
{
  public:
    /** @brief See SessionParts. The DocumentStore keeps the documents that are open, the layout their tabs. */
    using Snapshot = DocumentTabsSnapshot;

    struct Params
    {
        Documents::DocumentStore* store = nullptr;
        ConfirmDialog* confirmDialog = nullptr;
        /** @brief Asks for the path of a remote document's Save as. */
        InputDialog* inputDialog = nullptr;
        /** @brief The id of the session's layout in the content panel manager. */
        std::string sessionLayoutId{};
        /** @brief The tab id of the session slot, the owner of the documents it opens. */
        int owner{-1};
        /**
         * @brief Whether a tab close may ask about its document now: false while the window's close runs, which asks
         *        about every document itself. Unset allows it.
         */
        std::function<bool()> mayAsk{};
        /** @brief A document of the session moved to the file of @p origin by Save as. Unset does nothing. */
        std::function<void(Documents::Origin const& origin)> onMoved{};
    };

    /**
     * @brief The server of the session's remote side, which remote documents are opened through and named after.
     */
    struct RemoteBinding
    {
        Ids::SessionId sessionId;
        Documents::RemoteServer server{};
    };

    explicit DocumentTabs(Params params);
    ROAR_PIMPL_SPECIAL_FUNCTIONS(DocumentTabs);

    /**
     * @brief Hands the opens without an answer over, for a session that leaves. Those of remote files end with the
     *        connection, the user is told.
     */
    Snapshot snapshot();

    /**
     * @brief Goes on with the opens of the session before this one.
     */
    void showSnapshot(Snapshot snapshot);

    /**
     * @brief The layout can take tabs from now on: shows the documents of the slot that have none yet.
     */
    void onLayoutAdded();

    /**
     * @brief Opens the local file at @p path in a tab, or brings its tab to the front when the session shows it
     *        already or opens it now. A file too large for the editor is offered to @p openExternally instead; on a
     *        double click (@p opening) a file the editor does not take goes there without a question.
     */
    void openLocal(
        Paths::LocalPath const& path,
        std::function<void()> openExternally,
        EditorOpening opening = EditorOpening::OpenInEditor
    );

    /**
     * @brief Opens remote files through @p binding from now on. The slot's documents of that server, from before a
     *        reconnect, save through it too.
     */
    void bindRemote(RemoteBinding binding);

    /**
     * @brief Opens no more remote files. The documents that are open stay as they are, see showConnection().
     */
    void unbindRemote();

    /**
     * @brief The session's server is no longer connected, or the session tries to get it back: the slot's remote
     *        documents show @p connection.
     */
    void showConnection(Documents::Connection connection);

    /**
     * @brief Whether remote files can be opened: the session's server is known.
     */
    bool canOpenRemote() const;

    /**
     * @brief Whether the session's server is the one of @p backup, so openBackup can restore it here.
     */
    bool canOpenBackup(SharedData::DocumentBackup const& backup) const;

    /**
     * @brief Brings the document restored from @p backup to the front, or restores it as an unsaved document of this
     *        session when none is open.
     */
    void openBackup(SharedData::DocumentBackup const& backup);

    /**
     * @brief Opens the file at @p path on the session's server in a tab, like openLocal().
     */
    void openRemote(
        Paths::RemotePath const& path,
        std::function<void()> openExternally,
        EditorOpening opening = EditorOpening::OpenInEditor
    );

    /**
     * @brief Whether a double click on @p entry tries the editor first, by the editor options.
     */
    bool doubleClickTriesEditor(SharedData::DirectoryEntry const& entry) const;

    /**
     * @brief Brings the tab of the document @p id to the front.
     */
    void show(Ids::DocumentId const& id);

    /**
     * @brief Makes the view of a document for its tab, with the tab's title: {node, title}. Undefined for a document
     *        the session does not own.
     */
    Nui::val makeView(std::string const& documentId);

    /**
     * @brief Drops the view of a document whose tab is gone. The document stays in the store.
     */
    void dropView(std::string const& documentId);

    /**
     * @brief The user wants to close the tab of a document: closes it and the document, after asking whether to save
     *        or discard its unsaved changes. Cancel and a failing save keep both.
     */
    void requestClose(std::string const& documentId);

  private:
    struct Implementation;
    std::unique_ptr<Implementation> impl_;
};
