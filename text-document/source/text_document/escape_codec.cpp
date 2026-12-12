#include <text_document/escape_codec.hpp>

#include "utf8_sequence.hpp"

#include <array>
#include <cstdint>

namespace TextDocument
{
    namespace
    {
        constexpr std::string_view byteOrderMarkBytes = "\xEF\xBB\xBF";
        constexpr std::size_t escapeLength = 3u;
        constexpr char32_t escapeBase = 0xF700u;

        bool isEscape(char32_t codePoint)
        {
            return codePoint >= firstEscape && codePoint <= lastEscape;
        }

        /**
         * @brief Calls @p keep with each range of bytes that stays as it is and @p escape with each range of bytes
         *        written as escapes, in order. A byte order mark at the start is escaped.
         */
        template <typename Keep, typename Escape>
        void walk(std::string_view bytes, Keep&& keep, Escape&& escape)
        {
            std::size_t index = 0;
            if (bytes.starts_with(byteOrderMarkBytes))
            {
                escape(std::size_t{0}, byteOrderMarkBytes.size());
                index = byteOrderMarkBytes.size();
            }

            std::size_t keptFrom = index;
            while (index < bytes.size())
            {
                if (static_cast<unsigned char>(bytes[index]) < 0x80u)
                {
                    ++index;
                    continue;
                }
                const auto sequence = sequenceAt(bytes.substr(index));
                if (sequence.length != 0u && !isEscape(sequence.codePoint))
                {
                    index += sequence.length;
                    continue;
                }
                const auto length = sequence.length == 0u ? std::size_t{1} : sequence.length;
                keep(keptFrom, index);
                escape(index, length);
                index += length;
                keptFrom = index;
            }
            keep(keptFrom, index);
        }

        /**
         * @brief The three UTF-8 bytes of the escape of @p byte.
         */
        std::array<char, escapeLength> escapeOf(unsigned char byte)
        {
            const auto codePoint = escapeBase + byte;
            return {
                static_cast<char>(0xE0u | (codePoint >> 12u)),
                static_cast<char>(0x80u | ((codePoint >> 6u) & 0x3Fu)),
                static_cast<char>(0x80u | (codePoint & 0x3Fu)),
            };
        }
    }

    EscapedText decodeEscaped(std::string_view bytes)
    {
        EscapedText result;
        result.byteOrderMark = bytes.starts_with(byteOrderMarkBytes);
        if (result.byteOrderMark)
            bytes.remove_prefix(byteOrderMarkBytes.size());

        walk(
            bytes,
            [](std::size_t, std::size_t) {},
            [&result](std::size_t, std::size_t length)
            {
                result.escapedBytes += length;
            }
        );
        result.text.reserve(bytes.size() + (escapeLength - 1u) * result.escapedBytes);
        walk(
            bytes,
            [bytes, &text = result.text](std::size_t from, std::size_t to)
            {
                text.append(bytes.substr(from, to - from));
            },
            [bytes, &text = result.text](std::size_t position, std::size_t length)
            {
                for (const auto byte : bytes.substr(position, length))
                {
                    const auto escape = escapeOf(static_cast<unsigned char>(byte));
                    text.append(escape.data(), escape.size());
                }
            }
        );
        return result;
    }

    std::string encodeEscaped(std::string_view text, bool byteOrderMark)
    {
        std::string result;
        result.reserve((byteOrderMark ? byteOrderMarkBytes.size() : 0u) + text.size());
        if (byteOrderMark)
            result.append(byteOrderMarkBytes);
        std::size_t keptFrom = 0;
        for (
            auto lead = text.find('\xEF'); lead != std::string_view::npos && lead + 2u < text.size();
            lead = text.find('\xEF', lead + 1u)
        )
        {
            const auto second = static_cast<unsigned char>(text[lead + 1u]);
            const auto third = static_cast<unsigned char>(text[lead + 2u]);
            if ((second != 0x9Eu && second != 0x9Fu) || (third & 0xC0u) != 0x80u)
                continue;
            result.append(text.substr(keptFrom, lead - keptFrom));
            result.push_back(static_cast<char>(0x80u | ((second & 0x01u) << 6u) | (third & 0x3Fu)));
            keptFrom = lead + escapeLength;
        }
        result.append(text.substr(keptFrom));
        return result;
    }
}
