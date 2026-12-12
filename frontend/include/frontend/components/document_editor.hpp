#pragma once

#include <ids/ids.hpp>

#include <nui/frontend/element_renderer.hpp>
#include <roar/detail/pimpl_special_functions.hpp>

#include <memory>

namespace Documents
{
    class DocumentStore;
}

namespace Components
{
    /**
     * @brief The view of a document in a tab: a header with where the document is from, its save state and Save, and
     *        the editor. The document belongs to the store, the view only shows it; it shows nothing for a document
     *        the store does not have.
     */
    class DocumentEditor
    {
      public:
        DocumentEditor(Documents::DocumentStore* store, Ids::DocumentId id);
        ROAR_PIMPL_SPECIAL_FUNCTIONS(DocumentEditor);

        Nui::ElementRenderer operator()();

        /**
         * @brief Saves the document unless it is read-only, has nothing unsaved or is being saved.
         */
        void save();

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };
}
