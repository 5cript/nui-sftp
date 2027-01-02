#pragma once

#include <character_set/converter.hpp>
#include <paths/utf8.hpp>

#include <boost/describe/enumerators.hpp>
#include <boost/mp11/algorithm.hpp>
#include <gtest/gtest.h>

#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace CharacterSets::Test
{
    using SharedData::CharacterSet;

    namespace
    {
        std::shared_ptr<Converter const> converterFor(CharacterSet characterSet)
        {
            auto converter = Converter::create(characterSet);
            if (!converter)
            {
                ADD_FAILURE() << converter.error();
                return nullptr;
            }
            return *converter;
        }

        std::vector<CharacterSet> legacySets()
        {
            std::vector<CharacterSet> sets{};
            boost::mp11::mp_for_each<boost::describe::describe_enumerators<CharacterSet>>(
                [&sets](auto enumerator)
                {
                    if (enumerator.value != CharacterSet::Utf8)
                        sets.push_back(enumerator.value);
                }
            );
            return sets;
        }

        struct Sample
        {
            CharacterSet characterSet{};
            std::string bytes{};
            std::string text{};
        };
    }

    class ConverterSampleTests : public ::testing::TestWithParam<Sample>
    {};

    TEST_P(ConverterSampleTests, ConvertsBothWays)
    {
        auto const& [characterSet, bytes, text] = GetParam();
        const auto converter = converterFor(characterSet);
        ASSERT_TRUE(converter);
        EXPECT_EQ(converter->decode(bytes), text);
        EXPECT_EQ(converter->encode(text), bytes);
    }

    INSTANTIATE_TEST_SUITE_P(
        Sets,
        ConverterSampleTests,
        ::testing::Values(
            Sample{CharacterSet::Windows1250, "\xBE\xE8", "ľč"},
            Sample{CharacterSet::Windows1251, "\xCF\xF0\xE8\xE2\xE5\xF2 \xFF.txt", "Привет я.txt"},
            Sample{CharacterSet::Windows1252, "\x80 \xFC\xDF\xFF", "€ üßÿ"},
            Sample{CharacterSet::Windows1253, "\xE1\xE2\xE3", "αβγ"},
            Sample{CharacterSet::Windows1254, "\xF0\xFD\xFE", "ğış"},
            Sample{CharacterSet::Windows1255, "\xF9\xEC\xE5\xED", "שלום"},
            Sample{CharacterSet::Windows1256, "\xD3\xE1\xC7\xE3", "سلام"},
            Sample{CharacterSet::Windows1257, "\xE0\xE8\xF8", "ąčų"},
            Sample{CharacterSet::Windows1258, "\xD0\xF5\xFE", "Đơ₫"},
            Sample{CharacterSet::Windows1258, "Vi\xEA\xF2t \xF0\xFD\xF5\xCCng.txt", "Việt đường.txt"},
            Sample{CharacterSet::Iso8859_1, "\xE9\xF1\xFF", "éñÿ"},
            Sample{CharacterSet::Iso8859_2, "\xB5\xE8", "ľč"},
            Sample{CharacterSet::Iso8859_3, "\xE6\xFE", "ĉŝ"},
            Sample{CharacterSet::Iso8859_4, "\xB1\xE8", "ąč"},
            Sample{CharacterSet::Iso8859_5, "\xBF\xE0\xD8", "При"},
            Sample{CharacterSet::Iso8859_6, "\xD3\xE4\xC7\xE5", "سلام"},
            Sample{CharacterSet::Iso8859_7, "\xE1\xE2\xE3", "αβγ"},
            Sample{CharacterSet::Iso8859_8, "\xF9\xEC\xE5\xED", "שלום"},
            Sample{CharacterSet::Iso8859_9, "\xF0\xFD\xFE", "ğış"},
            Sample{CharacterSet::Iso8859_13, "\xE0\xE8\xF8", "ąčų"},
            Sample{CharacterSet::Iso8859_15, "\xA4\xBD", "€œ"},
            Sample{CharacterSet::ShiftJis, "\x93\xFA\x96{\xB1.txt", "日本ｱ.txt"},
            // The IBM extensions have two spellings, Windows writes this one.
            Sample{CharacterSet::ShiftJis, "\xFA\x5C\x81\xE0", "纊≒"}
        )
    );

    TEST(ConverterTests, EverySetHasItsOwnTable)
    {
        std::set<std::string> texts{};
        std::string bytes{};
        for (unsigned int byte = 0x80u; byte <= 0xFFu; ++byte)
            bytes.push_back(static_cast<char>(byte));
        for (const auto characterSet : legacySets())
        {
            const auto converter = converterFor(characterSet);
            ASSERT_TRUE(converter);
            texts.insert(converter->decode(bytes));
        }
        EXPECT_EQ(texts.size(), legacySets().size());
    }

    TEST(ConverterTests, VietnameseLettersAreWrittenAlikeComposedAndDecomposed)
    {
        const auto converter = converterFor(CharacterSet::Windows1258);
        ASSERT_TRUE(converter);
        EXPECT_EQ(converter->encode("Tiếng"), "Ti\xEA\xECng");
        EXPECT_EQ(converter->encode("Tiê\u0301ng"), "Ti\xEA\xECng");
        // A letter the set has as one byte keeps the bytes the server sent.
        EXPECT_EQ(converter->encode("á"), "\xE1");
        EXPECT_EQ(converter->decode("a\xEC"), "a\u0301");
    }

    TEST(ConverterTests, AsciiStaysInEverySet)
    {
        std::string ascii{};
        for (char character = 0; character < 0x7F; ++character)
            ascii.push_back(character);
        ascii.push_back('\x7F');
        for (const auto characterSet : legacySets())
        {
            SCOPED_TRACE(static_cast<int>(characterSet));
            const auto converter = converterFor(characterSet);
            ASSERT_TRUE(converter);
            EXPECT_EQ(converter->decode(ascii), ascii);
            EXPECT_EQ(converter->encode(ascii), ascii);
        }
    }

    TEST(ConverterTests, WhateverDecodesNamesTheSameBytesAgain)
    {
        for (const auto characterSet : legacySets())
        {
            SCOPED_TRACE(static_cast<int>(characterSet));
            const auto converter = converterFor(characterSet);
            ASSERT_TRUE(converter);
            const auto check = [&converter](std::string const& bytes)
            {
                const auto text = converter->decode(bytes);
                if (Paths::isValidUtf8(text))
                    EXPECT_EQ(converter->encode(text), bytes);
                else
                    EXPECT_NE(text.find(Converter::undecodable), std::string::npos);
            };
            for (unsigned int lead = 0u; lead <= 0xFFu; ++lead)
            {
                check(std::string(1u, static_cast<char>(lead)));
                for (unsigned int trail = 0u; trail <= 0xFFu; ++trail)
                    check(std::string{static_cast<char>(lead), static_cast<char>(trail)});
            }
        }
    }

    TEST(ConverterTests, ShiftJisCharactersMayEndInAnAsciiByte)
    {
        const auto converter = converterFor(CharacterSet::ShiftJis);
        ASSERT_TRUE(converter);
        // The second bytes are '\' and '|'.
        EXPECT_EQ(converter->decode("\x95\x5C\x83\x7C"), "表ポ");
        EXPECT_EQ(converter->encode("表ポ"), "\x95\x5C\x83\x7C");
    }

    TEST(ConverterTests, BytesThatAreNoCharacterMakeTheTextInvalid)
    {
        const auto windows = converterFor(CharacterSet::Windows1252);
        ASSERT_TRUE(windows);
        EXPECT_EQ(
            windows->decode(
                "a\x81"
                "b\xFC"
            ),
            "a\xFF"
            "bü"
        );

        const auto shiftJis = converterFor(CharacterSet::ShiftJis);
        ASSERT_TRUE(shiftJis);
        EXPECT_EQ(shiftJis->decode("a\x93"), "a\xFF");
        EXPECT_EQ(shiftJis->decode("\x93/b"), "\xFF/b");
    }

    TEST(ConverterTests, CharactersTheSetLacksAreNotReplaced)
    {
        const auto converter = converterFor(CharacterSet::Windows1252);
        ASSERT_TRUE(converter);
        EXPECT_EQ(converter->encode("名前.txt"), std::nullopt);
        EXPECT_EQ(converter->encode("Ā"), std::nullopt);
        EXPECT_EQ(converter->encode("😀"), std::nullopt);
        EXPECT_EQ(converter->encode("\xFC"), std::nullopt);
    }

    TEST(ConverterTests, Utf8NeedsNoConverter)
    {
        EXPECT_FALSE(Converter::create(CharacterSet::Utf8));
    }
}
