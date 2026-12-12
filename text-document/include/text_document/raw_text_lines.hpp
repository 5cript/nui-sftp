#pragma once

#include <text_document/line_endings.hpp>
#include <text_document/terminator_table.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace TextDocument
{
    /**
     * @brief One change of a Monaco content change event, in the coordinates of the text before the event.
     */
    struct ModelChange
    {
        /**
         * @brief First line of the replaced range, counted from 1.
         */
        std::size_t startLine{1};

        /**
         * @brief Column of the range start, counted from 1.
         */
        std::size_t startColumn{1};

        /**
         * @brief Last line of the replaced range, counted from 1.
         */
        std::size_t endLine{1};

        /**
         * @brief Where the replaced range starts, in UTF-16 code units from the start of the text.
         */
        std::size_t rangeOffset{0};

        /**
         * @brief The length of the replaced range in UTF-16 code units.
         */
        std::size_t rangeLength{0};

        /**
         * @brief The inserted text, UTF-8 with LF as its only line break.
         */
        std::string text;
    };

    /**
     * @brief One edit Monaco was asked to apply, before it merges a thousand or more of them into one change.
     */
    struct EditOperation
    {
        /**
         * @brief First line of the replaced range, counted from 1.
         */
        std::size_t startLine{1};

        /**
         * @brief Column of the range start, counted from 1.
         */
        std::size_t startColumn{1};

        /**
         * @brief Last line of the replaced range, counted from 1.
         */
        std::size_t endLine{1};

        /**
         * @brief The inserted text, with any line breaks: Monaco turns each CRLF, CR and LF into one LF.
         */
        std::string text;
    };

    enum class ChangeKind
    {
        /**
         * @brief An edit, its changes in the coordinates of the text before it.
         */
        Edit,

        /**
         * @brief An undo, back to the event's version.
         */
        Undo,

        /**
         * @brief A redo, forward to the event's version.
         */
        Redo,

        /**
         * @brief The whole text was replaced, as setValue does. Never fits the endings, nor are escapes followed.
         */
        Flush,

        /**
         * @brief The model's line break changed, as setEOL does. A Raw text model keeps LF, so it never fits the
         *        endings; the escapes follow its changes.
         */
        LineBreakChange,
    };

    /**
     * @brief A Monaco content change event and the model's state after it.
     */
    struct ModelChangeEvent
    {
        /**
         * @brief The event's changes, in the coordinates of the text before it.
         */
        std::vector<ModelChange> changes{};

        /**
         * @brief What made the event.
         */
        ChangeKind kind{ChangeKind::Edit};

        /**
         * @brief Monaco's alternative version id after the event.
         */
        std::uint64_t version{0};

        /**
         * @brief The model's line count after the event.
         */
        std::size_t lineCount{1};
    };

    /**
     * @brief How many lines end in each line ending.
     */
    struct EndingCounts
    {
        /**
         * @brief Lines ending in LF.
         */
        std::size_t lf{0};

        /**
         * @brief Lines ending in CRLF.
         */
        std::size_t crLf{0};

        /**
         * @brief Lines ending in a lone CR.
         */
        std::size_t cr{0};

        /**
         * @brief Equal when every member is.
         */
        bool operator==(EndingCounts const&) const = default;
    };

    /**
     * @brief The line ending Text gives every line of a Raw text whose new lines end in @p newLineEnding: that
     *        ending. Nothing for a lone CR, which Text does not have.
     */
    std::optional<LineEnding> textEndingFor(LineEnding newLineEnding);

    /**
     * @brief How many of the lines @p counts counts end in another ending than @p ending.
     */
    std::size_t endingsOtherThan(EndingCounts const& counts, LineEnding ending);

    /**
     * @brief The line endings and the escaped characters of a Raw text model, kept in step with its change events.
     *
     * Once an event does not fit (a coding error, or a Monaco that behaves differently), the endings are lost for
     * good and every later event is refused too: the text can no longer be saved byte for byte. The escapes still
     * follow every event but a flush: they depend only on the changes' offsets and texts.
     */
    class RawTextLines
    {
      public:
        /**
         * @param text The model's text, LF as its only line break.
         * @param endings One per line of @p text, as splitLines gives them. With another number of them the endings
         *                are lost from the start.
         * @param defaultEnding The ending of line breaks that edits insert.
         * @param version The model's alternative version id for @p text.
         */
        RawTextLines(
            std::string_view text,
            std::vector<LineEnding> endings,
            LineEnding defaultEnding,
            std::uint64_t version
        );

        /**
         * @brief Follows one content change event.
         *
         * @param operations The operations of the edit, when Monaco merged more of them than the event has changes.
         *                   Their line breaks are counted instead of the merged change's, whose text would give every
         *                   line break in between the default ending.
         * @return False once the endings are lost: the event does not fit them, or an earlier one did not.
         */
        bool accept(ModelChangeEvent const& event, std::span<EditOperation const> operations);

        /**
         * @brief Whether every event so far fitted, so that the endings are those of the model's lines.
         */
        bool tracking() const;

        /**
         * @brief The ending of each line, the last one LineEnding::None.
         */
        std::span<LineEnding const> endings() const;

        /**
         * @brief How many lines end in LF, CRLF and a lone CR.
         */
        EndingCounts endingCounts() const;

        /**
         * @brief Lines whose lone CR is followed by an empty line ending in LF, see TerminatorTable::ambiguousLines.
         */
        std::vector<std::size_t> ambiguousLines(std::function<bool(std::size_t)> const& isLineEmpty) const;

        /**
         * @brief How many characters of the text are escapes, the escaped bytes and escapes typed or pasted.
         */
        std::size_t escapedCount() const;

        /**
         * @brief Where the escapes are, in UTF-16 code units from the start of the text, ascending.
         */
        std::span<std::size_t const> escapeOffsets() const;

        /**
         * @brief The ending of line breaks that edits insert.
         */
        LineEnding defaultEnding() const;
        void defaultEnding(LineEnding ending);

      private:
        bool acceptEdit(ModelChangeEvent const& event, std::span<EditOperation const> operations);
        void moveEscapes(std::span<ModelChange const> changes);

      private:
        TerminatorTable table_;
        /** @brief The UTF-16 offsets of the escapes in the text, ascending. */
        std::vector<std::size_t> escapeOffsets_;
        bool tracking_;
    };

    /**
     * @brief Whether a code point is one of the escapes, U+F780 to U+F7FF.
     */
    bool isEscape(char32_t codePoint);
}
