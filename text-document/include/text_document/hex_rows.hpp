#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace TextDocument
{
    /**
     * @brief How many bytes one row of the hex view shows.
     */
    enum class BytesPerRow : std::uint8_t
    {
        Eight = 8u,
        Sixteen = 16u,
    };

    /**
     * @brief The text of one row of the hex view, one string per pane.
     */
    struct HexRow
    {
        /**
         * @brief The offset of the row's first byte, formatted by formatOffset.
         */
        std::string offset;

        /**
         * @brief Two uppercase hex digits per byte, separated by a space, with a second space after every eighth
         *        byte. The last row of a document has no padding for the bytes it lacks.
         */
        std::string hex;

        /**
         * @brief One character per byte: printable ASCII as it is, every other byte as '.'.
         */
        std::string ascii;
    };

    /**
     * @brief An offset as uppercase hex digits, at least eight of them.
     */
    std::string formatOffset(std::size_t offset);

    /**
     * @brief How many rows the hex view of @p byteCount bytes has. An empty document has none.
     */
    std::size_t hexRowCount(std::size_t byteCount, BytesPerRow bytesPerRow);

    /**
     * @brief The text of row @p row of the hex view of @p bytes, empty when the bytes have no such row.
     */
    std::optional<HexRow> formatHexRow(std::string_view bytes, std::size_t row, BytesPerRow bytesPerRow);
}
