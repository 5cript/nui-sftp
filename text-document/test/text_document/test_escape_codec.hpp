#pragma once

#include "sample_texts.hpp"

#include <text_document/escape_codec.hpp>

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace TextDocument::Test
{
    namespace
    {
        using namespace std::string_view_literals;

        struct ByteRange
        {
            unsigned char low;
            unsigned char high;
        };

        /**
         * @brief The well-formed UTF-8 byte sequences of Unicode table 3-7, one row per lead byte range.
         */
        const std::vector<std::vector<ByteRange>> wellFormedSequences = {
            {{0x00u, 0x7Fu}},
            {{0xC2u, 0xDFu}, {0x80u, 0xBFu}},
            {{0xE0u, 0xE0u}, {0xA0u, 0xBFu}, {0x80u, 0xBFu}},
            {{0xE1u, 0xECu}, {0x80u, 0xBFu}, {0x80u, 0xBFu}},
            {{0xEDu, 0xEDu}, {0x80u, 0x9Fu}, {0x80u, 0xBFu}},
            {{0xEEu, 0xEFu}, {0x80u, 0xBFu}, {0x80u, 0xBFu}},
            {{0xF0u, 0xF0u}, {0x90u, 0xBFu}, {0x80u, 0xBFu}, {0x80u, 0xBFu}},
            {{0xF1u, 0xF3u}, {0x80u, 0xBFu}, {0x80u, 0xBFu}, {0x80u, 0xBFu}},
            {{0xF4u, 0xF4u}, {0x80u, 0x8Fu}, {0x80u, 0xBFu}, {0x80u, 0xBFu}},
        };

        std::size_t wellFormedLength(std::string_view bytes, std::size_t index)
        {
            for (const auto& row : wellFormedSequences)
            {
                bool matches = index + row.size() <= bytes.size();
                for (std::size_t offset = 0; matches && offset < row.size(); ++offset)
                {
                    const auto byte = static_cast<unsigned char>(bytes[index + offset]);
                    matches = byte >= row[offset].low && byte <= row[offset].high;
                }
                if (matches)
                    return row.size();
            }
            return 0u;
        }

        std::string escapeOf(unsigned char byte)
        {
            const auto codePoint = 0xF700u + byte;
            return {
                static_cast<char>(0xE0u | (codePoint >> 12u)),
                static_cast<char>(0x80u | ((codePoint >> 6u) & 0x3Fu)),
                static_cast<char>(0x80u | (codePoint & 0x3Fu)),
            };
        }

        /**
         * @brief Decodes like decodeEscaped, from table 3-7 instead of by computing code points.
         */
        EscapedText referenceDecode(std::string_view bytes)
        {
            constexpr auto byteOrderMark = "\xEF\xBB\xBF"sv;
            EscapedText result;
            result.byteOrderMark = bytes.starts_with(byteOrderMark);
            if (result.byteOrderMark)
                bytes.remove_prefix(byteOrderMark.size());

            const auto escape = [&result, bytes](std::size_t from, std::size_t length)
            {
                for (std::size_t index = from; index < from + length; ++index)
                    result.text += escapeOf(static_cast<unsigned char>(bytes[index]));
                result.escapedBytes += length;
            };
            std::size_t index = 0;
            if (bytes.starts_with(byteOrderMark))
            {
                escape(0u, byteOrderMark.size());
                index = byteOrderMark.size();
            }
            while (index < bytes.size())
            {
                const auto length = wellFormedLength(bytes, index);
                const auto sequence = bytes.substr(index, length);
                const bool reserved = length == 3u && sequence[0] == '\xEF' && (sequence[1] == '\x9E' || sequence[1] == '\x9F');
                if (length == 0u || reserved)
                    escape(index, length == 0u ? 1u : length);
                else
                    result.text += sequence;
                index += length == 0u ? 1u : length;
            }
            return result;
        }

        bool isWellFormed(std::string_view text)
        {
            for (std::size_t index = 0; index < text.size();)
            {
                const auto length = wellFormedLength(text, index);
                if (length == 0u)
                    return false;
                index += length;
            }
            return true;
        }

        void expectRoundTrip(std::string_view bytes, std::string_view label)
        {
            const auto decoded = decodeEscaped(bytes);
            const auto expected = referenceDecode(bytes);
            EXPECT_EQ(decoded.text, expected.text) << label;
            EXPECT_EQ(decoded.escapedBytes, expected.escapedBytes) << label;
            EXPECT_EQ(decoded.byteOrderMark, expected.byteOrderMark) << label;
            EXPECT_TRUE(isWellFormed(decoded.text)) << label;
            EXPECT_EQ(encodeEscaped(decoded.text, decoded.byteOrderMark), bytes) << label;
        }
    }

    TEST(EscapeCodecTests, SampleTextsRoundTrip)
    {
        for (const auto& [name, bytes] : sampleTexts())
            expectRoundTrip(bytes, name);
    }

    TEST(EscapeCodecTests, ValidTextStaysAsItIs)
    {
        const auto text = "Gr\xC3\xB6\xC3\x9F"
                          "e \xE6\x9D\xB1 \xF0\x9F\x9A\x80\r\n"sv;
        const auto decoded = decodeEscaped(text);
        EXPECT_EQ(decoded.text, text);
        EXPECT_EQ(decoded.escapedBytes, 0u);
        EXPECT_FALSE(decoded.byteOrderMark);
    }

    TEST(EscapeCodecTests, InvalidBytesBecomeTheirEscapes)
    {
        const auto decoded = decodeEscaped("a\xE9"
                                           "b\xC3\x28\xED\xA0\x80\xF0\x9F\x98"sv);
        EXPECT_EQ(
            decoded.text,
            "a" + escapeOf(0xE9u) + "b" + escapeOf(0xC3u) + "(" + escapeOf(0xEDu) + escapeOf(0xA0u) + escapeOf(0x80u) +
                escapeOf(0xF0u) + escapeOf(0x9Fu) + escapeOf(0x98u)
        );
        EXPECT_EQ(decoded.escapedBytes, 8u);
    }

    TEST(EscapeCodecTests, CharactersInTheEscapeRangeAreEscapedByteByByte)
    {
        // U+F780 and U+F7FF are escapes, U+F77F and U+F800 next to them are not.
        const auto bytes = "a\xEF\x9E\x80"
                           "b\xEF\x9F\xBF"
                           "c\xEF\x9D\xBF"
                           "d\xEF\xA0\x80\xFF\xEF\x9E"sv;
        const auto decoded = decodeEscaped(bytes);
        EXPECT_EQ(
            decoded.text,
            "a" + escapeOf(0xEFu) + escapeOf(0x9Eu) + escapeOf(0x80u) + "b" + escapeOf(0xEFu) + escapeOf(0x9Fu) +
                escapeOf(0xBFu) + "c\xEF\x9D\xBF" + "d\xEF\xA0\x80" + escapeOf(0xFFu) + escapeOf(0xEFu) + escapeOf(0x9Eu)
        );
        EXPECT_EQ(decoded.escapedBytes, 9u);
        EXPECT_EQ(encodeEscaped(decoded.text, false), bytes);
    }

    TEST(EscapeCodecTests, OneByteOrderMarkGoesToTheMetadata)
    {
        const auto single = decodeEscaped("\xEF\xBB\xBFx"sv);
        EXPECT_TRUE(single.byteOrderMark);
        EXPECT_EQ(single.text, "x");
        EXPECT_EQ(encodeEscaped("x", true), "\xEF\xBB\xBFx");

        const auto twice = decodeEscaped("\xEF\xBB\xBF\xEF\xBB\xBFx"sv);
        EXPECT_TRUE(twice.byteOrderMark);
        EXPECT_EQ(twice.text, escapeOf(0xEFu) + escapeOf(0xBBu) + escapeOf(0xBFu) + "x");
        EXPECT_EQ(twice.escapedBytes, 3u);

        const auto later = decodeEscaped("x\xEF\xBB\xBF"sv);
        EXPECT_FALSE(later.byteOrderMark);
        EXPECT_EQ(later.text, "x\xEF\xBB\xBF");
    }

    TEST(EscapeCodecTests, EncodeWritesEveryEscapeAsItsByte)
    {
        std::string text;
        std::string bytes;
        for (unsigned int byte = 0x80u; byte <= 0xFFu; ++byte)
        {
            text += escapeOf(static_cast<unsigned char>(byte));
            bytes += static_cast<char>(byte);
        }
        EXPECT_EQ(encodeEscaped(text, false), bytes);
        EXPECT_EQ(encodeEscaped("\xEF\x9E", false), "\xEF\x9E");
    }

    TEST(EscapeCodecTests, FuzzedBytesRoundTrip)
    {
        constexpr std::array<unsigned char, 5> nearEscapes{0xEFu, 0x9Eu, 0x9Fu, 0x80u, 0xBFu};
        constexpr std::array<unsigned char, 3> byteOrderMark{0xEFu, 0xBBu, 0xBFu};
        std::mt19937 generator{252u};
        std::uniform_real_distribution<double> pick{0.0, 1.0};
        for (int run = 0; run < 20000; ++run)
        {
            std::string bytes(generator() % 64u, '\0');
            for (std::size_t index = 0; index < bytes.size(); ++index)
            {
                const auto roll = pick(generator);
                if (roll < 0.05)
                    bytes[index] = static_cast<char>(byteOrderMark[index % 3u]);
                else if (roll < 0.3)
                    bytes[index] = static_cast<char>(generator() % 0x80u);
                else if (roll < 0.5)
                    bytes[index] = static_cast<char>(nearEscapes[generator() % nearEscapes.size()]);
                else
                    bytes[index] = static_cast<char>(generator() % 256u);
            }
            expectRoundTrip(bytes, "fuzz run " + std::to_string(run));
            if (HasFailure())
                return;
        }
    }
}
