#pragma once

#include <text_document/line_endings.hpp>

#include <cstddef>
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

        bool operator==(EscapeMarker const&) const = default;
    };

    /**
     * @brief The markers of the lines an editor shows.
     */
    struct RawTextMarkers
    {
        std::vector<EndingMarker> endings{};
        std::vector<EscapeMarker> escapes{};
    };

    /**
     * @brief The markers of the lines @p shown of a Raw text model.
     *
     * A line gets an ending marker when its ending is not @p defaultEnding, or when it is one of @p ambiguousLines.
     * Shown lines past the end of @p endings get none.
     *
     * @param shown The lines an editor shows, in any order.
     * @param endings The ending of every line of the model.
     * @param defaultEnding The ending of new lines.
     * @param ambiguousLines The numbers (from 1) of lines whose lone CR comes before an empty line, ascending.
     */
    RawTextMarkers markersFor(
        std::span<ShownLine const> shown,
        std::span<LineEnding const> endings,
        LineEnding defaultEnding,
        std::span<std::size_t const> ambiguousLines
    );
}
