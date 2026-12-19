#include <text_document/line_endings.hpp>

#include <algorithm>
#include <cstddef>

namespace TextDocument
{
    namespace
    {
        void appendLineFeeds(std::vector<LineEnding>& endings, std::string_view chunk)
        {
            for (
                auto lineFeed = chunk.find('\n'); lineFeed != std::string_view::npos;
                lineFeed = chunk.find('\n', lineFeed + 1u)
            )
            {
                endings.push_back(LineEnding::Lf);
            }
        }

        std::string_view endingText(LineEnding ending)
        {
            switch (ending)
            {
                case LineEnding::Lf:
                    return "\n";
                case LineEnding::CrLf:
                    return "\r\n";
                case LineEnding::Cr:
                    return "\r";
                case LineEnding::None:
                    return {};
            }
            return {};
        }
    }

    SplitText splitLines(std::string_view text)
    {
        SplitText result;
        result.text.reserve(text.size());
        auto rest = text;
        while (!rest.empty())
        {
            const auto chunk = rest.substr(0, rest.find('\r'));
            result.text.append(chunk);
            appendLineFeeds(result.endings, chunk);
            rest.remove_prefix(chunk.size());
            if (!rest.empty())
            {
                const bool crLf = rest.size() > 1u && rest[1] == '\n';
                result.text.push_back('\n');
                result.endings.push_back(crLf ? LineEnding::CrLf : LineEnding::Cr);
                rest.remove_prefix(crLf ? 2u : 1u);
            }
        }
        result.endings.push_back(LineEnding::None);
        return result;
    }

    std::expected<std::string, JoinError> joinLines(std::string_view text, std::span<LineEnding const> endings)
    {
        const auto lineBreaks = static_cast<std::size_t>(std::ranges::count(text, '\n'));
        if (endings.size() != lineBreaks + 1u)
            return std::unexpected{JoinError::LineCount};
        const auto breaks = endings.first(lineBreaks);
        if (endings.back() != LineEnding::None || std::ranges::find(breaks, LineEnding::None) != breaks.end())
            return std::unexpected{JoinError::MisplacedNone};

        std::string result;
        result.reserve(text.size() + static_cast<std::size_t>(std::ranges::count(breaks, LineEnding::CrLf)));
        auto rest = text;
        for (const auto ending : breaks)
        {
            const auto line = rest.substr(0, rest.find('\n'));
            result.append(line);
            result.append(endingText(ending));
            rest.remove_prefix(std::min(line.size() + 1u, rest.size()));
        }
        result.append(rest);
        return result;
    }
}
