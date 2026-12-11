#include <text_document/escape_codec.hpp>

#include <cstdint>
#include <cstring>

namespace TextDocument
{
    namespace
    {
        constexpr std::string_view byteOrderMarkBytes = "\xEF\xBB\xBF";
        constexpr std::size_t escapeLength = 3u;
        constexpr char32_t escapeBase = 0xF700u;

        struct Sequence
        {
            std::size_t length{0};
            char32_t codePoint{0};
        };

        /**
         * @brief The shortest-form UTF-8 sequence at @p input, of length 0 when none starts there.
         */
        Sequence sequenceAt(unsigned char const* input, std::size_t available)
        {
            const auto lead = char32_t{input[0]};
            const auto continues = [input, available](std::size_t length)
            {
                if (length > available)
                    return false;
                for (std::size_t offset = 1; offset < length; ++offset)
                {
                    if ((input[offset] & 0xC0u) != 0x80u)
                        return false;
                }
                return true;
            };
            const auto bits = [input](std::size_t offset)
            {
                return char32_t{input[offset]} & 0x3Fu;
            };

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
            const auto* input = reinterpret_cast<unsigned char const*>(bytes.data());
            std::size_t index = 0;
            if (bytes.starts_with(byteOrderMarkBytes))
            {
                escape(std::size_t{0}, byteOrderMarkBytes.size());
                index = byteOrderMarkBytes.size();
            }

            std::size_t keptFrom = index;
            while (index < bytes.size())
            {
                if (input[index] < 0x80u)
                {
                    ++index;
                    continue;
                }
                const auto sequence = sequenceAt(input + index, bytes.size() - index);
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

        void writeEscape(char*& output, unsigned char byte)
        {
            const auto codePoint = escapeBase + byte;
            output[0] = static_cast<char>(0xE0u | (codePoint >> 12u));
            output[1] = static_cast<char>(0x80u | ((codePoint >> 6u) & 0x3Fu));
            output[2] = static_cast<char>(0x80u | (codePoint & 0x3Fu));
            output += escapeLength;
        }

        void copy(char*& output, std::string_view bytes, std::size_t from, std::size_t to)
        {
            std::memcpy(output, bytes.data() + from, to - from);
            output += to - from;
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
        result.text.resize_and_overwrite(
            bytes.size() + (escapeLength - 1u) * result.escapedBytes,
            [bytes](char* output, std::size_t size)
            {
                walk(
                    bytes,
                    [bytes, &output](std::size_t from, std::size_t to)
                    {
                        copy(output, bytes, from, to);
                    },
                    [bytes, &output](std::size_t position, std::size_t length)
                    {
                        for (std::size_t offset = 0; offset < length; ++offset)
                            writeEscape(output, static_cast<unsigned char>(bytes[position + offset]));
                    }
                );
                return size;
            }
        );
        return result;
    }

    std::string encodeEscaped(std::string_view text, bool byteOrderMark)
    {
        const auto prefix = byteOrderMark ? byteOrderMarkBytes.size() : std::size_t{0};
        std::string result;
        result.resize_and_overwrite(
            prefix + text.size(),
            [text, prefix](char* begin, std::size_t)
            {
                auto* output = begin;
                copy(output, byteOrderMarkBytes, 0u, prefix);
                std::size_t keptFrom = 0;
                for (auto lead = text.find('\xEF'); lead != std::string_view::npos && lead + 2u < text.size();
                     lead = text.find('\xEF', lead + 1u))
                {
                    const auto second = static_cast<unsigned char>(text[lead + 1u]);
                    const auto third = static_cast<unsigned char>(text[lead + 2u]);
                    if ((second != 0x9Eu && second != 0x9Fu) || (third & 0xC0u) != 0x80u)
                        continue;
                    copy(output, text, keptFrom, lead);
                    *output++ = static_cast<char>(0x80u | ((second & 0x01u) << 6u) | (third & 0x3Fu));
                    keptFrom = lead + escapeLength;
                }
                copy(output, text, keptFrom, text.size());
                return static_cast<std::size_t>(output - begin);
            }
        );
        return result;
    }
}
