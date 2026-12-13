#include <text_document/escape_codec.hpp>
#include <text_document/raw_text_markers.hpp>

#include <algorithm>
#include <cassert>
#include <cmath>
#include <limits>
#include <utility>
#include <vector>

namespace TextDocument
{
    namespace
    {
        /**
         * @brief The narrowest a column is drawn, in typical character widths. Only zero-width characters are narrower;
         *        escapes behind a long run of them may get no box.
         */
        constexpr double narrowestColumn = 1.0;
        /** @brief The widest a column is drawn, in typical character widths: an escape's box. */
        constexpr double widestColumn = 3.0;

        std::size_t columnsIn(double pixels, double columnWidth)
        {
            return static_cast<std::size_t>(std::floor(std::max(pixels, 0.0) / columnWidth));
        }
    }

    ColumnRange
    visibleColumnsOf(double scrollLeft, double width, double characterWidth, std::optional<std::size_t> renderedColumns)
    {
        assert(characterWidth > 0.0);
        // Column c ends by c times the widest column and starts after c - 1 times the narrowest.
        const auto first = columnsIn(scrollLeft, widestColumn * characterWidth) + 1u;
        auto last = columnsIn(scrollLeft + width, narrowestColumn * characterWidth) + 1u;
        if (renderedColumns)
            last = std::min(last, *renderedColumns);
        return ColumnRange{.first = std::min(first, last), .last = last};
    }

    MarkerWindow markerWindowFor(
        std::span<LineRange const> visible,
        ColumnRange columns,
        std::size_t lineCount,
        std::size_t lineMargin,
        std::size_t columnMargin
    )
    {
        MarkerWindow window{
            .lines = {},
            .columns = {
                .first = columns.first > columnMargin ? columns.first - columnMargin : 1u,
                .last = columns.last > std::numeric_limits<std::size_t>::max() - columnMargin
                    ? std::numeric_limits<std::size_t>::max()
                    : columns.last + columnMargin,
            },
        };
        for (auto const& range : visible)
        {
            const auto first = std::max<std::size_t>(range.first, 1u);
            const auto last = std::min(range.last, lineCount);
            if (first <= last)
                window.lines.push_back(LineRange{.first = first, .last = last});
        }
        if (window.lines.empty())
            return window;
        auto& top = window.lines.front();
        top.first = top.first > lineMargin ? top.first - lineMargin : 1u;
        auto& bottom = window.lines.back();
        bottom.last = std::min(bottom.last + lineMargin, lineCount);
        return window;
    }

    bool covers(MarkerWindow const& window, std::span<LineRange const> visible, ColumnRange columns)
    {
        if (columns.first < window.columns.first || columns.last > window.columns.last)
            return false;
        return std::ranges::all_of(
            visible,
            [&window](LineRange const& range)
            {
                return std::ranges::any_of(
                    window.lines,
                    [&range](LineRange const& decorated)
                    {
                        return decorated.first <= range.first && range.last <= decorated.last;
                    }
                );
            }
        );
    }

    RawTextMarkers markersFor(
        std::span<ShownLine const> shown,
        std::span<LineEnding const> endings,
        LineEnding defaultEnding,
        std::span<std::size_t const> ambiguousLines,
        ColumnRange columns
    )
    {
        RawTextMarkers markers{};
        for (auto const& line : shown)
        {
            assert(line.number >= 1u);
            forEachEscape(
                line.text,
                [&markers, &line, columns](std::size_t offset, unsigned char byte)
                {
                    const auto column = offset + 1u;
                    if (column >= columns.first && column <= columns.last)
                        markers.escapes.push_back(EscapeMarker{.line = line.number, .column = column, .byte = byte});
                }
            );
            if (line.number > endings.size())
                continue;
            const auto ending = endings[line.number - 1u];
            const auto ambiguous = std::ranges::binary_search(ambiguousLines, line.number);
            if (ending != LineEnding::None && (ending != defaultEnding || ambiguous))
                markers.endings.push_back(EndingMarker{.line = line.number, .ending = ending, .ambiguous = ambiguous});
        }
        return markers;
    }

    std::vector<ShownCount> shownCounts(EndingCounts const& counts, LineEnding defaultEnding)
    {
        std::vector<ShownCount> shown;
        for (
            const auto [ending, count] :
            {std::pair{LineEnding::Lf, counts.lf},
                std::pair{LineEnding::CrLf, counts.crLf},
                std::pair{LineEnding::Cr, counts.cr}}
        )
        {
            if (count > 0u)
                shown.push_back(ShownCount{.ending = ending, .count = count});
        }
        if (shown.empty())
            shown.push_back(ShownCount{.ending = defaultEnding, .count = 0u});
        return shown;
    }

    std::optional<std::size_t>
    nextLineEndAfter(std::span<std::size_t const> lines, std::size_t cursorLine, bool cursorBeforeLineEnd)
    {
        if (lines.empty())
            return std::nullopt;
        const auto firstAfter = cursorBeforeLineEnd ? std::ranges::lower_bound(lines, cursorLine)
                                                    : std::ranges::upper_bound(lines, cursorLine);
        if (firstAfter == lines.end())
            return lines.front();
        return *firstAfter;
    }
}
