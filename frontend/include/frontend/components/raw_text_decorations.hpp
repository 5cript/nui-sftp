#pragma once

#include <frontend/documents/document_store.hpp>
#include <text_document/line_endings.hpp>
#include <text_document/raw_text_markers.hpp>

#include <nui/event_system/listen.hpp>
#include <nui/event_system/observed_value.hpp>
#include <nui/frontend/val.hpp>

#include <cstdint>
#include <optional>

namespace Components
{
    /**
     * @brief The Raw text markers of a document in an editor that shows it: a label after each line whose ending is
     *        not the ending of new lines, a box with the byte in place of each escape. Only the lines and columns the
     *        editor shows and a margin around them get them. They are made anew when the document's lines change,
     *        and when the editor scrolls past the margin.
     */
    class RawTextDecorations
    {
      public:
        /**
         * @param editor The Monaco editor that shows @p document.
         * @param document A document in Raw text, which outlives this.
         */
        RawTextDecorations(Nui::val editor, Documents::Document const& document);
        ~RawTextDecorations();
        RawTextDecorations(RawTextDecorations const&) = delete;
        RawTextDecorations& operator=(RawTextDecorations const&) = delete;
        RawTextDecorations(RawTextDecorations&&) = delete;
        RawTextDecorations& operator=(RawTextDecorations&&) = delete;

        /**
         * @brief Makes the markers anew for what the editor shows now. None while the document is not in Raw text.
         */
        void refresh();

      private:
        /**
         * @brief After a scroll: makes the markers anew only when what the editor shows left their window.
         */
        void scrolled();

        /** @brief The Monaco editor that shows the document. */
        Nui::val editor_;
        /** @brief The editor's decorations that hold the markers. */
        Nui::val collection_;
        /** @brief Calls scrolled or refresh when the editor shows other lines or columns. */
        Nui::val subscription_{Nui::val::undefined()};
        /** @brief The document whose markers are shown. */
        Documents::Document const* document_;
        /** @brief The lines and columns the markers were made for, nothing while there are none. */
        std::optional<TextDocument::MarkerWindow> window_{};
        /** @brief Calls refresh when the ending of new lines changes, which decides the marked endings. */
        Nui::ListenRemover<Nui::Observed<TextDocument::LineEnding>> endingListener_;
        /** @brief Calls refresh when the document's lines changed, after their endings followed. */
        Nui::ListenRemover<Nui::Observed<std::uint64_t>> changeListener_;
    };
}
