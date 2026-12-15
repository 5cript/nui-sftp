#pragma once

#include <ids/ids.hpp>
#include <paths/local_path.hpp>
#include <paths/remote_path.hpp>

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
class ConfirmDialog;

/**
 * @brief The document tabs of a session. The documents belong to the store, a session only shows those of its slot,
 *        in tabs of its layout, which make their views here.
 */
class DocumentTabs
{
  public:
    struct Params
    {
        Documents::DocumentStore* store = nullptr;
        ConfirmDialog* confirmDialog = nullptr;
        /** @brief The id of the session's layout in the content panel manager. */
        std::string sessionLayoutId{};
        /** @brief The tab id of the session slot, the owner of the documents it opens. */
        int owner{-1};
    };

    /**
     * @brief The server of the session's remote side, which remote documents are opened through and named after.
     */
    struct RemoteBinding
    {
        Ids::SessionId sessionId;
        std::string host;
        /** @brief The login, empty when the session names none. */
        std::string user{};
    };

    explicit DocumentTabs(Params params);
    ROAR_PIMPL_SPECIAL_FUNCTIONS(DocumentTabs);

    /**
     * @brief Opens the local file at @p path in a tab, or brings its tab to the front when the session shows it
     *        already. A file too large for the editor is offered to @p openExternally instead.
     */
    void openLocal(Paths::LocalPath const& path, std::function<void()> openExternally);

    /**
     * @brief Opens remote files through @p binding from now on. The slot's documents of that server, from before a
     *        reconnect, save through it too.
     */
    void bindRemote(RemoteBinding binding);

    /**
     * @brief The session's server is no longer connected, or the session tries to get it back: the slot's remote
     *        documents show @p connection.
     */
    void showConnection(Documents::Connection connection);

    /**
     * @brief Opens a tab for every document of the slot that has none, where a new document's tab goes: those a
     *        layout restored after a reconnect left out.
     */
    void openMissingTabs();

    /**
     * @brief Whether remote files can be opened: the session's server is known.
     */
    bool canOpenRemote() const;

    /**
     * @brief Opens the file at @p path on the session's server in a tab, like openLocal().
     */
    void openRemote(Paths::RemotePath const& path, std::function<void()> openExternally);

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
