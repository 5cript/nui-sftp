#pragma once

#include <text_document/line_endings.hpp>
#include <text_document/raw_text_lines.hpp>

#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace TextDocument
{
    /**
     * @brief A line an editor shows, with its text.
     */
    struct ShownLine
    {
        /**
         * @brief The line's number, counted from 1.
         */
        std::size_t number{1};

        /**
         * @brief The line's text without its line break, UTF-8.
         */
        std::string_view text;
    };

    /**
     * @brief A label after a line whose ending is not the ending of new lines.
     */
    struct EndingMarker
    {
        /**
         * @brief The line's number, counted from 1.
         */
        std::size_t line{1};

        /**
         * @brief The line's ending.
         */
        LineEnding ending{LineEnding::Lf};

        /**
         * @brief The line ends in a lone CR and the next one is empty: saved, the two read back as one CRLF.
         */
        bool ambiguous{false};

        /**
         * @brief Equal when every member is.
         */
        bool operator==(EndingMarker const&) const = default;
    };

    /**
     * @brief A box in place of an escape, with the byte it stands for.
     */
    struct EscapeMarker
    {
        /**
         * @brief The line's number, counted from 1.
         */
        std::size_t line{1};

        /**
         * @brief The escape's column, counted from 1 in UTF-16 code units, as Monaco counts.
         */
        std::size_t column{1};

        /**
         * @brief The byte the escape stands for, 0x80 to 0xFF.
         */
        unsigned char byte{0x80u};

        /**
         * @brief Equal when every member is.
         */
        bool operator==(EscapeMarker const&) const = default;
    };

    /**
     * @brief The markers of the lines an editor shows.
     */
    struct RawTextMarkers
    {
        /**
         * @brief The ending markers, in the order of the shown lines.
         */
        std::vector<EndingMarker> endings{};

        /**
         * @brief The escape markers, in the order of the shown lines and their columns.
         */
        std::vector<EscapeMarker> escapes{};
    };

    /**
     * @brief Lines from @p first to @p last, both included, counted from 1.
     */
    struct LineRange
    {
        std::size_t first{1};
        std::size_t last{1};

        /**
         * @brief Equal when every member is.
         */
        bool operator==(LineRange const&) const = default;
    };

    /**
     * @brief Columns from @p first to @p last, both included, counted from 1 in UTF-16 code units.
     */
    struct ColumnRange
    {
        std::size_t first{1};
        std::size_t last{1};

        /**
         * @brief Equal when every member is.
         */
        bool operator==(ColumnRange const&) const = default;
    };

    /**
     * @brief The lines and columns that get markers.
     */
    struct MarkerWindow
    {
        /**
         * @brief The line ranges, ascending and apart: folded lines between them get none.
         */
        std::vector<LineRange> lines{};

        /**
         * @brief The columns whose escapes get markers. Ending markers do not depend on them.
         */
        ColumnRange columns{};

        /**
         * @brief Equal when every member is.
         */
        bool operator==(MarkerWindow const&) const = default;
    };

    /**
     * @brief The columns that may be on screen in an editor scrolled to @p scrollLeft.
     *
     * A column takes at least one and at most three typical character widths: an escape's box is the widest,
     * zero-width characters are left out. Columns past @p renderedColumns are never drawn.
     *
     * @param scrollLeft The horizontal scroll position in pixels.
     * @param width The width of the text area in pixels.
     * @param characterWidth The width of a typical half-width character in pixels, above 0.
     * @param renderedColumns How many columns of a line the editor draws at most, nothing for all.
     */
    ColumnRange visibleColumnsOf(
        double scrollLeft,
        double width,
        double characterWidth,
        std::optional<std::size_t> renderedColumns
    );

    /**
     * @brief What to give markers for what an editor shows: the visible line ranges, the first and the last one
     *        widened by @p lineMargin within the model's lines, and the columns widened by @p columnMargin.
     *
     * @param visible The visible line ranges, ascending, as Monaco's getVisibleRanges gives them.
     */
    MarkerWindow markerWindowFor(
        std::span<LineRange const> visible,
        ColumnRange columns,
        std::size_t lineCount,
        std::size_t lineMargin,
        std::size_t columnMargin
    );

    /**
     * @brief Whether the markers of @p window hold every visible line and column.
     */
    bool covers(MarkerWindow const& window, std::span<LineRange const> visible, ColumnRange columns);

    /**
     * @brief The markers of the lines @p shown of a Raw text model.
     *
     * A line gets an ending marker when its ending is not @p defaultEnding, or when it is one of @p ambiguousLines.
     * Shown lines past the end of @p endings get none, so a model whose endings are lost can pass none.
     *
     * @param shown The lines an editor shows, in any order, numbered from 1.
     * @param endings The ending of every line of the model.
     * @param defaultEnding The ending of new lines.
     * @param ambiguousLines The numbers (from 1) of lines whose lone CR comes before an empty line, ascending.
     * @param columns Only escapes in these columns get markers.
     */
    RawTextMarkers markersFor(
        std::span<ShownLine const> shown,
        std::span<LineEnding const> endings,
        LineEnding defaultEnding,
        std::span<std::size_t const> ambiguousLines,
        ColumnRange columns
    );

    /**
     * @brief One count of the line endings a Raw text document shows.
     */
    struct ShownCount
    {
        LineEnding ending{LineEnding::Lf};
        std::size_t count{0};

        /**
         * @brief Equal when every member is.
         */
        bool operator==(ShownCount const&) const = default;
    };

    /**
     * @brief The counts to show, LF, CRLF and CR in that order, those above 0. A text without line breaks shows
     *        @p defaultEnding with 0.
     */
    std::vector<ShownCount> shownCounts(EndingCounts const& counts, LineEnding defaultEnding);

    /**
     * @brief The first of @p lines whose end comes after the cursor, from the first again after the last.
     *
     * @param lines Line numbers (from 1), ascending.
     * @param cursorLine The cursor's line.
     * @param cursorBeforeLineEnd Whether the cursor is before the end of its line, which then comes after it.
     * @return Nothing when @p lines is empty.
     */
    std::optional<std::size_t>
    nextLineEndAfter(std::span<std::size_t const> lines, std::size_t cursorLine, bool cursorBeforeLineEnd);
}
