#pragma once

#include <backend/sftp/lookalike_key.hpp>
#include <shared_data/sync/case_fold.hpp>
#include <utility/utf8.hpp>

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace Test
{
    TEST(LookalikeKeyTests, NamesThatSomeFileSystemTakesForOneHaveTheSameKey)
    {
        for (
            auto const& [name, other] : {
                std::pair<std::string_view, std::string_view>{"Notes.TXT", "notes.txt"},
                {"Straße", "STRASSE"},
                {"Stra\u1E9Ee", "strasse"},
                {"\u00FC", "U\u0308"},
                {"\u1EA4n", "\u1EA5n"},
                {"\u1EA5n", "a\u0302\u0301n"},
                {"\u1EC7", "e\u0323\u0302"},
                {"\uD55C\uAE00", "\u1112\u1161\u11AB\u1100\u1173\u11AF"},
                {"\uAC00", "\u1100\u1161"},
                {"\uD7A3", "\u1112\u1175\u11C2"},
                {"\u304C", "\u304B\u3099"},
                {"\u0531", "\u0561"},
                {"\uFB01n", "FIN"},
                {"\u0130", "i"},
                {"\u0131", "I"},
                {"\u212A", "k"},
                {"\u03A3", "\u03C2"},
                {"soft\u00ADhyphen", "SoftHyphen"},
                {"\u10A0", "\u10D0"},
                {"\u2D00", "\u10D0"},
                {"a\u2065", "a\uFFF0"},
                {"a", "a."},
                {"a", "A. ."},
                {"\u00E4 ", "\u00C4"},
            }
        )
            EXPECT_EQ(lookalikeKey(name), lookalikeKey(other)) << name << " and " << other;
    }

    TEST(LookalikeKeyTests, KnowsAllLettersThatASynchronizationKnows)
    {
        for (char32_t codePoint = 1u; codePoint < 0x3000u; ++codePoint)
        {
            const auto letter = Utility::Utf8::encode(std::u32string{codePoint});
            EXPECT_EQ(lookalikeKey(letter), lookalikeKey(SharedData::Sync::caseFoldedName(letter)))
                << static_cast<std::uint32_t>(codePoint);
        }
    }

    TEST(LookalikeKeyTests, OtherNamesHaveKeysOfTheirOwn)
    {
        for (
            auto const& [name, other] : {
                std::pair<std::string_view, std::string_view>{"a", "b"},
                {"a.txt", "atxt"},
                {" a", "a"},
                {".a", "a"},
                {"\uAC00", "\uAC01"},
                {"\u4E00", "\u4E8C"},
                {"stra\xDF"
                 "e",
                    "stra\xDE"
                    "e"},
            }
        )
            EXPECT_NE(lookalikeKey(name), lookalikeKey(other)) << name << " and " << other;
    }
}
