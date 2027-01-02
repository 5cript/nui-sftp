#pragma once

#include <text_document/line_endings.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <span>
#include <string_view>
#include <vector>

namespace TextDocument
{
    /**
     * @brief One change of a Monaco content change event, in the coordinates of the text before the event.
     */
    struct ContentChange
    {
        /**
         * @brief First line of the replaced range, counted from 1 like Monaco does.
         */
        std::size_t startLine{1};

        /**
         * @brief Column of the range start, counted from 1. Orders changes that start on the same line.
         */
        std::size_t startColumn{1};

        /**
         * @brief Last line of the replaced range, counted from 1.
         */
        std::size_t endLine{1};

        /**
         * @brief The inserted text, LF as its only line break.
         */
        std::string_view text;
    };

    enum class TableError
    {
        /**
         * @brief A change reaches past the last line, ends before it starts, or starts on a line before the end
         *        line of a change ahead of it.
         */
        InvalidChange,

        /**
         * @brief Undo or redo asked for a version that is not in the history.
         */
        UnknownVersion,
    };

    /**
     * @brief The ending of every line of a Raw text model, whose text has LF as its only line break.
     *
     * Edits splice the endings: lines a change swallows lose theirs, every line break it inserts gets the default
     * ending. A change that inserts as many line breaks as it swallows keeps their endings in order, so that one
     * edit over many lines (a case change, a regex replace, a formatter, Monaco's replace of the whole text) leaves
     * the endings alone. Undo and redo replay the recorded splices up to a version id instead of reading the change, so
     * undoing gives back the exact endings the lines had.
     */
    class TerminatorTable
    {
      public:
        /**
         * @brief A table at @p version with the endings of a freshly split text.
         *
         * @param endings One per line, the last one LineEnding::None, as splitLines gives them.
         * @param defaultEnding The ending of line breaks that edits insert.
         * @param version The model's version id for @p endings (Monaco's alternative version id).
         */
        TerminatorTable(std::vector<LineEnding> endings, LineEnding defaultEnding, std::uint64_t version);

        /**
         * @brief Applies the changes of one edit and records it. Drops what could be redone.
         *
         * @param changes The changes of one content change event, in any order.
         * @param version The model's version id after the edit.
         */
        std::expected<void, TableError> edit(std::span<ContentChange const> changes, std::uint64_t version);

        /**
         * @brief Reverts recorded edits until the table is at @p version. Leaves the table unchanged on error.
         */
        std::expected<void, TableError> undo(std::uint64_t version);

        /**
         * @brief Reapplies undone edits until the table is at @p version. Leaves the table unchanged on error.
         */
        std::expected<void, TableError> redo(std::uint64_t version);

        /**
         * @brief Lines whose lone CR is followed by an empty line ending in LF. Saved, the two read back as one CRLF.
         *
         * @param isLineEmpty Tells for a line number (from 1) whether that line has no text.
         * @return The numbers (from 1) of the lines ending in the lone CR.
         */
        std::vector<std::size_t> ambiguousLines(std::function<bool(std::size_t)> const& isLineEmpty) const;

        std::span<LineEnding const> endings() const;
        std::size_t lineCount() const;
        std::uint64_t version() const;
        LineEnding defaultEnding() const;
        void defaultEnding(LineEnding ending);

      private:
        struct Splice
        {
            std::size_t index{0};
            std::vector<LineEnding> removed{};
            std::size_t insertedCount{0};
            LineEnding inserted{LineEnding::Lf};
        };

        struct Record
        {
            std::uint64_t before{0};
            std::uint64_t after{0};
            std::vector<Splice> splices{};
        };

        std::expected<std::vector<Splice>, TableError> splicesFor(std::span<ContentChange const> changes) const;
        void apply(Record const& record);
        void revert(Record const& record);

      private:
        std::vector<LineEnding> endings_;
        LineEnding defaultEnding_;
        std::uint64_t version_;
        std::vector<Record> records_;
        std::size_t position_;
    };
}
