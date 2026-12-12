#pragma once

#include <text_document/hex_view.hpp>

#include <gtest/gtest.h>

#include <cstddef>
#include <string>

namespace TextDocument::Test
{
    TEST(HexViewTests, SixteenBytesPerRowOnlyWhereTheyFit)
    {
        EXPECT_EQ(hexRowWidth(BytesPerRow::Sixteen), 11.0 + 48.0 + 3.5 + 16.0 + 1.0);
        EXPECT_EQ(hexRowWidth(BytesPerRow::Eight), 11.0 + 23.0 + 3.5 + 8.0 + 1.0);
        EXPECT_EQ(bytesPerRowFor(hexRowWidth(BytesPerRow::Sixteen)), BytesPerRow::Sixteen);
        EXPECT_EQ(bytesPerRowFor(hexRowWidth(BytesPerRow::Sixteen) - 0.5), BytesPerRow::Eight);
        EXPECT_EQ(bytesPerRowFor(0.0), BytesPerRow::Eight);
    }

    TEST(HexViewTests, TheMarkupKeepsTheTextOfTheRow)
    {
        const std::string bytes{"ab\r\n\0\x80<&>z", 10u};
        const auto markup = formatHexRowMarkup(bytes, 0u, BytesPerRow::Eight, 99u);
        ASSERT_TRUE(markup);
        EXPECT_EQ(
            markup->hex,
            "<span>61</span> <span>62</span> <span class=\"hex-line-break\">0D</span> "
            "<span class=\"hex-line-break\">0A</span> <span class=\"hex-nul\">00</span> "
            "<span class=\"hex-high\">80</span> <span>3C</span> <span>26</span>"
        );
        EXPECT_EQ(
            markup->ascii,
            "<span>a</span><span>b</span><span class=\"hex-line-break\">.</span>"
            "<span class=\"hex-line-break\">.</span><span class=\"hex-dim\">.</span>"
            "<span class=\"hex-high\">.</span><span>&lt;</span><span>&amp;</span>"
        );
        const auto second = formatHexRowMarkup(bytes, 1u, BytesPerRow::Eight, 99u);
        ASSERT_TRUE(second);
        EXPECT_EQ(second->hex, "<span>3E</span> <span>7A</span>");
        EXPECT_EQ(second->ascii, "<span>&gt;</span><span>z</span>");
        EXPECT_FALSE(formatHexRowMarkup(bytes, 2u, BytesPerRow::Eight, 99u));
    }

    TEST(HexViewTests, TheMarkupSeparatesTheGroupsOfEight)
    {
        const std::string bytes(17u, 'A');
        const auto markup = formatHexRowMarkup(bytes, 0u, BytesPerRow::Sixteen, 99u);
        ASSERT_TRUE(markup);
        EXPECT_NE(markup->hex.find("<span>41</span>  <span>41</span>"), std::string::npos);
        EXPECT_EQ(markup->hex.find("  "), markup->hex.rfind("  "));
        EXPECT_FALSE(formatHexRowMarkup("", 0u, BytesPerRow::Sixteen, 0u));
    }

    TEST(HexViewTests, TheMarkupMarksTheCursorInBothPanes)
    {
        const std::string bytes{"ab\nd"};
        const auto markup = formatHexRowMarkup(bytes, 0u, BytesPerRow::Eight, 2u);
        ASSERT_TRUE(markup);
        EXPECT_EQ(
            markup->hex,
            "<span>61</span> <span>62</span> <span class=\"hex-line-break hex-cursor\">0A</span> <span>64</span>"
        );
        EXPECT_EQ(
            markup->ascii,
            "<span>a</span><span>b</span><span class=\"hex-line-break hex-cursor-ghost\">.</span><span>d</span>"
        );
        const auto plain = formatHexRowMarkup(bytes, 0u, BytesPerRow::Eight, 0u);
        ASSERT_TRUE(plain);
        EXPECT_TRUE(plain->hex.starts_with("<span class=\"hex-cursor\">61</span>"));
    }

