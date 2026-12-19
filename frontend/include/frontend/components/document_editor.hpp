#pragma once

#include <ids/ids.hpp>

#include <nui/frontend/element_renderer.hpp>
#include <roar/detail/pimpl_special_functions.hpp>

#include <memory>

namespace Documents
{
    class DocumentStore;
}
class ConfirmDialog;
class InputDialog;

namespace Components
{
    /**
     * @brief The view of a document in a tab: a header with where the document is from, its save state and Save, and
     *        the editor. A failed save or a save conflict takes the header's place until it is answered; a lone CR
     *        before an empty line shows a banner under it. The document belongs to the store, the view only shows it;
     *        it shows nothing for a document the store does not have.
     */
    class DocumentEditor
    {
      public:
        /**
         * @param confirmDialog Tells why a reload or a Save as failed, and asks before Save as replaces a file.
         * @param inputDialog Asks for the path of a remote document's Save as.
         */
        DocumentEditor(
            Documents::DocumentStore* store,
            ConfirmDialog* confirmDialog,
            InputDialog* inputDialog,
            Ids::DocumentId id
        );
        ROAR_PIMPL_SPECIAL_FUNCTIONS(DocumentEditor);

        Nui::ElementRenderer operator()();

        /**
         * @brief Saves the document unless it is read-only, has nothing unsaved or is being saved.
         */
        void save();

        /**
         * @brief Asks where to save the document, then saves it there and makes that its file: a local one in the
         *        system's save dialog, a remote one by its path on the server. Not for read-only documents, nor while
         *        a save or a reload is under way.
         */
        void saveAs();

        /**
         * @brief Saves the document over the changes made to its file elsewhere, after a save conflict.
         */
        void overwrite();

        /**
         * @brief Replaces the text with the file's, after a save conflict. The edits are dropped.
         */
        void reload();

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };
}
