#pragma once

#include <paths/local_path.hpp>

#include <nui/frontend/val.hpp>
#include <roar/detail/pimpl_special_functions.hpp>

#include <functional>
#include <memory>
#include <string>

namespace Documents
{
    class DocumentStore;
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

    explicit DocumentTabs(Params params);
    ROAR_PIMPL_SPECIAL_FUNCTIONS(DocumentTabs);

    /**
     * @brief Opens the local file at @p path in a tab, or brings its tab to the front when the session shows it
     *        already. A file too large for the editor is offered to @p openExternally instead.
     */
    void openLocal(Paths::LocalPath const& path, std::function<void()> openExternally);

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
