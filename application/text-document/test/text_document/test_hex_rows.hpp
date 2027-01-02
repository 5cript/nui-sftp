#pragma once

#include <text_document/hex_rows.hpp>

#include <gtest/gtest.h>

#include <cstddef>
#include <string>

namespace TextDocument::Test
{
    namespace
    {
        /**
         * @brief Bytes 0x00 to 0xFF, in order.
         */
        std::string everyByte()
        {
            std::string bytes(256u, '\0');
            for (std::size_t index = 0; index < bytes.size(); ++index)
                bytes[index] = static_cast<char>(index);
            return bytes;
        }
    }

    TEST(HexRowsTests, SixteenBytesInTwoGroupsOfEight)
    {
        const std::string bytes{
            "Hello, World!\r\n\0\x80"
            "abc",
            20u
        };
        const auto row = formatHexRow(bytes, 0u, BytesPerRow::Sixteen);
        ASSERT_TRUE(row);
        EXPECT_EQ(row->offset, "00000000");
        EXPECT_EQ(row->hex, "48 65 6C 6C 6F 2C 20 57  6F 72 6C 64 21 0D 0A 00");
        EXPECT_EQ(row->ascii, "Hello, World!...");
    }

    TEST(HexRowsTests, EightBytesInOneGroup)
    {
        const auto bytes = everyByte();
        const auto row = formatHexRow(bytes, 2u, BytesPerRow::Eight);
        ASSERT_TRUE(row);
        EXPECT_EQ(row->offset, "00000010");
        EXPECT_EQ(row->hex, "10 11 12 13 14 15 16 17");
        EXPECT_EQ(row->ascii, "........");
    }

    TEST(HexRowsTests, OnlyPrintableAsciiShowsAsItIs)
    {
        const auto bytes = everyByte();
        std::string ascii;
        for (std::size_t row = 0; row < hexRowCount(bytes.size(), BytesPerRow::Sixteen); ++row)
            ascii += formatHexRow(bytes, row, BytesPerRow::Sixteen)->ascii;
        ASSERT_EQ(ascii.size(), 256u);
        for (std::size_t index = 0; index < ascii.size(); ++index)
        {
            const bool printable = index >= 0x20u && index <= 0x7Eu;
            EXPECT_EQ(ascii[index], printable ? static_cast<char>(index) : '.') << index;
        }
    }

    TEST(HexRowsTests, TheLastRowHasOnlyItsBytes)
    {
        const std::string bytes = "0123456789abcdefXYZ";
        EXPECT_EQ(hexRowCount(bytes.size(), BytesPerRow::Sixteen), 2u);
        const auto row = formatHexRow(bytes, 1u, BytesPerRow::Sixteen);
        ASSERT_TRUE(row);
        EXPECT_EQ(row->offset, "00000010");
        EXPECT_EQ(row->hex, "58 59 5A");
        EXPECT_EQ(row->ascii, "XYZ");

        const auto ninth = formatHexRow(std::string(9u, '\xFF'), 0u, BytesPerRow::Sixteen);
        ASSERT_TRUE(ninth);
        EXPECT_EQ(ninth->hex, "FF FF FF FF FF FF FF FF  FF");
    }

    TEST(HexRowsTests, RowsPastTheEndDoNotExist)
    {
        EXPECT_EQ(hexRowCount(0u, BytesPerRow::Sixteen), 0u);
        EXPECT_FALSE(formatHexRow("", 0u, BytesPerRow::Sixteen));
        EXPECT_EQ(hexRowCount(16u, BytesPerRow::Sixteen), 1u);
        EXPECT_EQ(hexRowCount(16u, BytesPerRow::Eight), 2u);
        EXPECT_EQ(hexRowCount(17u, BytesPerRow::Eight), 3u);
        EXPECT_TRUE(formatHexRow(std::string(16u, 'a'), 0u, BytesPerRow::Sixteen));
        EXPECT_FALSE(formatHexRow(std::string(16u, 'a'), 1u, BytesPerRow::Sixteen));
    }

    TEST(HexRowsTests, OffsetsHaveAtLeastEightDigits)
    {
        EXPECT_EQ(formatOffset(0u), "00000000");
        EXPECT_EQ(formatOffset(0x35u), "00000035");
        EXPECT_EQ(formatOffset(10u * 1024u * 1024u), "00A00000");
        EXPECT_EQ(formatOffset(0xFFFFFFFFu), "FFFFFFFF");
    }
}
