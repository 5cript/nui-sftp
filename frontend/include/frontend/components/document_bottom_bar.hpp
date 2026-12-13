#pragma once

#include <frontend/components/hex_view.hpp>
#include <frontend/documents/document_store.hpp>
#include <ids/ids.hpp>
#include <text_document/detect.hpp>
#include <text_document/line_endings.hpp>

#include <nui/frontend/element_renderer.hpp>
#include <nui/frontend/val.hpp>
#include <roar/detail/pimpl_special_functions.hpp>

#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace Components
{
    /**
     * @brief The key of @p mode, its tab's in the mode strip: text, raw or hex.
     */
    std::string modeKeyOf(TextDocument::DocumentMode mode);

    /**
     * @brief The name of @p lineEnding: LF, CRLF or CR, nothing for LineEnding::None, the last line's.
     */
    std::optional<std::string> lineEndingName(TextDocument::LineEnding lineEnding);

    /**
     * @brief The name of the encoding: UTF-8, with BOM when @p byteOrderMark.
     */
    std::string encodingName(bool byteOrderMark);

    /**
     * @brief The bar under the editor of a document: the mode, the cursor, the line ending (in Raw text the counts
     *        of the endings and the escapes) and the encoding, each with a menu that changes it, and Find. In Hex the
     *        cursor's offset and byte, the selection's length, the size, Find and Go to offset.
     */
    class DocumentBottomBar
    {
      public:
        /**
         * @brief Makes the bar of the document @p id in @p store.
         *
         * @param onSwitchMode Called with the mode the user chose to show the document in, after its confirm.
         * @param onFocus Gives the focus back to what shows the document, after a menu or a confirm.
         * @param hexView Shows the document in Hex, Find and Go to offset open its widgets there.
         */
        DocumentBottomBar(
            Documents::DocumentStore* store,
            Ids::DocumentId id,
            std::function<void(TextDocument::DocumentMode)> onSwitchMode,
            std::function<void()> onFocus,
            HexView* hexView
        );
        ROAR_PIMPL_SPECIAL_FUNCTIONS(DocumentBottomBar);

        /**
         * @brief Follows the cursor and the find widget of @p editor, the editor that shows the document.
         */
        void attach(Nui::val editor);

        /**
         * @brief Stops following the editor, before it is disposed.
         */
        void detach();

        Nui::ElementRenderer operator()(Documents::Document const& document);

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };
}
