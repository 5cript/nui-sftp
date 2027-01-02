#pragma once

#include <frontend/components/hex_widget_events.hpp>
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
         * @param onMatch Called with the match to select and the pane that shows what was looked for: the hex
         *        pane for hex bytes, the ASCII pane for text.
         */
        HexFind(
            Documents::DocumentStore* store,
            Ids::DocumentId id,
            std::function<void(TextDocument::HexRange, TextDocument::HexPane)> onMatch,
            HexWidgetEvents events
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
         * @brief Selects the match after the selected one, or the first from the cursor where the selection is no
         *        match, from the start after the last one. Opens the widget while there is nothing to look for.
         */
        void next();

        /**
         * @brief Selects the match before the selected one, or the last before the cursor where the selection is no
         *        match, from the end before the first one. Opens the widget while there is nothing to look for.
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

        /**
         * @brief How high the widget is, in pixels, 0 while it is hidden.
         */
        double height() const;

        Nui::ElementRenderer operator()(Documents::Document const& document);

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };
}
