#pragma once

#include <text_document/hex_rows.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace TextDocument
{
    /**
     * @brief The width of a hex view row of @p bytesPerRow bytes in characters: the offset with its margins, the hex
     *        digits with their spaces, the gap and the ASCII column.
     */
    double hexRowWidth(BytesPerRow bytesPerRow);

    /**
     * @brief Sixteen bytes per row when such a row fits @p widthInCharacters, else eight.
     */
    BytesPerRow bytesPerRowFor(double widthInCharacters);

    /**
     * @brief The markup of one hex view row, one string per pane: every byte in a span, classed by its kind, the
     *        cursor's marked.
     */
    struct HexRowMarkup
    {
        /**
         * @brief The hex digits of each byte in a span, separated as HexRow::hex separates them, so the pane's text
         *        is that row's hex.
         */
        std::string hex;
        /**
         * @brief Each byte's ASCII character in a span, so the pane's text is that row's ascii.
         */
        std::string ascii;
    };

    /**
     * @brief A column of the hex view: the bytes as hex digits or as ASCII.
     */
    enum class HexPane
    {
        Bytes,
        Ascii
    };

    /**
     * @brief The bytes from @p begin up to @p end, without the one at @p end.
     */
    struct HexRange
    {
        std::size_t begin{0};
        std::size_t end{0};
    };

    /**
     * @brief The selection of the hex view: the bytes from @p anchor to @p cursor, both included, kept on
     *        @p byteCount bytes. Nothing without an anchor or bytes.
     */
    std::optional<HexRange> hexSelection(std::optional<std::size_t> anchor, std::size_t cursor, std::size_t byteCount);

    /**
     * @brief What the hex view marks on its rows.
     */
    struct HexMarks
    {
        /** @brief The offset of the byte under the cursor. */
        std::size_t cursor{0};
        /** @brief The selected bytes, nothing without a selection. */
        std::optional<HexRange> selection{};
        /** @brief The pane the cursor is in, the one Copy copies from. */
        HexPane pane{HexPane::Bytes};
        /** @brief The bytes find looks for, every match of them is marked; empty while nothing is searched. */
        std::string_view found{};
    };

    /**
     * @brief The markup of row @p row of the hex view of @p bytes, nothing when the bytes have no such row. CR and LF
     *        get the class hex-line-break, bytes from 0x80 hex-high, NUL hex-nul, unprintable ASCII hex-dim in the
     *        ASCII pane. The cursor's byte gets hex-cursor in the pane of @p marks and hex-cursor-ghost in the other
     *        one, the selected bytes hex-selected in both.
     */
    std::optional<HexRowMarkup>
    formatHexRowMarkup(std::string_view bytes, std::size_t row, BytesPerRow bytesPerRow, HexMarks const& marks);

    /**
     * @brief The column of the byte nearest to a point @p characters right of a row's first byte in @p pane, in
     *        characters of the view's font, kept on the row.
     */
    std::size_t hexColumnAt(double characters, HexPane pane, BytesPerRow bytesPerRow);

    /**
     * @brief A step of the hex view's cursor.
     */
    enum class HexMove
    {
        Left,
        Right,
        Up,
        Down,
        RowStart,
        RowEnd,
        PageUp,
        PageDown,
        DocumentStart,
        DocumentEnd
    };

    /**
     * @brief Where the cursor at @p cursor goes on @p move, kept on the bytes: at most at the last byte, at 0 when
     *        there are none. Up, Down and the pages keep the column and stop at the first or last row; in a last
     *        row too short for the column the cursor goes to its last byte.
     * @param pageRows The rows PageUp and PageDown move by, at least one.
     */
    std::size_t movedHexCursor(
        std::size_t cursor,
        std::size_t byteCount,
        BytesPerRow bytesPerRow,
        HexMove move,
        std::size_t pageRows
    );

    /**
     * @brief The pane Tab, or with @p back Shift+Tab, moves the cursor to from @p pane: Tab from the hex column to the
     *        ASCII one, Shift+Tab back. Nothing where the key leaves the view, Tab in the ASCII column and Shift+Tab in
     *        the hex one.
     */
    std::optional<HexPane> hexPaneAfterTab(HexPane pane, bool back);

    /**
     * @brief The offset typed into Go to offset: hex digits after 0x, else decimal digits, spaces around allowed.
     *        Nothing for anything else. 64 bits wide also where std::size_t is not, so an offset too large for it is
     *        still one, past the end.
     */
    std::optional<std::uint64_t> parseOffset(std::string_view text);

    /**
     * @brief An offset as the bar shows it: "0x00000035 (53)".
     */
    std::string describeOffset(std::size_t offset);

    /**
     * @brief A byte as the bar shows it: "0xE9 (233)", with its name where it has one: "0x0D (13) CR", "0x09 (9)
     *        TAB", "0x61 (97) 'a'".
     */
    std::string describeByte(unsigned char byte);

    /**
     * @brief @p bytes as Copy puts them in the clipboard from the hex pane: "89 50 4E 47".
     */
    std::string formatHexCopy(std::string_view bytes);

    /**
     * @brief @p bytes as Copy puts them in the clipboard from the ASCII pane: UTF-8 as the text it encodes, every
     *        other byte as U+FFFD.
     */
    std::string formatTextCopy(std::string_view bytes);
}
