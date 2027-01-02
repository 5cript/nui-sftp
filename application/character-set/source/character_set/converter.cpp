#include <character_set/converter.hpp>
#include "legacy_tables.hpp"

#include <paths/utf8.hpp>

namespace CharacterSets
{
    namespace
    {
        constexpr unsigned int firstBeyondAscii = 0x80u;

        std::uint16_t pairKey(unsigned char first, unsigned char second)
        {
            return static_cast<std::uint16_t>((first << 8u) | second);
        }
    }

    std::expected<std::shared_ptr<Converter const>, std::string>
    Converter::create(SharedData::CharacterSet characterSet)
    {
        const auto table = Detail::legacyTable(characterSet);
        if (!table)
            return std::unexpected("The character set needs no conversion or is unknown");

        std::shared_ptr<Converter> converter{new Converter{}};
        for (std::size_t index = 0u; index < table->singles.size(); ++index)
        {
            const char32_t character = table->singles[index];
            if (character == 0u)
                continue;
            converter->singles_[index] = character;
            converter->encoded_.emplace(character, std::string(1u, static_cast<char>(firstBeyondAscii + index)));
        }
        for (auto const& [bytes, character] : table->pairs)
        {
            converter->pairs_.emplace(bytes, character);
            converter->encoded_.emplace(
                character, std::string{static_cast<char>(bytes >> 8u), static_cast<char>(bytes & 0xFFu)}
            );
        }
        return converter;
    }

    std::optional<char32_t> Converter::pairAt(std::string_view bytes, std::size_t index) const
    {
        if (pairs_.empty() || index + 1u >= bytes.size())
            return std::nullopt;
        const auto found = pairs_.find(
            pairKey(static_cast<unsigned char>(bytes[index]), static_cast<unsigned char>(bytes[index + 1u]))
        );
        if (found == pairs_.end())
            return std::nullopt;
        return found->second;
    }

    std::string Converter::decode(std::string_view bytes) const
    {
        std::string text{};
        text.reserve(bytes.size() + bytes.size() / 2u);
        std::size_t index = 0u;
        while (index < bytes.size())
        {
            if (const auto paired = pairAt(bytes, index); paired)
            {
                Paths::Detail::appendUtf8(text, *paired);
                index += 2u;
                continue;
            }
            const auto byte = static_cast<unsigned char>(bytes[index]);
            ++index;
            if (byte < firstBeyondAscii)
                text.push_back(static_cast<char>(byte));
            else if (const auto single = singles_[byte - firstBeyondAscii]; single != 0u)
                Paths::Detail::appendUtf8(text, single);
            else
                text.push_back(undecodable);
        }
        return text;
    }

    std::optional<std::string> Converter::encode(std::string_view text) const
    {
        std::string bytes{};
        bytes.reserve(text.size());
        std::size_t index = 0u;
        while (index < text.size())
        {
            const auto length = Paths::Detail::utf8SequenceLength(text, index);
            if (length == 0u)
                return std::nullopt;
            if (length == 1u)
                bytes.push_back(text[index]);
            else
            {
                const auto found = encoded_.find(Paths::Detail::utf8CodePointAt(text, index, length));
                if (found == encoded_.end())
                    return std::nullopt;
                bytes += found->second;
            }
            index += length;
        }
        return bytes;
    }
}
