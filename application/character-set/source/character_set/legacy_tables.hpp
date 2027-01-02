#pragma once

#include <shared_data/character_set.hpp>

#include <cstdint>
#include <optional>
#include <span>

namespace CharacterSets::Detail
{
    struct PairedCharacter
    {
        /** @brief Two bytes, the first one in the high byte. */
        std::uint16_t bytes;
        char16_t character;
    };

    /**
     * @brief The characters of a legacy character set beyond ASCII. Each has one spelling in bytes. Control characters
     *        and private use characters are left out.
     */
    struct LegacyTable
    {
        /** @brief The characters of the bytes from 0x80 on, 0 for none. */
        std::span<char16_t const, 128u> singles;
        std::span<PairedCharacter const> pairs{};
    };

    /**
     * @return Nothing for Utf8, which needs no table.
     */
    std::optional<LegacyTable> legacyTable(SharedData::CharacterSet characterSet);
}
