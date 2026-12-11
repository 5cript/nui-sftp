#pragma once

#include "sample_texts.hpp"

#include <text_document/line_endings.hpp>

#include <gtest/gtest.h>

#include <cstddef>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace TextDocument::Test
{
    namespace
    {
        /**
         * @brief Splits character by character, without searching.
         */
        SplitText referenceSplit(std::string_view text)
        {
            SplitText result;
            for (std::size_t index = 0; index < text.size(); ++index)
            {
                if (text[index] == '\n')
                {
                    result.text += '\n';
                    result.endings.push_back(LineEnding::Lf);
                }
                else if (text[index] == '\r' && index + 1u < text.size() && text[index + 1u] == '\n')
                {
                    result.text += '\n';
                    result.endings.push_back(LineEnding::CrLf);
                    ++index;
                }
                else if (text[index] == '\r')
                {
                    result.text += '\n';
                    result.endings.push_back(LineEnding::Cr);
                }
                else
                {
                    result.text += text[index];
                }
            }
            result.endings.push_back(LineEnding::None);
            return result;
        }

        void expectSplitAndJoin(std::string_view text, std::string_view label)
        {
            const auto split = splitLines(text);
            const auto expected = referenceSplit(text);
            EXPECT_EQ(split.text, expected.text) << label;
            EXPECT_EQ(split.endings, expected.endings) << label;
            EXPECT_EQ(joinLines(split.text, split.endings), text) << label;
        }
    }

    TEST(LineEndingsTests, SampleTextsSplitAndJoinBack)
    {
        for (auto const& [name, bytes] : sampleTexts())
            expectSplitAndJoin(bytes, name);
    }

    TEST(LineEndingsTests, EveryEndingIsRecognized)
    {
        const auto split = splitLines("a\nb\r\nc\rd");
        EXPECT_EQ(split.text, "a\nb\nc\nd");
        EXPECT_EQ(split.endings, (std::vector{LineEnding::Lf, LineEnding::CrLf, LineEnding::Cr, LineEnding::None}));
    }

    TEST(LineEndingsTests, BreaksAtTheEdges)
    {
        for (const auto text : {"", "\r", "\n", "\r\n", "\r\r\n", "\n\r", "\r\r", "x\r", "\rx", "\r\n\r\n\n\r"})
            expectSplitAndJoin(text, text);
    }

    TEST(LineEndingsTests, RandomBreaksSplitAndJoinBack)
    {
        std::mt19937 generator{1252u};
        constexpr std::string_view alphabet = "ab\r\n";
        for (int run = 0; run < 5000; ++run)
        {
            std::string text(generator() % 64u, ' ');
            for (auto& character : text)
                character = alphabet[generator() % alphabet.size()];
            expectSplitAndJoin(text, text);
        }
    }

    TEST(LineEndingsTests, JoinRefusesEndingsThatDoNotFitTheText)
    {
        EXPECT_EQ(joinLines("a\nb", std::vector{LineEnding::None}).error(), JoinError::LineCount);
        EXPECT_EQ(
            joinLines("a\nb", std::vector{LineEnding::Lf, LineEnding::Lf, LineEnding::None}).error(),
            JoinError::LineCount
        );
        EXPECT_EQ(joinLines("a", std::vector<LineEnding>{}).error(), JoinError::LineCount);
        EXPECT_EQ(joinLines("a\nb", std::vector{LineEnding::None, LineEnding::None}).error(), JoinError::MisplacedNone);
        EXPECT_EQ(joinLines("a\nb", std::vector{LineEnding::Lf, LineEnding::Cr}).error(), JoinError::MisplacedNone);
    }
}
