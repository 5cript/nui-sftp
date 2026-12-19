#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace TextDocument
{
    /**
     * @brief The bytes a hex pattern stands for, empty when it is not one.
     *
     * Groups of hex digits in either case, each optionally prefixed with 0x, separated by spaces, commas, colons or
     * dashes: "0d 0a", "0x0D,0x0A" and "0D0A" are the same two bytes. A group with an odd number of digits makes the
     * whole pattern invalid, as does an empty one.
     */
    std::optional<std::string> parseHexPattern(std::string_view text);

    /**
     * @brief The first match of @p pattern starting at or after @p from, else the first match from the start.
     *
     * Matches may overlap: searching again from a match's offset plus one finds the next one. @p from past the end
     * counts as the end, so the search starts over. Empty when the pattern is empty or nothing matches.
     */
    std::optional<std::size_t> findNext(std::string_view bytes, std::string_view pattern, std::size_t from);

    /**
     * @brief The last match of @p pattern starting before @p before, else the last match in the bytes.
     *
     * @p before past the end counts as the end. Empty when the pattern is empty or nothing matches.
     */
    std::optional<std::size_t> findPrevious(std::string_view bytes, std::string_view pattern, std::size_t before);

    /**
     * @brief The most matches countMatchesBefore counts, as in Monaco's find widget.
     */
    constexpr std::size_t matchCountLimit = 19'999u;

    /**
     * @brief How many matches of @p pattern, overlapping ones included, start before @p before. 0 for an empty
     *        pattern, empty when there are more than matchCountLimit.
     */
    std::optional<std::size_t> countMatchesBefore(std::string_view bytes, std::string_view pattern, std::size_t before);

    /**
     * @brief The number of the match of @p pattern at @p match among all, from 1, as the find widget shows it: the 3
     *        of "3 of 9". Nothing where @p match is no match or its number is past matchCountLimit.
     */
    std::optional<std::size_t> matchNumberOf(std::string_view bytes, std::string_view pattern, std::size_t match);
}
