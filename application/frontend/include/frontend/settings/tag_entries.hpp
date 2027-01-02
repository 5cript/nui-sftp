#pragma once

#include <algorithm>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

/**
 * @brief @p tags split at commas, without blanks around the parts, empty parts and repetitions.
 */
inline std::vector<std::string> tagEntriesOf(std::vector<std::string> const& tags)
{
    constexpr std::string_view blanks = " \t\r\n";
    std::vector<std::string> entries{};
    for (auto const& tag : tags)
    {
        for (auto const part : std::views::split(std::string_view{tag}, ','))
        {
            const std::string_view text{part.begin(), part.end()};
            const auto begin = text.find_first_not_of(blanks);
            if (begin == std::string_view::npos)
                continue;
            const auto entry = text.substr(begin, text.find_last_not_of(blanks) - begin + 1u);
            if (std::ranges::find(entries, entry) == entries.end())
                entries.emplace_back(entry);
        }
    }
    return entries;
}
