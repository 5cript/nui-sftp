#pragma once

#include <frontend/documents/document_store.hpp>
#include <text_document/line_endings.hpp>

#include <nui/event_system/listen.hpp>
#include <nui/event_system/observed_value.hpp>
#include <nui/frontend/val.hpp>

namespace Components
{
    /**
     * @brief The Raw text markers of a document in an editor that shows it: a label after each line whose ending is
     *        not the ending of new lines, a box with the byte in place of each escape. Only the lines the editor shows
     *        and a margin around them get them, renewed as it scrolls and as the text changes.
     */
    class RawTextDecorations
    {
      public:
        /**
         * @param editor The Monaco editor that shows @p document.
         */
        RawTextDecorations(Nui::val editor, Documents::Document const& document);
        ~RawTextDecorations();
        RawTextDecorations(RawTextDecorations const&) = delete;
        RawTextDecorations& operator=(RawTextDecorations const&) = delete;
        RawTextDecorations(RawTextDecorations&&) = delete;
        RawTextDecorations& operator=(RawTextDecorations&&) = delete;

        /**
         * @brief Renews the markers for the lines the editor shows now. None while the document is not in Raw text.
         */
        void refresh();

      private:
        Nui::val editor_;
        Nui::val collection_;
        /** @brief Calls refresh when the editor's shown lines may need other markers. */
        Nui::val subscription_{Nui::val::undefined()};
        Documents::Document const* document_;
        /** @brief Calls refresh when the ending of new lines changes, which decides the marked endings. */
        Nui::ListenRemover<Nui::Observed<TextDocument::LineEnding>> endingListener_;
    };
}
