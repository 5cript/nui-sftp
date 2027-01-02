#include <text_document/hex_view.hpp>

#include "utf8_sequence.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <initializer_list>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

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
         * @brief Appends a span of @p text with the classes @p classes, leaving out the empty ones.
         */
        void appendSpan(std::string& markup, std::initializer_list<std::string_view> classes, std::string_view text)
        {
            markup.append("<span");
            bool classed = false;
            for (auto const name : classes)
            {
                if (name.empty())
                    continue;
                markup.append(classed ? " " : " class=\"");
                markup.append(name);
                classed = true;
            }
            if (classed)
                markup.push_back('"');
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

        /**
         * @brief Where the hex digits of the byte in column @p column start, in characters from the first byte's.
         */
        std::size_t hexColumnStart(std::size_t column)
        {
            return column * 3u + column / groupSize;
        }

        /**
         * @brief Which of the @p count bytes from @p start belong to a match of @p found, also to one that starts
         *        before them or ends after them.
         */
        std::vector<bool>
        matchedBytes(std::string_view bytes, std::size_t start, std::size_t count, std::string_view found)
        {
            std::vector<bool> matched(count, false);
            if (found.empty())
                return matched;
            const auto reach = found.size() - 1u;
            const auto from = start >= reach ? start - reach : std::size_t{0};
            const auto area = bytes.substr(from, start + count + reach - from);
            for (auto match = area.find(found); match != std::string_view::npos; match = area.find(found, match + 1u))
            {
                const auto end = std::min(from + match + found.size(), start + count);
                for (auto offset = std::max(from + match, start); offset < end; ++offset)
                    matched[offset - start] = true;
            }
            return matched;
        }

        /**
         * @brief Appends the two hex digits of @p byte to @p text.
         */
        void appendHexDigits(std::string& text, unsigned char byte)
        {
            text.push_back(hexDigits[byte >> 4u]);
            text.push_back(hexDigits[byte & 0xFu]);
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

    std::optional<HexRange> hexSelection(std::optional<std::size_t> anchor, std::size_t cursor, std::size_t byteCount)
    {
        if (!anchor || byteCount == 0u)
            return std::nullopt;
        const auto last = byteCount - 1u;
        const auto from = std::min(*anchor, last);
        const auto to = std::min(cursor, last);
        return HexRange{.begin = std::min(from, to), .end = std::max(from, to) + 1u};
    }

    std::optional<HexRowMarkup>
    formatHexRowMarkup(std::string_view bytes, std::size_t row, BytesPerRow bytesPerRow, HexMarks const& marks)
    {
        if (row >= hexRowCount(bytes.size(), bytesPerRow))
            return std::nullopt;
        const auto width = static_cast<std::size_t>(bytesPerRow);
        const auto start = row * width;
        const auto rowBytes = bytes.substr(start, width);

        const auto matched = matchedBytes(bytes, start, rowBytes.size(), marks.found);
        HexRowMarkup markup{};
        for (std::size_t index = 0; index < rowBytes.size(); ++index)
        {
            const auto byte = static_cast<unsigned char>(rowBytes[index]);
            const auto offset = start + index;
            const auto selected = marks.selection && offset >= marks.selection->begin && offset < marks.selection->end;
            const auto cursorIn = [&marks, offset](HexPane pane) -> std::string_view
            {
                if (offset != marks.cursor)
                    return {};
                return pane == marks.pane ? "hex-cursor" : "hex-cursor-ghost";
            };
            const std::string_view selectedClass = selected ? "hex-selected" : "";
            const std::string_view matchClass = matched[index] ? "hex-match" : "";
            if (index != 0u)
                markup.hex.append(index % groupSize == 0u ? "  " : " ");
            std::string digits{};
            appendHexDigits(digits, byte);
            appendSpan(markup.hex, {hexKind(byte), cursorIn(HexPane::Bytes), matchClass, selectedClass}, digits);
            appendSpan(
                markup.ascii, {asciiKind(byte), cursorIn(HexPane::Ascii), matchClass, selectedClass}, asciiText(byte)
            );
        }
        return markup;
    }

    std::size_t hexColumnAt(double characters, HexPane pane, BytesPerRow bytesPerRow)
    {
        const auto width = static_cast<std::size_t>(bytesPerRow);
        if (pane == HexPane::Ascii)
        {
            if (characters <= 0.0)
                return 0u;
            return std::min(static_cast<std::size_t>(characters), width - 1u);
        }
        // A point between two bytes goes to the nearer one.
        std::size_t column = 0u;
        for (std::size_t index = 1u; index < width; ++index)
        {
            const auto previousEnd = static_cast<double>(hexColumnStart(index - 1u) + 2u);
            const auto start = static_cast<double>(hexColumnStart(index));
            if (characters >= (previousEnd + start) / 2.0)
                column = index;
        }
        return column;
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

    std::optional<HexPane> hexPaneAfterTab(HexPane pane, bool back)
    {
        if (back && pane == HexPane::Ascii)
            return HexPane::Bytes;
        if (!back && pane == HexPane::Bytes)
            return HexPane::Ascii;
        return std::nullopt;
    }

    std::optional<std::uint64_t> parseOffset(std::string_view text)
    {
        constexpr std::string_view spaces = " \t";
        const auto first = text.find_first_not_of(spaces);
        if (first == std::string_view::npos)
            return std::nullopt;
        auto digits = text.substr(first, text.find_last_not_of(spaces) + 1u - first);
        int base = 10;
        if (digits.starts_with("0x") || digits.starts_with("0X"))
        {
            digits.remove_prefix(2u);
            base = 16;
        }
        std::uint64_t offset = 0u;
        const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), offset, base);
        if (digits.empty() || error != std::errc{} || end != digits.data() + digits.size())
            return std::nullopt;
        return offset;
    }

    std::string describeOffset(std::size_t offset)
    {
        return "0x" + formatOffset(offset) + " (" + std::to_string(offset) + ")";
    }

    std::string describeByte(unsigned char byte)
    {
        auto description =
            std::string{"0x"} + hexDigits[byte >> 4u] + hexDigits[byte & 0xFu] + " (" + std::to_string(byte) + ")";
        if (byte == '\r')
            return description + " CR";
        if (byte == '\n')
            return description + " LF";
        if (byte == 0u)
            return description + " NUL";
        if (byte == '\t')
            return description + " TAB";
        if (isPrintable(byte))
            return description + " '" + static_cast<char>(byte) + "'";
        return description;
    }

    std::string formatHexCopy(std::string_view bytes)
    {
        // Every byte's digits and the space after them, appended whole: Ctrl+A, Ctrl+C on the largest file copies
        // ten million bytes.
        static constexpr auto pieces = []()
        {
            std::array<std::array<char, 3>, 256> table{};
            for (std::size_t byte = 0; byte < table.size(); ++byte)
                table[byte] = {hexDigits[byte >> 4u], hexDigits[byte & 0xFu], ' '};
            return table;
        }();
        if (bytes.empty())
            return {};
        std::string text{};
        text.reserve(bytes.size() * 3u);
        for (auto const byte : bytes)
        {
            auto const& piece = pieces[static_cast<unsigned char>(byte)];
            text.append(piece.data(), piece.size());
        }
        text.pop_back();
        return text;
    }

    std::string formatTextCopy(std::string_view bytes)
    {
        constexpr std::string_view replacement = "\xEF\xBF\xBD";
        std::string text{};
        text.reserve(bytes.size());
        std::size_t index = 0u;
        while (index < bytes.size())
        {
            const auto sequence = sequenceAt(bytes.substr(index));
            if (sequence.length == 0u)
            {
                text.append(replacement);
                ++index;
                continue;
            }
            text.append(bytes.substr(index, sequence.length));
            index += sequence.length;
        }
        return text;
    }
}