    TEST(HexViewTests, TheCursorStepsWithinTheBytes)
    {
        constexpr auto eight = BytesPerRow::Eight;
        EXPECT_EQ(movedHexCursor(0u, 20u, eight, HexMove::Left, 1u), 0u);
        EXPECT_EQ(movedHexCursor(5u, 20u, eight, HexMove::Left, 1u), 4u);
        EXPECT_EQ(movedHexCursor(5u, 20u, eight, HexMove::Right, 1u), 6u);
        EXPECT_EQ(movedHexCursor(19u, 20u, eight, HexMove::Right, 1u), 19u);
        EXPECT_EQ(movedHexCursor(10u, 20u, eight, HexMove::RowStart, 1u), 8u);
        EXPECT_EQ(movedHexCursor(10u, 20u, eight, HexMove::RowEnd, 1u), 15u);
        EXPECT_EQ(movedHexCursor(17u, 20u, eight, HexMove::RowEnd, 1u), 19u);
        EXPECT_EQ(movedHexCursor(10u, 20u, eight, HexMove::DocumentStart, 1u), 0u);
        EXPECT_EQ(movedHexCursor(10u, 20u, eight, HexMove::DocumentEnd, 1u), 19u);
        EXPECT_EQ(movedHexCursor(0u, 0u, eight, HexMove::DocumentEnd, 1u), 0u);
        EXPECT_EQ(movedHexCursor(50u, 20u, eight, HexMove::Left, 1u), 18u);
    }

    TEST(HexViewTests, UpAndDownKeepTheColumnAndStopAtTheEdges)
    {
        constexpr auto eight = BytesPerRow::Eight;
        EXPECT_EQ(movedHexCursor(10u, 20u, eight, HexMove::Up, 1u), 2u);
        EXPECT_EQ(movedHexCursor(2u, 20u, eight, HexMove::Up, 1u), 2u);
        EXPECT_EQ(movedHexCursor(2u, 20u, eight, HexMove::Down, 1u), 10u);
        // The last row holds 16 to 19: column 7 is past its end.
        EXPECT_EQ(movedHexCursor(15u, 20u, eight, HexMove::Down, 1u), 19u);
        EXPECT_EQ(movedHexCursor(17u, 20u, eight, HexMove::Down, 1u), 17u);
    }

    TEST(HexViewTests, PagesMoveByTheirRowsAndStopAtTheEdges)
    {
        constexpr auto eight = BytesPerRow::Eight;
        EXPECT_EQ(movedHexCursor(3u, 100u, eight, HexMove::PageDown, 4u), 35u);
        EXPECT_EQ(movedHexCursor(35u, 100u, eight, HexMove::PageUp, 4u), 3u);
        EXPECT_EQ(movedHexCursor(20u, 100u, eight, HexMove::PageUp, 4u), 4u);
        EXPECT_EQ(movedHexCursor(80u, 100u, eight, HexMove::PageDown, 4u), 96u);
        EXPECT_EQ(movedHexCursor(87u, 100u, eight, HexMove::PageDown, 4u), 99u);
        EXPECT_EQ(movedHexCursor(97u, 100u, eight, HexMove::PageDown, 4u), 97u);
        EXPECT_EQ(movedHexCursor(3u, 100u, eight, HexMove::PageDown, 0u), 11u);
    }

    TEST(HexViewTests, TheBarDescribesOffsetsAndBytes)
    {
        EXPECT_EQ(describeOffset(53u), "0x00000035 (53)");
        EXPECT_EQ(describeOffset(0x123456789u), "0x123456789 (4886718345)");
        EXPECT_EQ(describeByte(0xE9u), "0xE9 (233)");
        EXPECT_EQ(describeByte('\r'), "0x0D (13) CR");
        EXPECT_EQ(describeByte('\n'), "0x0A (10) LF");
        EXPECT_EQ(describeByte(0u), "0x00 (0) NUL");
        EXPECT_EQ(describeByte('a'), "0x61 (97) 'a'");
        EXPECT_EQ(describeByte(' '), "0x20 (32) ' '");
        EXPECT_EQ(describeByte(0x7Fu), "0x7F (127)");
    }
}
