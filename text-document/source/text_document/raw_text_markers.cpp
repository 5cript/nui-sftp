#include <text_document/escape_codec.hpp>
#include <text_document/raw_text_markers.hpp>

#include <algorithm>

namespace TextDocument
{
    RawTextMarkers markersFor(
        std::span<ShownLine const> shown,
        std::span<LineEnding const> endings,
        LineEnding defaultEnding,
        std::span<std::size_t const> ambiguousLines
    )
    {
        RawTextMarkers markers{};
        for (auto const& line : shown)
        {
            forEachEscape(
                line.text,
                [&markers, &line](std::size_t offset, unsigned char byte)
                {
                    markers.escapes.push_back(
                        EscapeMarker{.line = line.number, .column = offset + 1u, .byte = byte}
                    );
                }
            );
            if (line.number == 0u || line.number > endings.size())
                continue;
            const auto ending = endings[line.number - 1u];
            const auto ambiguous = std::ranges::binary_search(ambiguousLines, line.number);
            if (ending != LineEnding::None && (ending != defaultEnding || ambiguous))
                markers.endings.push_back(EndingMarker{.line = line.number, .ending = ending, .ambiguous = ambiguous});
        }
        return markers;
    }
}
