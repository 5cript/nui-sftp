#pragma once

#include <utility/base64_decoded_size.hpp>

#include <gtest/gtest.h>

namespace Utility::Tests
{
    TEST(Base64DecodedSizeTests, EmptyTextIsNothing)
    {
        EXPECT_EQ(base64DecodedSize(""), 0u);
    }

    TEST(Base64DecodedSizeTests, TextWithoutPaddingDecodesToThreeBytesPerFourCharacters)
    {
        EXPECT_EQ(base64DecodedSize("YWJj"), 3u);
        EXPECT_EQ(base64DecodedSize("YWJjZGVm"), 6u);
    }

    TEST(Base64DecodedSizeTests, PaddingIsNotCounted)
    {
        EXPECT_EQ(base64DecodedSize("YQ=="), 1u);
        EXPECT_EQ(base64DecodedSize("YWI="), 2u);
        EXPECT_EQ(base64DecodedSize("YWJjZA=="), 4u);
    }

    TEST(Base64DecodedSizeTests, TheLengthAndTheEndOfTheTextAreEnough)
    {
        EXPECT_EQ(base64DecodedSize(8u, "=="), 4u);
        EXPECT_EQ(base64DecodedSize(8u, "A="), 5u);
        EXPECT_EQ(base64DecodedSize(8u, "Vm"), 6u);
        EXPECT_EQ(base64DecodedSize(0u, ""), 0u);
    }

    TEST(Base64DecodedSizeTests, BytesThatAreNotUtf8CountAsBytes)
    {
        // 0xff 0xfe 0x80, which a UTF-8 decoder replaces with more bytes.
        EXPECT_EQ(base64DecodedSize("//6A"), 3u);
    }
}
