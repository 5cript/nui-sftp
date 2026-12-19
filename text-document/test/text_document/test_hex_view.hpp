#pragma once

#include <text_document/hex_view.hpp>

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <optional>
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
        const auto markup = formatHexRowMarkup(bytes, 0u, BytesPerRow::Eight, {.cursor = 99u});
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
        const auto second = formatHexRowMarkup(bytes, 1u, BytesPerRow::Eight, {.cursor = 99u});
        ASSERT_TRUE(second);
        EXPECT_EQ(second->hex, "<span>3E</span> <span>7A</span>");
        EXPECT_EQ(second->ascii, "<span>&gt;</span><span>z</span>");
        EXPECT_FALSE(formatHexRowMarkup(bytes, 2u, BytesPerRow::Eight, {.cursor = 99u}));
    }

    TEST(HexViewTests, TheMarkupSeparatesTheGroupsOfEight)
    {
        const std::string bytes(17u, 'A');
        const auto markup = formatHexRowMarkup(bytes, 0u, BytesPerRow::Sixteen, {.cursor = 99u});
        ASSERT_TRUE(markup);
        EXPECT_NE(markup->hex.find("<span>41</span>  <span>41</span>"), std::string::npos);
        EXPECT_EQ(markup->hex.find("  "), markup->hex.rfind("  "));
        EXPECT_FALSE(formatHexRowMarkup("", 0u, BytesPerRow::Sixteen, {.cursor = 0u}));
    }

    TEST(HexViewTests, TheMarkupMarksTheCursorInBothPanes)
    {
        const std::string bytes{"ab\nd"};
        const auto markup = formatHexRowMarkup(bytes, 0u, BytesPerRow::Eight, {.cursor = 2u});
        ASSERT_TRUE(markup);
        EXPECT_EQ(
            markup->hex,
            "<span>61</span> <span>62</span> <span class=\"hex-line-break hex-cursor\">0A</span> <span>64</span>"
        );
        EXPECT_EQ(
            markup->ascii,
            "<span>a</span><span>b</span><span class=\"hex-line-break hex-cursor-ghost\">.</span><span>d</span>"
        );
        const auto plain = formatHexRowMarkup(bytes, 0u, BytesPerRow::Eight, {.cursor = 0u});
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
        EXPECT_EQ(describeByte('\t'), "0x09 (9) TAB");
        EXPECT_EQ(describeByte('a'), "0x61 (97) 'a'");
        EXPECT_EQ(describeByte(' '), "0x20 (32) ' '");
        EXPECT_EQ(describeByte(0x7Fu), "0x7F (127)");
    }

    TEST(HexViewTests, TheSelectionReachesFromTheAnchorToTheCursor)
    {
        EXPECT_FALSE(hexSelection(std::nullopt, 3u, 10u));
        EXPECT_FALSE(hexSelection(2u, 3u, 0u));
        const auto forward = hexSelection(2u, 5u, 10u);
        ASSERT_TRUE(forward);
        EXPECT_EQ(forward->begin, 2u);
        EXPECT_EQ(forward->end, 6u);
        const auto backward = hexSelection(5u, 2u, 10u);
        ASSERT_TRUE(backward);
        EXPECT_EQ(backward->begin, 2u);
        EXPECT_EQ(backward->end, 6u);
        const auto single = hexSelection(4u, 4u, 10u);
        ASSERT_TRUE(single);
        EXPECT_EQ(single->end - single->begin, 1u);
        const auto past = hexSelection(20u, 8u, 10u);
        ASSERT_TRUE(past);
        EXPECT_EQ(past->begin, 8u);
        EXPECT_EQ(past->end, 10u);
    }

    TEST(HexViewTests, TheMarkupMarksTheSelectionAndTheCursorsPane)
    {
        const std::string bytes{"abcd"};
        const auto markup = formatHexRowMarkup(
            bytes,
            0u,
            BytesPerRow::Eight,
            {.cursor = 2u, .selection = HexRange{.begin = 1u, .end = 3u}, .pane = HexPane::Ascii}
        );
        ASSERT_TRUE(markup);
        EXPECT_EQ(
            markup->hex,
            "<span>61</span> <span class=\"hex-selected\">62</span> "
            "<span class=\"hex-cursor-ghost hex-selected\">63</span> <span>64</span>"
        );
        EXPECT_EQ(
            markup->ascii,
            "<span>a</span><span class=\"hex-selected\">b</span><span class=\"hex-cursor hex-selected\">c</span>"
            "<span>d</span>"
        );
    }

    TEST(HexViewTests, APointGoesToTheNearestByteOfItsPane)
    {
        constexpr auto sixteen = BytesPerRow::Sixteen;
        EXPECT_EQ(hexColumnAt(-4.0, HexPane::Bytes, sixteen), 0u);
        EXPECT_EQ(hexColumnAt(1.9, HexPane::Bytes, sixteen), 0u);
        // Byte 1 starts at 3, the space before it is split.
        EXPECT_EQ(hexColumnAt(2.4, HexPane::Bytes, sixteen), 0u);
        EXPECT_EQ(hexColumnAt(2.5, HexPane::Bytes, sixteen), 1u);
        // Byte 8 starts at 25 after the wider gap of the group.
        EXPECT_EQ(hexColumnAt(23.9, HexPane::Bytes, sixteen), 7u);
        EXPECT_EQ(hexColumnAt(24.0, HexPane::Bytes, sixteen), 8u);
        EXPECT_EQ(hexColumnAt(26.0, HexPane::Bytes, sixteen), 8u);
        EXPECT_EQ(hexColumnAt(200.0, HexPane::Bytes, sixteen), 15u);
        EXPECT_EQ(hexColumnAt(200.0, HexPane::Bytes, BytesPerRow::Eight), 7u);
        EXPECT_EQ(hexColumnAt(-1.0, HexPane::Ascii, sixteen), 0u);
        EXPECT_EQ(hexColumnAt(3.9, HexPane::Ascii, sixteen), 3u);
        EXPECT_EQ(hexColumnAt(30.0, HexPane::Ascii, BytesPerRow::Eight), 7u);
    }

    TEST(HexViewTests, CopyGivesHexOrTheTextTheBytesEncode)
    {
        EXPECT_EQ(formatHexCopy(""), "");
        EXPECT_EQ(formatHexCopy(std::string{"\x89PN\0", 4u}), "89 50 4E 00");
        EXPECT_EQ(formatHexCopy("\xFF"), "FF");
        EXPECT_EQ(formatTextCopy(""), "");
        EXPECT_EQ(formatTextCopy("caf\xC3\xA9\r\n"), "caf\xC3\xA9\r\n");
        // A lone 0xE9 and a sequence cut short are not UTF-8, each of their bytes copies as U+FFFD.
        EXPECT_EQ(formatTextCopy("a\xE9z"), "a\xEF\xBF\xBDz");
        EXPECT_EQ(formatTextCopy("\xE2\x82"), "\xEF\xBF\xBD\xEF\xBF\xBD");
        EXPECT_EQ(formatTextCopy(std::string{"a\0b", 3u}), std::string("a\0b", 3u));
    }

    TEST(HexViewTests, TheMarkupMarksMatchesAlsoAcrossRows)
    {
        const std::string bytes{"xxxxxxxabcxxxabxxxxxxxxxx"};
        const auto first = formatHexRowMarkup(bytes, 0u, BytesPerRow::Eight, {.cursor = 20u, .found = "abc"});
        ASSERT_TRUE(first);
        EXPECT_EQ(
            first->ascii,
            "<span>x</span><span>x</span><span>x</span><span>x</span><span>x</span><span>x</span><span>x</span>"
            "<span class=\"hex-match\">a</span>"
        );
        // The match goes on into the next row, "ab" without its c is none.
        const auto second = formatHexRowMarkup(
            bytes,
            1u,
            BytesPerRow::Eight,
            {.cursor = 20u, .selection = HexRange{.begin = 9u, .end = 10u}, .found = "abc"}
        );
        ASSERT_TRUE(second);
        EXPECT_EQ(
            second->hex,
            "<span class=\"hex-match\">62</span> <span class=\"hex-match hex-selected\">63</span> <span>78</span> "
            "<span>78</span> <span>78</span> <span>61</span> <span>62</span> <span>78</span>"
        );
        const auto unmarked = formatHexRowMarkup(bytes, 1u, BytesPerRow::Eight, {.cursor = 20u});
        ASSERT_TRUE(unmarked);
        EXPECT_EQ(unmarked->hex.find("hex-match"), std::string::npos);
    }

    TEST(HexViewTests, OffsetsAreHexAfter0xElseDecimal)
    {
        EXPECT_EQ(parseOffset("26"), 26u);
        EXPECT_EQ(parseOffset("0x1A"), 26u);
        EXPECT_EQ(parseOffset(" 0X1a\t"), 26u);
        EXPECT_EQ(parseOffset("0"), 0u);
        EXPECT_FALSE(parseOffset(""));
        EXPECT_FALSE(parseOffset("  "));
        EXPECT_FALSE(parseOffset("0x"));
        EXPECT_FALSE(parseOffset("1A"));
        EXPECT_FALSE(parseOffset("-1"));
        EXPECT_FALSE(parseOffset("+1"));
        EXPECT_FALSE(parseOffset("1 2"));
        EXPECT_EQ(parseOffset("0x100000000"), std::uint64_t{0x100000000u});
        EXPECT_FALSE(parseOffset("0x1FFFFFFFFFFFFFFFF"));
    }

    TEST(HexViewTests, TabGoesToTheAsciiColumnShiftTabBackBothLeaveAtTheEnds)
    {
        EXPECT_EQ(hexPaneAfterTab(HexPane::Bytes, false), HexPane::Ascii);
        EXPECT_EQ(hexPaneAfterTab(HexPane::Ascii, true), HexPane::Bytes);
        EXPECT_FALSE(hexPaneAfterTab(HexPane::Ascii, false));
        EXPECT_FALSE(hexPaneAfterTab(HexPane::Bytes, true));
    }
}
