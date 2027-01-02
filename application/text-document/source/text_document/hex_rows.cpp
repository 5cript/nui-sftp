#include <text_document/hex_rows.hpp>

#include <algorithm>

namespace TextDocument
{
    namespace
    {
        constexpr std::string_view hexDigits = "0123456789ABCDEF";
        constexpr std::size_t offsetDigits = 8u;
        constexpr std::size_t groupSize = 8u;

        char asciiFor(unsigned char byte)
        {
            if (byte >= 0x20u && byte < 0x7Fu)
                return static_cast<char>(byte);
            return '.';
        }
    }

    std::string formatOffset(std::size_t offset)
    {
        std::string digits;
        for (auto rest = offset; rest != 0u || digits.size() < offsetDigits; rest >>= 4u)
            digits.push_back(hexDigits[rest & 0xFu]);
        std::ranges::reverse(digits);
        return digits;
    }

    std::size_t hexRowCount(std::size_t byteCount, BytesPerRow bytesPerRow)
    {
        const auto width = static_cast<std::size_t>(bytesPerRow);
        return (byteCount + width - 1u) / width;
    }

    std::optional<HexRow> formatHexRow(std::string_view bytes, std::size_t row, BytesPerRow bytesPerRow)
    {
        if (row >= hexRowCount(bytes.size(), bytesPerRow))
            return std::nullopt;
        const auto width = static_cast<std::size_t>(bytesPerRow);
        const auto start = row * width;
        const auto rowBytes = bytes.substr(start, width);

        HexRow result{.offset = formatOffset(start), .hex = {}, .ascii = {}};
        result.hex.reserve(rowBytes.size() * 3u + rowBytes.size() / groupSize);
        result.ascii.reserve(rowBytes.size());
        for (std::size_t index = 0; index < rowBytes.size(); ++index)
        {
            const auto byte = static_cast<unsigned char>(rowBytes[index]);
            if (index != 0u)
                result.hex.append(index % groupSize == 0u ? "  " : " ");
            result.hex.push_back(hexDigits[byte >> 4u]);
            result.hex.push_back(hexDigits[byte & 0xFu]);
            result.ascii.push_back(asciiFor(byte));
        }
        return result;
    }
}
