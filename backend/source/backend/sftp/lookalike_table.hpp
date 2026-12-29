#pragma once

#include <cstdint>
#include <span>

/**
 * @brief What is left of a letter in a lookalike key, see scripts/generate_lookalike_table.py.
 */
namespace LookalikeTable
{
    struct Entry
    {
        char32_t codePoint;
        std::uint16_t start;
        std::uint16_t length;
    };

    std::span<char32_t const> letters();

    /**
     * @brief Sorted by code point. Those that are not in it stay, Hangul syllables have to be taken apart.
     */
    std::span<Entry const> entries();
}
