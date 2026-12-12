#include <text_document/hex_view.hpp>

#include <algorithm>
#include <string>
#include <string_view>

namespace TextDocument
{
    namespace
    {
        constexpr std::string_view hexDigits = "0123456789ABCDEF";
        constexpr std::size_t groupSize = 8u;
        /** @brief The offset's eight digits, one character before and two after them. */
        constexpr double offsetWidth = 11.0;
        /** @brief Between the hex digits and the ASCII column. */
        constexpr double gapWidth = 3.5;
        /** @brief After the ASCII column. */
        constexpr double endWidth = 1.0;

        bool isLineBreak(unsigned char byte)
        {
            return byte == '\r' || byte == '\n';
        }

        bool isPrintable(unsigned char byte)
        {
            return byte >= 0x20u && byte < 0x7Fu;
        }

        /**
         * @brief The class of @p byte in the hex pane, empty for a plain one.
         */
        std::string_view hexKind(unsigned char byte)
        {
            if (isLineBreak(byte))
                return "hex-line-break";
            if (byte >= 0x80u)
                return "hex-high";
            if (byte == 0u)
                return "hex-nul";
            return {};
        }

        /**
         * @brief The class of @p byte in the ASCII pane, empty for a printable one.
         */
        std::string_view asciiKind(unsigned char byte)
        {
            if (isLineBreak(byte))
                return "hex-line-break";
            if (byte >= 0x80u)
                return "hex-high";
            if (!isPrintable(byte))
                return "hex-dim";
            return {};
        }

        /**
         * @brief Appends a span of @p text with the classes @p kind and @p mark, each left out when empty.
         */
        void appendSpan(std::string& markup, std::string_view kind, std::string_view mark, std::string_view text)
        {
            markup.append("<span");
            if (!kind.empty() || !mark.empty())
            {
                markup.append(" class=\"");
                markup.append(kind);
                if (!kind.empty() && !mark.empty())
                    markup.push_back(' ');
                markup.append(mark);
                markup.push_back('"');
            }
            markup.push_back('>');
            markup.append(text);
            markup.append("</span>");
        }

        /**
         * @brief The ASCII column's text of @p byte, escaped for markup.
         */
        std::string asciiText(unsigned char byte)
        {
            if (byte == '<')
                return "&lt;";
            if (byte == '>')
                return "&gt;";
            if (byte == '&')
                return "&amp;";
            if (isPrintable(byte))
                return std::string(1u, static_cast<char>(byte));
            return ".";
        }

        std::size_t rowStart(std::size_t offset, std::size_t width)
        {
            return offset - offset % width;
        }
    }

    double hexRowWidth(BytesPerRow bytesPerRow)
    {
        const auto count = static_cast<double>(bytesPerRow);
        const auto groups = count / static_cast<double>(groupSize);
        // Two digits and a space per byte, one space more between groups, none after the last.
        const auto hex = count * 3.0 + groups - 2.0;
        return offsetWidth + hex + gapWidth + count + endWidth;
    }

    BytesPerRow bytesPerRowFor(double widthInCharacters)
    {
        if (widthInCharacters >= hexRowWidth(BytesPerRow::Sixteen))
            return BytesPerRow::Sixteen;
        return BytesPerRow::Eight;
    }

    std::optional<HexRowMarkup>
    formatHexRowMarkup(std::string_view bytes, std::size_t row, BytesPerRow bytesPerRow, std::size_t cursor)
    {
        if (row >= hexRowCount(bytes.size(), bytesPerRow))
            return std::nullopt;
        const auto width = static_cast<std::size_t>(bytesPerRow);
        const auto start = row * width;
        const auto rowBytes = bytes.substr(start, width);

        HexRowMarkup markup{};
        for (std::size_t index = 0; index < rowBytes.size(); ++index)
        {
            const auto byte = static_cast<unsigned char>(rowBytes[index]);
            const auto atCursor = start + index == cursor;
            if (index != 0u)
                markup.hex.append(index % groupSize == 0u ? "  " : " ");
            const std::string digits{hexDigits[byte >> 4u], hexDigits[byte & 0xFu]};
            appendSpan(markup.hex, hexKind(byte), atCursor ? "hex-cursor" : "", digits);
            appendSpan(markup.ascii, asciiKind(byte), atCursor ? "hex-cursor-ghost" : "", asciiText(byte));
        }
        return markup;
    }

    std::size_t movedHexCursor(
        std::size_t cursor,
        std::size_t byteCount,
        BytesPerRow bytesPerRow,
        HexMove move,
        std::size_t pageRows
    )
    {
        if (byteCount == 0u)
            return 0u;
        const auto last = byteCount - 1u;
        const auto width = static_cast<std::size_t>(bytesPerRow);
        const auto from = std::min(cursor, last);
        const auto rows = std::max<std::size_t>(pageRows, 1u) * width;
        // Up and Down stop at the first and the last row, short of the last a step goes to the last byte.
        const auto back = [from, width](std::size_t distance)
        {
            return from >= distance ? from - distance : from % width;
        };
        const auto ahead = [from, last, width](std::size_t distance)
        {
            if (last - from >= distance)
                return from + distance;
            if (from / width == last / width)
                return from;
            return std::min(rowStart(last, width) + from % width, last);
        };
        switch (move)
        {
            case HexMove::Left:
                return from == 0u ? 0u : from - 1u;
            case HexMove::Right:
                return std::min(from + 1u, last);
            case HexMove::Up:
                return from >= width ? from - width : from;
            case HexMove::Down:
                return ahead(width);
            case HexMove::RowStart:
                return rowStart(from, width);
            case HexMove::RowEnd:
                return std::min(rowStart(from, width) + width - 1u, last);
            case HexMove::PageUp:
                return back(rows);
            case HexMove::PageDown:
                return ahead(rows);
            case HexMove::DocumentStart:
                return 0u;
            case HexMove::DocumentEnd:
                return last;
        }
        return from;
    }

    std::string describeOffset(std::size_t offset)
    {
        return "0x" + formatOffset(offset) + " (" + std::to_string(offset) + ")";
    }

    std::string describeByte(unsigned char byte)
    {
        auto description = std::string{"0x"} + hexDigits[byte >> 4u] + hexDigits[byte & 0xFu] + " (" +
            std::to_string(byte) + ")";
        if (byte == '\r')
            return description + " CR";
        if (byte == '\n')
            return description + " LF";
        if (byte == 0u)
            return description + " NUL";
        if (isPrintable(byte))
            return description + " '" + static_cast<char>(byte) + "'";
        return description;
    }
}
