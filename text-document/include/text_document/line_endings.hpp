#pragma once

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace TextDocument
{
    /**
     * @brief How a line ends. Only the last line of a text has none.
     */
    enum class LineEnding : std::uint8_t
    {
        None,
        Lf,
        CrLf,
        Cr,
    };

    /**
     * @brief Text with every line break as LF, and the ending each line really had.
     */
    struct SplitText
    {
        /**
         * @brief The text with LF as its only line break, as a Raw text model holds it.
         */
        std::string text;

        /**
         * @brief One ending per line of text, the last one LineEnding::None.
         */
        std::vector<LineEnding> endings;
    };

    enum class JoinError
    {
        /**
         * @brief The number of endings is not the number of lines in the text.
         */
        LineCount,

        /**
         * @brief A line before the last has LineEnding::None, or the last line has an ending.
         */
        MisplacedNone,
    };

    /**
     * @brief Splits @p text at CRLF, CR and LF.
     */
    SplitText splitLines(std::string_view text);

    /**
     * @brief Writes each line of @p text, a text with LF as its only line break, with its ending from @p endings.
     */
    std::expected<std::string, JoinError> joinLines(std::string_view text, std::span<LineEnding const> endings);
}
