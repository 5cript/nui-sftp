#pragma once

#include <text_document/detect.hpp>

#include <gtest/gtest.h>

#include <cstddef>
#include <optional>
#include <string>

namespace TextDocument::Test
{
    namespace
    {
        void expectDetection(std::string const& bytes, DocumentMode mode, std::optional<LineEnding> ending)
        {
            const auto detection = detect(bytes);
            EXPECT_EQ(detection.mode, mode);
            EXPECT_EQ(detection.lineEnding, ending);
        }

        /**
         * @brief binarySampleSize bytes of text with @p suspicious control bytes in it, then @p tail.
         */
        std::string sampleWithControlBytes(std::size_t suspicious, std::string const& tail = "")
        {
            std::string bytes(binarySampleSize, 'a');
            for (std::size_t index = 0; index < suspicious; ++index)
                bytes[index * 2u] = '\x01';
            return bytes + tail;
        }
    }

    TEST(DetectTests, OneEndingInValidUtf8IsText)
    {
        expectDetection("one\ntwo\nthree\n", DocumentMode::Text, LineEnding::Lf);
        expectDetection("one\r\ntwo\r\nthree", DocumentMode::Text, LineEnding::CrLf);
        expectDetection(
            "Gr\xC3\xB6\xC3\x9F"
            "e \xE2\x82\xAC \xF0\x9F\x98\x80\n",
            DocumentMode::Text,
            LineEnding::Lf
        );
        expectDetection(
            "\xEF\xBB\xBF"
            "bom\r\n",
            DocumentMode::Text,
            LineEnding::CrLf
        );
        expectDetection("\ttabs\fand form feeds\t\n", DocumentMode::Text, LineEnding::Lf);
        expectDetection("line\xE2\x80\xA8separator\xE2\x80\xA9paragraph\n", DocumentMode::Text, LineEnding::Lf);
    }

    TEST(DetectTests, TwoByteOrderMarksAreRawText)
    {
        expectDetection(
            "\xEF\xBB\xBF\xEF\xBB\xBF"
            "x\n",
            DocumentMode::RawText,
            LineEnding::Lf
        );
        expectDetection(
            "\xEF\xBB\xBF"
            "x\xEF\xBB\xBF\n",
            DocumentMode::Text,
            LineEnding::Lf
        );
    }

    TEST(DetectTests, NoLineBreakLeavesTheEndingToTheSetting)
    {
        expectDetection("", DocumentMode::Text, std::nullopt);
        expectDetection("one line", DocumentMode::Text, std::nullopt);
        expectDetection(std::string{"\xFF\x00", 2u}, DocumentMode::Hex, std::nullopt);
    }

    TEST(DetectTests, MixedEndingsAndLoneCrAreRawText)
    {
        expectDetection("one\ntwo\r\nthree\n", DocumentMode::RawText, LineEnding::Lf);
        expectDetection("one\r\ntwo\nthree\r\n", DocumentMode::RawText, LineEnding::CrLf);
        expectDetection("one\ntwo\r", DocumentMode::RawText, LineEnding::Lf);
        expectDetection("a\rb\rc\r", DocumentMode::RawText, LineEnding::Cr);
        expectDetection("a\r\nb\rc\r", DocumentMode::RawText, LineEnding::Cr);
        expectDetection("a\r\n\r", DocumentMode::RawText, LineEnding::CrLf);
    }

    TEST(DetectTests, TiesGoToLfThenCrLf)
    {
        expectDetection("a\nb\r\nc\rd", DocumentMode::RawText, LineEnding::Lf);
        expectDetection("a\r\nb\rc", DocumentMode::RawText, LineEnding::CrLf);
    }

    TEST(DetectTests, InvalidUtf8IsRawText)
    {
        expectDetection(
            "Le caf\xE9 au lait et la cr\xE8me br\xFBl\xE9"
            "e sont tr\xE8s bons, merci.\n",
            DocumentMode::RawText,
            LineEnding::Lf
        );
        expectDetection(std::string(100u, 'a') + "\xC0\xAF\n", DocumentMode::RawText, LineEnding::Lf);
        expectDetection(std::string(100u, 'a') + "\xED\xA0\x80\n", DocumentMode::RawText, LineEnding::Lf);
        expectDetection(std::string(100u, 'a') + "\xF4\x90\x80\x80\n", DocumentMode::RawText, LineEnding::Lf);
        expectDetection(std::string(100u, 'a') + "\xE2\x82", DocumentMode::RawText, std::nullopt);
    }

    TEST(DetectTests, NulInTheSampleIsHex)
    {
        expectDetection(std::string{"text\n\0", 6u}, DocumentMode::Hex, LineEnding::Lf);
        expectDetection(std::string{"\xFF\xFEo\0n\0e\0\n\0", 10u}, DocumentMode::Hex, LineEnding::Lf);

        auto lastInSample = std::string(binarySampleSize, 'a') + "\n";
        lastInSample[binarySampleSize - 1u] = '\0';
        expectDetection(lastInSample, DocumentMode::Hex, LineEnding::Lf);
    }

    TEST(DetectTests, NulAfterTheSampleDoesNotMakeItHex)
    {
        expectDetection(
            std::string(binarySampleSize, 'a') + std::string{"\0\n", 2u}, DocumentMode::Text, LineEnding::Lf
        );
    }

    TEST(DetectTests, ControlBytesOverATenthAreHex)
    {
        expectDetection(std::string(90u, 'a') + std::string(10u, '\x1B'), DocumentMode::Text, std::nullopt);
        expectDetection(std::string(89u, 'a') + std::string(11u, '\x1B'), DocumentMode::Hex, std::nullopt);
        expectDetection(std::string(89u, 'a') + std::string(11u, '\x7F'), DocumentMode::Hex, std::nullopt);
        expectDetection(std::string(50u, '\t') + std::string(50u, '\f'), DocumentMode::Text, std::nullopt);
    }

    TEST(DetectTests, InvalidUtf8NeverMakesItHex)
    {
        expectDetection(
            "Gr\xF6\xDF"
            "e: 12\nMa\xDF: 3\n",
            DocumentMode::RawText,
            LineEnding::Lf
        );
        expectDetection(std::string(100u, '\xFF'), DocumentMode::RawText, std::nullopt);
        expectDetection(std::string(binarySampleSize, '\x80') + "\r\n", DocumentMode::RawText, LineEnding::CrLf);
        expectDetection(std::string(89u, '\xE9') + std::string(11u, '\x01'), DocumentMode::Hex, std::nullopt);
        expectDetection(
            std::string(80u, '\xE9') + std::string(10u, '\x01') + std::string(10u, 'a'),
            DocumentMode::RawText,
            std::nullopt
        );
    }

    TEST(DetectTests, OnlyTheSampleCountsTowardsTheThreshold)
    {
        const auto atThreshold = binarySampleSize / 10u;
        expectDetection(sampleWithControlBytes(atThreshold), DocumentMode::Text, std::nullopt);
        expectDetection(sampleWithControlBytes(atThreshold + 1u), DocumentMode::Hex, std::nullopt);
        expectDetection(
            sampleWithControlBytes(atThreshold, std::string(binarySampleSize, '\x01')), DocumentMode::Text, std::nullopt
        );
        expectDetection(
            sampleWithControlBytes(atThreshold, std::string(binarySampleSize, '\xFF')),
            DocumentMode::RawText,
            std::nullopt
        );
    }
}
