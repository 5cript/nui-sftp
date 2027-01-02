#include <text_document/detect.hpp>

#include "utf8_sequence.hpp"

#include <algorithm>

namespace TextDocument
{
    namespace
    {
        constexpr std::string_view twoByteOrderMarks = "\xEF\xBB\xBF\xEF\xBB\xBF";

        struct EndingCounts
        {
            std::size_t lineFeeds{0};
            std::size_t carriageReturnLineFeeds{0};
            std::size_t carriageReturns{0};
        };

        std::size_t countLineFeeds(std::string_view chunk)
        {
            std::size_t count = 0;
            for (
                auto lineFeed = chunk.find('\n'); lineFeed != std::string_view::npos;
                lineFeed = chunk.find('\n', lineFeed + 1u)
            )
            {
                ++count;
            }
            return count;
        }

        EndingCounts countEndings(std::string_view bytes)
        {
            EndingCounts counts;
            auto rest = bytes;
            while (!rest.empty())
            {
                const auto chunk = rest.substr(0, rest.find('\r'));
                counts.lineFeeds += countLineFeeds(chunk);
                rest.remove_prefix(chunk.size());
                if (!rest.empty())
                {
                    const bool crLf = rest.size() > 1u && rest[1] == '\n';
                    if (crLf)
                        ++counts.carriageReturnLineFeeds;
                    else
                        ++counts.carriageReturns;
                    rest.remove_prefix(crLf ? 2u : 1u);
                }
            }
            return counts;
        }

        std::optional<LineEnding> mostFrequent(EndingCounts const& counts)
        {
            const auto most = std::max({counts.lineFeeds, counts.carriageReturnLineFeeds, counts.carriageReturns});
            if (most == 0u)
                return std::nullopt;
            if (counts.lineFeeds == most)
                return LineEnding::Lf;
            if (counts.carriageReturnLineFeeds == most)
                return LineEnding::CrLf;
            return LineEnding::Cr;
        }

        bool isControl(unsigned char byte)
        {
            const bool allowed = byte == '\t' || byte == '\n' || byte == '\r' || byte == '\f';
            return (byte < 0x20u && !allowed) || byte == 0x7Fu;
        }

        bool looksBinary(std::string_view bytes)
        {
            const auto sample = bytes.substr(0, binarySampleSize);
            if (sample.find('\0') != std::string_view::npos)
                return true;
            const auto controls = std::ranges::count_if(
                sample,
                [](char byte)
                {
                    return isControl(static_cast<unsigned char>(byte));
                }
            );
            return static_cast<std::size_t>(controls) * 10u > sample.size();
        }

        bool isValidUtf8(std::string_view bytes)
        {
            std::size_t index = 0;
            while (index < bytes.size())
            {
                if (static_cast<unsigned char>(bytes[index]) < 0x80u)
                {
                    ++index;
                    continue;
                }
                const auto sequence = sequenceAt(bytes.substr(index));
                if (sequence.length == 0u)
                    return false;
                index += sequence.length;
            }
            return true;
        }
    }

    Detection detect(std::string_view bytes)
    {
        const auto counts = countEndings(bytes);
        const auto ending = mostFrequent(counts);
        if (looksBinary(bytes))
            return {.mode = DocumentMode::Hex, .lineEnding = ending};
        const bool oneEnding =
            counts.carriageReturns == 0u && (counts.lineFeeds == 0u || counts.carriageReturnLineFeeds == 0u);
        if (oneEnding && !bytes.starts_with(twoByteOrderMarks) && isValidUtf8(bytes))
            return {.mode = DocumentMode::Text, .lineEnding = ending};
        return {.mode = DocumentMode::RawText, .lineEnding = ending};
    }
}
