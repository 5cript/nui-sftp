#pragma once

#include <cstddef>
#include <string_view>

namespace TextDocument
{
    /**
     * @brief A shortest-form UTF-8 sequence: its length in bytes and the code point it encodes.
     */
    struct Utf8Sequence
    {
        std::size_t length{0};
        char32_t codePoint{0};
    };

    /**
     * @brief The shortest-form UTF-8 sequence that @p bytes start with, of length 0 when none does.
     *
     * Overlong forms, surrogates, code points past U+10FFFF and sequences cut short are not shortest-form UTF-8.
     */
    inline Utf8Sequence sequenceAt(std::string_view bytes)
    {
        if (bytes.empty())
            return {};
        const auto byteAt = [bytes](std::size_t offset)
        {
            return char32_t{static_cast<unsigned char>(bytes[offset])};
        };
        const auto continues = [bytes, &byteAt](std::size_t length)
        {
            if (length > bytes.size())
                return false;
            for (std::size_t offset = 1; offset < length; ++offset)
            {
                if ((byteAt(offset) & 0xC0u) != 0x80u)
                    return false;
            }
            return true;
        };
        const auto bits = [&byteAt](std::size_t offset)
        {
            return byteAt(offset) & 0x3Fu;
        };

        const auto lead = byteAt(0u);
        if (lead < 0x80u)
            return {.length = 1u, .codePoint = lead};
        if (lead >= 0xC2u && lead <= 0xDFu && continues(2u))
            return {.length = 2u, .codePoint = ((lead & 0x1Fu) << 6u) | bits(1u)};
        if (lead >= 0xE0u && lead <= 0xEFu && continues(3u))
        {
            const auto codePoint = ((lead & 0x0Fu) << 12u) | (bits(1u) << 6u) | bits(2u);
            if (codePoint < 0x800u || (codePoint >= 0xD800u && codePoint <= 0xDFFFu))
                return {};
            return {.length = 3u, .codePoint = codePoint};
        }
        if (lead >= 0xF0u && lead <= 0xF4u && continues(4u))
        {
            const auto codePoint = ((lead & 0x07u) << 18u) | (bits(1u) << 12u) | (bits(2u) << 6u) | bits(3u);
            if (codePoint < 0x10000u || codePoint > 0x10FFFFu)
                return {};
            return {.length = 4u, .codePoint = codePoint};
        }
        return {};
    }
}
