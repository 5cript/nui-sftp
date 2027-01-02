#pragma once

#include <text_document/byte_order_mark.hpp>
#include <text_document/detect.hpp>

#include <gtest/gtest.h>

#include <string>

namespace Test
{
    TEST(ByteOrderMarkTests, OneMarkIsSplitOffAndJoinedBack)
    {
        const std::string marked{"\xEF\xBB\xBFone\r\ntwo\r\n"};
        const auto split = TextDocument::splitByteOrderMark(marked);
        EXPECT_TRUE(split.byteOrderMark);
        EXPECT_EQ(split.text, "one\r\ntwo\r\n");
        EXPECT_EQ(TextDocument::joinByteOrderMark(split.byteOrderMark, split.text), marked);

        const auto unmarked = TextDocument::splitByteOrderMark("one\ntwo");
        EXPECT_FALSE(unmarked.byteOrderMark);
        EXPECT_EQ(unmarked.text, "one\ntwo");
        EXPECT_EQ(TextDocument::joinByteOrderMark(false, "one\ntwo"), "one\ntwo");
    }

    TEST(ByteOrderMarkTests, OnlyTheFirstMarkIsSplitOff)
    {
        const auto onlyMark = TextDocument::splitByteOrderMark("\xEF\xBB\xBF");
        EXPECT_TRUE(onlyMark.byteOrderMark);
        EXPECT_TRUE(onlyMark.text.empty());

        const auto twoMarks = TextDocument::splitByteOrderMark(
            "\xEF\xBB\xBF\xEF\xBB\xBF"
            "a"
        );
        EXPECT_TRUE(twoMarks.byteOrderMark);
        EXPECT_EQ(
            twoMarks.text,
            "\xEF\xBB\xBF"
            "a"
        );

        EXPECT_FALSE(TextDocument::splitByteOrderMark("\xEF\xBB").byteOrderMark);
        EXPECT_TRUE(TextDocument::splitByteOrderMark("").text.empty());
    }

    TEST(ByteOrderMarkTests, ATextFileRoundTripsThroughItsModelText)
    {
        for (std::string const bytes : {"\xEF\xBB\xBFone\r\ntwo\r\n", "\xEF\xBB\xBFsingle line", "plain\nlines\n", ""})
        {
            ASSERT_EQ(TextDocument::detect(bytes).mode, TextDocument::DocumentMode::Text) << bytes;
            const auto split = TextDocument::splitByteOrderMark(bytes);
            EXPECT_EQ(TextDocument::joinByteOrderMark(split.byteOrderMark, std::string{split.text}), bytes);
        }
    }
}
