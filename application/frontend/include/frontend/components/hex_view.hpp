#pragma once

#include <frontend/documents/document_store.hpp>
#include <ids/ids.hpp>

#include <nui/event_system/observed_value.hpp>
#include <nui/frontend/element_renderer.hpp>
#include <roar/detail/pimpl_special_functions.hpp>

#include <functional>
#include <memory>

namespace Components
{
    /**
     * @brief The Hex view of a document: per row the offset, the bytes as hex digits and as ASCII, 16 bytes per row
     *        or 8 when those do not fit the width, and a cursor on a byte. Only the rows in sight exist, each is reused
     *        while scrolling.
     */
    class HexView
    {
      public:
        /**
         * @param onSave Called on Ctrl+S.
         * @param onSaveAs Called on Ctrl+Shift+S.
         */
        HexView(
            Documents::DocumentStore* store,
            Ids::DocumentId id,
            std::function<void()> onSave,
            std::function<void()> onSaveAs
        );
        ROAR_PIMPL_SPECIAL_FUNCTIONS(HexView);

        /**
         * @brief Shows the rows anew with the cursor's in sight and takes the focus, once the view is shown.
         */
        void show();

        /**
         * @brief Takes the focus.
         */
        void focus();

        /**
         * @brief Opens the find widget, as Ctrl+F does.
         */
        void openFind();

        /**
         * @brief Opens the Go to offset field, as Ctrl+G does.
         */
        void openGoTo();

        /**
         * @brief Whether the find widget is open.
         */
        Nui::Observed<bool> const& findOpen() const;

        Nui::ElementRenderer operator()(Documents::Document const& document);

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };
}
