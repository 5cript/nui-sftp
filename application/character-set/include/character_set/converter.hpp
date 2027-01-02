#pragma once

#include <shared_data/character_set.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace CharacterSets
{
    /**
     * @brief Converts text between a legacy character set and UTF-8. ASCII is the same in both. Immutable, so threads
     *        may share one.
     *
     * Only characters that convert back to the same bytes are known, so decoded text always names the same bytes
     * again. Control characters above ASCII and private use characters are left out. The letters Windows-1258 writes as
     * a letter and a tone mark are one composed character in UTF-8, as Vietnamese is typed.
     */
    class Converter
    {
      public:
        /**
         * @brief Written by decode() for a byte that is no character of the set. It is never part of UTF-8, so such
         *        text is recognizable as invalid.
         */
        static constexpr char undecodable = '\xFF';

        /**
         * @return Why there is no conversion for @p characterSet, as for Utf8, which needs none.
         */
        static std::expected<std::shared_ptr<Converter const>, std::string>
        create(SharedData::CharacterSet characterSet);

        /**
         * @brief @p bytes as UTF-8, with undecodable for every byte that is no character.
         */
        std::string decode(std::string_view bytes) const;

        /**
         * @brief The bytes of the UTF-8 @p text.
         *
         * @return Nothing when the set lacks one of its characters, or when @p text is not UTF-8.
         */
        std::optional<std::string> encode(std::string_view text) const;

      private:
        Converter() = default;

        /**
         * @brief The character of the two bytes at @p index, nothing when they are none together.
         */
        std::optional<char32_t> pairAt(std::string_view bytes, std::size_t index) const;

        /** @brief The characters of the bytes from 0x80 on, 0 for none. */
        std::array<char32_t, 128u> singles_{};
        /** @brief The characters of two bytes, the first one in the high byte of the key. */
        std::unordered_map<std::uint16_t, char32_t> pairs_{};
        std::unordered_map<char32_t, std::string> encoded_{};
    };
}
