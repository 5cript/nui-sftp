#include <backend/sftp/lookalike_key.hpp>
#include <paths/utf8.hpp>
#include <utility/algorithm/case_convert.hpp>
#include "lookalike_table.hpp"

#include <algorithm>

namespace
{
    constexpr char32_t firstSyllable = 0xAC00u;
    constexpr char32_t lastSyllable = 0xD7A3u;

    void appendSyllable(std::string& key, char32_t codePoint)
    {
        constexpr char32_t firstLead = 0x1100u;
        constexpr char32_t firstVowel = 0x1161u;
        constexpr char32_t beforeFirstTail = 0x11A7u;
        constexpr char32_t vowels = 21u;
        constexpr char32_t tails = 28u;

        const auto index = codePoint - firstSyllable;
        Paths::Detail::appendUtf8(key, firstLead + index / (vowels * tails));
        Paths::Detail::appendUtf8(key, firstVowel + index % (vowels * tails) / tails);
        if (const auto tail = index % tails; tail != 0u)
            Paths::Detail::appendUtf8(key, beforeFirstTail + tail);
    }

    void appendFolded(std::string& key, char32_t codePoint)
    {
        if (codePoint >= firstSyllable && codePoint <= lastSyllable)
            return appendSyllable(key, codePoint);
        const auto entries = LookalikeTable::entries();
        const auto entry = std::ranges::lower_bound(entries, codePoint, {}, &LookalikeTable::Entry::codePoint);
        if (entry == entries.end() || entry->codePoint != codePoint)
            return Paths::Detail::appendUtf8(key, codePoint);
        for (const auto letter : LookalikeTable::letters().subspan(entry->start, entry->length))
            Paths::Detail::appendUtf8(key, letter);
    }
}

std::string lookalikeKey(std::string_view name)
{
    std::string key;
    const bool isAscii = std::ranges::all_of(
        name,
        [](char character)
        {
            return static_cast<unsigned char>(character) < 0x80u;
        }
    );
    // In bytes that are no text only the ASCII letters are known.
    if (isAscii || !Paths::isValidUtf8(name))
        key = name;
    else
        Paths::Detail::forEachUtf8CodePoint(
            name,
            [&key](char32_t codePoint)
            {
                appendFolded(key, codePoint);
            }
        );
    key.erase(key.find_last_not_of(". ") + 1u);
    Utility::Algorithm::toLowerCaseInplace(key);
    return key;
}
