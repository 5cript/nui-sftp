#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace TextDocument
{
    /**
     * @brief The escape of byte 0x80, the first of the escapes. Byte b from 0x80 to 0xFF is written as U+F700 + b.
     */
    constexpr char32_t firstEscape = 0xF780u;

    /**
     * @brief The escape of byte 0xFF, the last of the escapes.
     */
    constexpr char32_t lastEscape = 0xF7FFu;

    /**
     * @brief Bytes as text for Raw text mode, made by decodeEscaped.
     */
    struct EscapedText
    {
        /**
         * @brief Well-formed UTF-8. Every byte that is not part of shortest-form UTF-8 is written as its escape.
         */
        std::string text;

        /**
         * @brief How many bytes the text holds as escapes.
         */
        std::size_t escapedBytes{0};

        /**
         * @brief Whether the bytes started with a UTF-8 byte order mark. The text leaves it out.
         */
        bool byteOrderMark{false};
    };

    /**
     * @brief Decodes any bytes into well-formed UTF-8, losslessly.
     *
     * Shortest-form UTF-8 is kept, every other byte becomes its escape. A character that is itself in the range of
     * the escapes is escaped byte by byte, so that encodeEscaped gives back the same bytes. One leading byte order
     * mark goes to EscapedText::byteOrderMark; a second one right after it is escaped, because TextDecoder drops a
     * leading U+FEFF.
     */
    EscapedText decodeEscaped(std::string_view bytes);

    /**
     * @brief The bytes that @p text stands for: escapes become their byte, everything else stays as it is.
     *
     * @param text UTF-8 text, as decodeEscaped made it or after edits.
     * @param byteOrderMark Whether to write a UTF-8 byte order mark first.
     */
    std::string encodeEscaped(std::string_view text, bool byteOrderMark);

    /**
     * @brief Calls @p onEscape with the UTF-16 offset and the byte of each escape in the well-formed UTF-8 @p text.
     *
     * @param text Well-formed UTF-8, as decodeEscaped made it or after edits.
     * @param onEscape Called as onEscape(offset, byte), offset in UTF-16 code units from the start of @p text.
     * @return The length of @p text in UTF-16 code units.
     */
    template <typename FunctionT>
    std::size_t forEachEscape(std::string_view text, FunctionT const& onEscape)
    {
        std::size_t offset = 0;
        for (std::size_t index = 0; index < text.size(); ++index)
        {
            const auto byte = static_cast<unsigned char>(text[index]);
            if ((byte & 0xC0u) == 0x80u)
                continue;
            // An escape is EF 9E or EF 9F and a continuation byte: U+F780 to U+F7FF.
            if (byte == 0xEFu && index + 2u < text.size() &&
                (static_cast<unsigned char>(text[index + 1u]) & 0xFEu) == 0x9Eu)
            {
                const auto codePoint = 0xF000u | ((static_cast<unsigned char>(text[index + 1u]) & 0x3Fu) << 6u) |
                    (static_cast<unsigned char>(text[index + 2u]) & 0x3Fu);
                onEscape(offset, static_cast<unsigned char>(codePoint - 0xF700u));
            }
            // Four-byte sequences are two UTF-16 code units, a surrogate pair.
            offset += byte >= 0xF0u ? 2u : 1u;
        }
        return offset;
    }
}
