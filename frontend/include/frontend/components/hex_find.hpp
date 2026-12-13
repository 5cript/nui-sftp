#pragma once

#include <frontend/documents/document_store.hpp>
#include <ids/ids.hpp>
#include <text_document/hex_view.hpp>

#include <nui/event_system/observed_value.hpp>
#include <nui/frontend/element_renderer.hpp>
#include <roar/detail/pimpl_special_functions.hpp>

#include <functional>
#include <memory>
#include <string_view>

namespace Components
{
    /**
     * @brief The find widget of the Hex view: looks for hex bytes or for text, shows where the match is among all,
     *        steps to the previous and the next one. The match it steps to becomes the selection.
     */
    class HexFind
    {
      public:
        /**
         * @param onMatch Called with the match to select.
         * @param onChange Called when what is found changes, to mark the matches anew.
         * @param onClose Called when the widget closes by Escape or its button, to give the focus back.
         */
        HexFind(
            Documents::DocumentStore* store,
            Ids::DocumentId id,
            std::function<void(TextDocument::HexRange)> onMatch,
            std::function<void()> onChange,
            std::function<void()> onClose
        );
        ROAR_PIMPL_SPECIAL_FUNCTIONS(HexFind);

        /**
         * @brief Shows the widget and focuses its field, with its text selected.
         */
        void open();

        /**
         * @brief Hides the widget, its matches are no longer marked.
         */
        void close();

        /**
         * @brief Selects the next match after the cursor, from the start after the last one. Opens the widget while
         *        there is nothing to look for.
         */
        void next();

        /**
         * @brief Selects the match before the cursor, from the end before the first one. Opens the widget while
         *        there is nothing to look for.
         */
        void previous();

        /**
         * @brief The bytes looked for while the widget is open, empty otherwise.
         */
        std::string_view found() const;

        /**
         * @brief Whether the widget is shown.
         */
        Nui::Observed<bool> const& isOpen() const;

        Nui::ElementRenderer operator()(Documents::Document const& document);

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };
}
