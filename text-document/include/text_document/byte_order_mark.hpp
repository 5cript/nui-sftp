#pragma once

#include <string>
#include <string_view>

namespace TextDocument
{
    struct MarkedText
    {
        /** @brief The bytes started with a UTF-8 byte order mark. */
        bool byteOrderMark{false};
        /** @brief The bytes without it. */
        std::string_view text{};
    };

    /**
     * @brief Takes one UTF-8 byte order mark off the start of @p bytes, as a Text model holds them.
     */
    MarkedText splitByteOrderMark(std::string_view bytes);

    /**
     * @brief @p text with a UTF-8 byte order mark first when @p byteOrderMark, as a Text model saves it.
     */
    std::string joinByteOrderMark(bool byteOrderMark, std::string_view text);
}
