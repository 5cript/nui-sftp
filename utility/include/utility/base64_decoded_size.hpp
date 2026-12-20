#pragma once

#include <cstddef>
#include <string_view>

namespace Utility
{
    /**
     * @brief How many bytes padded base64 text decodes to, without decoding it.
     * @param encodedSize The length of the text.
     * @param ending The end of the text, its last two characters are enough.
     */
    constexpr std::size_t base64DecodedSize(std::size_t encodedSize, std::string_view ending) noexcept
    {
        std::size_t padding = 0u;
        if (ending.ends_with("=="))
            padding = 2u;
        else if (ending.ends_with('='))
            padding = 1u;
        const auto whole = encodedSize / 4u * 3u;
        return whole < padding ? 0u : whole - padding;
    }

    /**
     * @brief How many bytes the padded base64 text @p encoded decodes to, without decoding it.
     */
    constexpr std::size_t base64DecodedSize(std::string_view encoded) noexcept
    {
        return base64DecodedSize(encoded.size(), encoded);
    }
}
