#pragma once

#include <text_document/byte_search.hpp>
#include <text_document/hex_rows.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace TextDocument::Test
{
    namespace
    {
        /**
         * @brief Every offset where @p pattern starts, compared byte by byte.
         */
        std::vector<std::size_t> referenceMatches(std::string_view bytes, std::string_view pattern)
        {
            std::vector<std::size_t> matches;
            for (std::size_t start = 0; start + pattern.size() <= bytes.size(); ++start)
            {
                bool equal = true;
                for (std::size_t offset = 0; offset < pattern.size(); ++offset)
                    equal = equal && bytes[start + offset] == pattern[offset];
                if (equal)
                    matches.push_back(start);
            }
            return matches;
        }

        std::optional<std::size_t> referenceNext(std::vector<std::size_t> const& matches, std::size_t from)
        {
            for (const auto match : matches)
            {
                if (match >= from)
                    return match;
            }
            if (matches.empty())
                return std::nullopt;
            return matches.front();
        }

        std::optional<std::size_t> referencePrevious(std::vector<std::size_t> const& matches, std::size_t before)
        {
            for (auto match = matches.rbegin(); match != matches.rend(); ++match)
            {
                if (*match < before)
                    return *match;
            }
            if (matches.empty())
                return std::nullopt;
            return matches.back();
        }
    }

    TEST(ByteSearchTests, HexPatternsInEveryNotation)
    {
        EXPECT_EQ(parseHexPattern("0d 0a"), "\r\n");
        EXPECT_EQ(parseHexPattern("0x0D,0x0A"), "\r\n");
        EXPECT_EQ(parseHexPattern("0D0A"), "\r\n");
        EXPECT_EQ(parseHexPattern("0X0d:0x0a"), "\r\n");
        EXPECT_EQ(parseHexPattern(" 0d-0a\t"), "\r\n");
        EXPECT_EQ(parseHexPattern("00 ff, 7F80"), std::string("\x00\xFF\x7F\x80", 4u));
    }

    TEST(ByteSearchTests, InvalidHexPatternsAreRefused)
    {
        for (auto const* text : {"", "  ", ",", "0", "0d 0", "0g", "0x", "0x 0d", "0d;0a", "\xC3\xA4", "0x0d0x0a"})
            EXPECT_FALSE(parseHexPattern(text)) << text;
    }

    TEST(ByteSearchTests, AMatchAcrossARowBoundaryIsFound)
    {
        const auto bytes = std::string(14u, '.') + "four" + std::string(14u, '.');
        ASSERT_NE(formatHexRow(bytes, 0u, BytesPerRow::Sixteen)->ascii.find("fo"), std::string::npos);
        EXPECT_EQ(findNext(bytes, "four", 0u), 14u);
        EXPECT_EQ(findPrevious(bytes, "four", bytes.size()), 14u);
        EXPECT_EQ(findNext(bytes, *parseHexPattern("72 2E"), 0u), 17u);
    }

    TEST(ByteSearchTests, NoMatchAndRefusedSearches)
    {
        const std::string bytes = "abcabc";
        EXPECT_FALSE(findNext(bytes, "abd", 0u));
        EXPECT_FALSE(findPrevious(bytes, "abd", 6u));
        EXPECT_FALSE(findNext(bytes, "abcabca", 0u));
        EXPECT_FALSE(findNext(bytes, "", 0u));
        EXPECT_FALSE(findPrevious(bytes, "", 6u));
        EXPECT_FALSE(findNext("", "a", 0u));
        EXPECT_EQ(countMatchesBefore(bytes, "", 6u), 0u);
        EXPECT_EQ(countMatchesBefore(bytes, "abd", 6u), 0u);
    }

    TEST(ByteSearchTests, AStartPastTheEndCountsAsTheEnd)
    {
        const std::string bytes = "abcabc";
        EXPECT_EQ(findNext(bytes, "a", 7u), 0u);
        EXPECT_EQ(findNext(bytes, "c", 1'000'000u), 2u);
        EXPECT_EQ(findPrevious(bytes, "a", 7u), 3u);
        EXPECT_EQ(findPrevious(bytes, "c", 1'000'000u), 5u);
        EXPECT_EQ(countMatchesBefore(bytes, "a", 1'000'000u), 2u);
    }

    TEST(ByteSearchTests, CountingStopsAtTheLimit)
    {
        const std::string bytes(matchCountLimit + 1u, '\0');
        EXPECT_EQ(countMatchesBefore(bytes, std::string(1u, '\0'), matchCountLimit), matchCountLimit);
        EXPECT_FALSE(countMatchesBefore(bytes, std::string(1u, '\0'), matchCountLimit + 1u));
        EXPECT_EQ(countMatchesBefore(bytes, std::string(2u, '\0'), bytes.size()), matchCountLimit);
        EXPECT_FALSE(countMatchesBefore(bytes + bytes, std::string(1u, '\0'), bytes.size()));
    }

    TEST(ByteSearchTests, OverlappingMatchesAreFoundOneByOne)
    {
        const std::string bytes = "aaaa";
        EXPECT_EQ(findNext(bytes, "aa", 0u), 0u);
        EXPECT_EQ(findNext(bytes, "aa", 1u), 1u);
        EXPECT_EQ(findNext(bytes, "aa", 2u), 2u);
        EXPECT_EQ(findNext(bytes, "aa", 3u), 0u);
        EXPECT_EQ(findNext(bytes, "aa", 4u), 0u);
        EXPECT_EQ(findPrevious(bytes, "aa", 2u), 1u);
        EXPECT_EQ(findPrevious(bytes, "aa", 1u), 0u);
        EXPECT_EQ(findPrevious(bytes, "aa", 0u), 2u);
        EXPECT_EQ(countMatchesBefore(bytes, "aa", 4u), 3u);
        EXPECT_EQ(countMatchesBefore(bytes, "aa", 2u), 2u);
        EXPECT_EQ(countMatchesBefore(bytes, "aa", 0u), 0u);
    }

    TEST(ByteSearchTests, RandomSearchesMatchTheReference)
    {
        std::mt19937 generator{1252u};
        for (int round = 0; round < 2000; ++round)
        {
            std::string bytes(generator() % 40u, '\0');
            for (auto& byte : bytes)
                byte = static_cast<char>(generator() % 3u);
            std::string pattern(1u + generator() % 3u, '\0');
            for (auto& byte : pattern)
                byte = static_cast<char>(generator() % 3u);

            const auto matches = referenceMatches(bytes, pattern);
            for (std::size_t position = 0; position <= bytes.size(); ++position)
            {
                ASSERT_EQ(findNext(bytes, pattern, position), referenceNext(matches, position)) << round;
                ASSERT_EQ(findPrevious(bytes, pattern, position), referencePrevious(matches, position)) << round;
                const auto before = static_cast<std::size_t>(std::ranges::count_if(
                    matches,
                    [position](std::size_t match)
                    {
                        return match < position;
                    }
                ));
                ASSERT_EQ(countMatchesBefore(bytes, pattern, position), before) << round;
            }
        }
    }

    TEST(ByteSearchTests, LongSearchesMatchTheReferenceAroundManyStarts)
    {
        constexpr std::size_t window = 64u * 1024u;
        std::string bytes(3u * window + 100u, '.');
        const std::string pattern = "abc";
        std::vector<std::size_t> placed;
        for (
            const auto at : {std::size_t{0}, window - 2u, window + 5u, 2u * window - 1u, 2u * window + 2u, 3u * window}
        )
        {
            bytes.replace(at, pattern.size(), pattern);
            placed.push_back(at);
        }
        const auto matches = referenceMatches(bytes, pattern);
        ASSERT_EQ(matches, placed);

        std::vector<std::size_t> starts;
        for (const auto match : matches)
        {
            for (std::size_t shift = 0; shift < 4u; ++shift)
            {
                for (int delta = -3; delta <= 3; ++delta)
                {
                    const auto start = static_cast<long long>(match + shift * window) + delta;
                    if (start >= 0 && static_cast<std::size_t>(start) <= bytes.size())
                        starts.push_back(static_cast<std::size_t>(start));
                }
            }
        }
        starts.push_back(bytes.size());
        for (const auto start : starts)
        {
            EXPECT_EQ(findNext(bytes, pattern, start), referenceNext(matches, start)) << start;
            EXPECT_EQ(findPrevious(bytes, pattern, start), referencePrevious(matches, start)) << start;
        }
        EXPECT_FALSE(findPrevious(std::string(3u * window, '.'), pattern, 3u * window));
    }

    TEST(ByteSearchTests, PatternsLongerThanTheSearchWindowAreFoundBackwards)
    {
        constexpr std::size_t window = 64u * 1024u;
        std::string pattern(window + 6u * 1024u, 'x');
        pattern.front() = 'a';
        pattern.back() = 'z';
        std::string bytes(3u * window, '.');
        bytes.replace(10u, pattern.size(), pattern);
        bytes.replace(100'000u, pattern.size(), pattern);

        EXPECT_EQ(findPrevious(bytes, pattern, 100'000u), 10u);
        EXPECT_EQ(findPrevious(bytes, pattern, 100'001u), 100'000u);
        EXPECT_EQ(findPrevious(bytes, pattern, bytes.size()), 100'000u);
        EXPECT_EQ(findPrevious(bytes, pattern, 10u), 100'000u);
        EXPECT_EQ(countMatchesBefore(bytes, pattern, bytes.size()), 2u);
    }

    TEST(ByteSearchTests, AMatchsPositionCountsTheMatchesBeforeIt)
    {
        const std::string bytes = "aaba";
        const auto second = matchPositionOf(bytes, "a", 1u);
        EXPECT_EQ(second.index, 2u);
        EXPECT_EQ(second.total, 3u);
        // Not on a match, past the end or without a pattern there is no index.
        const auto between = matchPositionOf(bytes, "a", 2u);
        EXPECT_FALSE(between.index);
        EXPECT_EQ(between.total, 3u);
        EXPECT_FALSE(matchPositionOf(bytes, "a", 9u).index);
        EXPECT_FALSE(matchPositionOf(bytes, "a", std::nullopt).index);
        EXPECT_FALSE(matchPositionOf(bytes, "ab", 3u).index);
        const auto none = matchPositionOf(bytes, "c", 0u);
        EXPECT_FALSE(none.index);
        EXPECT_EQ(none.total, 0u);
    }

    TEST(ByteSearchTests, AMatchsPositionStopsAtTheLimit)
    {
        const std::string bytes(matchCountLimit + 1u, '\0');
        const std::string pattern(1u, '\0');
        const auto last = matchPositionOf(bytes, pattern, matchCountLimit - 1u);
        EXPECT_EQ(last.index, matchCountLimit);
        EXPECT_FALSE(last.total);
        EXPECT_FALSE(matchPositionOf(bytes, pattern, matchCountLimit).index);
    }
}
