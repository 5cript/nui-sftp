#include <text_document/byte_search.hpp>

#include <algorithm>

namespace TextDocument
{
    namespace
    {
        constexpr std::string_view separators = " \t\r\n,:-";

        std::optional<unsigned char> digitValue(char digit)
        {
            if (digit >= '0' && digit <= '9')
                return static_cast<unsigned char>(digit - '0');
            if (digit >= 'a' && digit <= 'f')
                return static_cast<unsigned char>(digit - 'a' + 10);
            if (digit >= 'A' && digit <= 'F')
                return static_cast<unsigned char>(digit - 'A' + 10);
            return std::nullopt;
        }

        bool appendGroup(std::string& bytes, std::string_view group)
        {
            if (group.starts_with("0x") || group.starts_with("0X"))
                group.remove_prefix(2u);
            if (group.empty())
                return false;
            while (group.size() >= 2u)
            {
                const auto high = digitValue(group[0]);
                const auto low = digitValue(group[1]);
                if (!high || !low)
                    return false;
                bytes.push_back(static_cast<char>((*high << 4u) | *low));
                group.remove_prefix(2u);
            }
            return group.empty();
        }

        /**
         * @brief The last match starting before @p before. Searches backwards a window at a time, each window
         *        forwards: std::string_view::rfind compares byte by byte, find runs memchr.
         */
        std::optional<std::size_t> lastMatchBefore(std::string_view bytes, std::string_view pattern, std::size_t before)
        {
            constexpr std::size_t window = 64u * 1024u;
            auto end = before;
            while (end > 0u)
            {
                const auto start = end > window ? end - window : std::size_t{0};
                const auto area = bytes.substr(start, end - start + pattern.size() - 1u);
                std::optional<std::size_t> last;
                for (
                    auto match = area.find(pattern); match != std::string_view::npos;
                    match = area.find(pattern, match + 1u)
                )
                {
                    last = start + match;
                }
                if (last)
                    return last;
                end = start;
            }
            return std::nullopt;
        }
    }

    std::optional<std::string> parseHexPattern(std::string_view text)
    {
        std::string bytes;
        auto rest = text;
        while (!rest.empty())
        {
            const auto groupStart = rest.find_first_not_of(separators);
            rest.remove_prefix(std::min(groupStart, rest.size()));
            const auto group = rest.substr(0, rest.find_first_of(separators));
            if (!group.empty() && !appendGroup(bytes, group))
                return std::nullopt;
            rest.remove_prefix(group.size());
        }
        if (bytes.empty())
            return std::nullopt;
        return bytes;
    }

    std::optional<std::size_t> findNext(std::string_view bytes, std::string_view pattern, std::size_t from)
    {
        if (pattern.empty())
            return std::nullopt;
        auto match = bytes.find(pattern, from);
        if (match == std::string_view::npos)
            match = bytes.find(pattern);
        if (match == std::string_view::npos)
            return std::nullopt;
        return match;
    }

    std::optional<std::size_t> findPrevious(std::string_view bytes, std::string_view pattern, std::size_t before)
    {
        if (pattern.empty())
            return std::nullopt;
        if (const auto match = lastMatchBefore(bytes, pattern, std::min(before, bytes.size())))
            return match;
        return lastMatchBefore(bytes, pattern, bytes.size());
    }

    std::optional<std::size_t> countMatchesBefore(std::string_view bytes, std::string_view pattern, std::size_t before)
    {
        if (pattern.empty())
            return 0u;
        std::size_t count = 0u;
        for (
            auto match = bytes.find(pattern); match != std::string_view::npos && match < before;
            match = bytes.find(pattern, match + 1u)
        )
        {
            if (count == matchCountLimit)
                return std::nullopt;
            ++count;
        }
        return count;
    }

    MatchPosition matchPositionOf(std::string_view bytes, std::string_view pattern, std::optional<std::size_t> match)
    {
        MatchPosition position{.total = countMatchesBefore(bytes, pattern, bytes.size())};
        if (!match || pattern.empty() || *match > bytes.size() || bytes.substr(*match, pattern.size()) != pattern)
            return position;
        const auto before = countMatchesBefore(bytes, pattern, *match);
        if (before && *before < matchCountLimit)
            position.index = *before + 1u;
        return position;
    }
}
