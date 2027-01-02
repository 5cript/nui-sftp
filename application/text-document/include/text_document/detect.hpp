#pragma once

#include <text_document/line_endings.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace TextDocument
{
    /**
     * @brief The modes a document is shown in.
     */
    enum class DocumentMode : std::uint8_t
    {
        Text,
        RawText,
        Hex,
    };

    /**
     * @brief How many bytes from the start detect looks at to tell binary data from text.
     */
    constexpr std::size_t binarySampleSize = 64u * 1024u;

    /**
     * @brief The mode a document opens in and its ending for new lines, as detect found them.
     */
    struct Detection
    {
        DocumentMode mode{DocumentMode::Text};

        /**
         * @brief In Text the file's one ending, otherwise its most frequent one (a tie goes to LF, then CRLF). Empty
         *        when the bytes hold no line break: the editor setting applies then.
         */
        std::optional<LineEnding> lineEnding;
    };

    /**
     * @brief Picks the mode a document opens in from its bytes.
     *
     * Hex when the first binarySampleSize bytes hold a NUL, or when more than a tenth of them are control bytes: below
     * 0x20 except tab, LF, CR and form feed, and 0x7F. Invalid UTF-8 never makes it Hex, Raw text shows it. Text when
     * all bytes are valid UTF-8 and the line breaks are all LF or all CRLF. Raw text for everything else: mixed
     * endings, a lone CR, invalid UTF-8, and two byte order marks at the start, as the editor would drop the second.
     */
    Detection detect(std::string_view bytes);
}
