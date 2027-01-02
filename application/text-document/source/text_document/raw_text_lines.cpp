#include <text_document/escape_codec.hpp>
#include <text_document/raw_text_lines.hpp>

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <ranges>
#include <tuple>
#include <utility>

namespace TextDocument
{
    namespace
    {
        std::vector<ContentChange> tableChangesOf(std::span<ModelChange const> changes)
        {
            std::vector<ContentChange> result;
            result.reserve(changes.size());
            for (auto const& change : changes)
            {
                result.push_back(
                    ContentChange{
                        .startLine = change.startLine,
                        .startColumn = change.startColumn,
                        .endLine = change.endLine,
                        .text = change.text,
                    }
                );
            }
            return result;
        }
    }

    bool isEscape(char32_t codePoint)
    {
        return codePoint >= firstEscape && codePoint <= lastEscape;
    }

    RawTextLines::RawTextLines(
        std::string_view text,
        std::vector<LineEnding> endings,
        LineEnding defaultEnding,
        std::uint64_t version
    )
        : table_{std::move(endings), defaultEnding, version}
        , escapeOffsets_{}
        , tracking_{table_.lineCount() == static_cast<std::size_t>(std::ranges::count(text, '\n')) + 1u}
    {
        forEachEscape(
            text,
            [this](std::size_t offset, unsigned char)
            {
                escapeOffsets_.push_back(offset);
            }
        );
    }

    bool RawTextLines::accept(ModelChangeEvent const& event, std::span<EditOperation const> operations)
    {
        if (event.kind != ChangeKind::Flush)
            moveEscapes(event.changes);
        if (!tracking_)
            return false;
        const auto fitted = [this, &event, operations]()
        {
            switch (event.kind)
            {
                case ChangeKind::Undo:
                    return table_.undo(event.version).has_value();
                case ChangeKind::Redo:
                    return table_.redo(event.version).has_value();
                case ChangeKind::Edit:
                    return acceptEdit(event, operations);
                case ChangeKind::Flush:
                case ChangeKind::LineBreakChange:
                    return false;
            }
            return false;
        }();
        tracking_ = fitted && table_.lineCount() == event.lineCount;
        return tracking_;
    }

    bool RawTextLines::acceptEdit(ModelChangeEvent const& event, std::span<EditOperation const> operations)
    {
        if (operations.size() <= event.changes.size())
            return table_.edit(tableChangesOf(event.changes), event.version).has_value();

        // The texts of the operations still have their own line breaks, the table counts LFs.
        std::vector<std::string> texts;
        texts.reserve(operations.size());
        std::vector<ContentChange> changes;
        changes.reserve(operations.size());
        for (auto const& operation : operations)
        {
            texts.push_back(splitLines(operation.text).text);
            changes.push_back(
                ContentChange{
                    .startLine = operation.startLine,
                    .startColumn = operation.startColumn,
                    .endLine = operation.endLine,
                    .text = texts.back(),
                }
            );
        }
        return table_.edit(changes, event.version).has_value();
    }

    void RawTextLines::moveEscapes(std::span<ModelChange const> changes)
    {
        // Monaco lists the changes from the end of the text to its start, so in reverse two inserts at one offset come
        // in the order they were made. An insert goes before a replace that starts where it does.
        std::vector<ModelChange const*> ordered;
        ordered.reserve(changes.size());
        for (auto const& change : changes | std::views::reverse)
            ordered.push_back(&change);
        std::ranges::stable_sort(
            ordered,
            [](ModelChange const* left, ModelChange const* right)
            {
                return std::tuple{left->rangeOffset, left->rangeLength} <
                    std::tuple{right->rangeOffset, right->rangeLength};
            }
        );

        std::vector<std::size_t> moved;
        moved.reserve(escapeOffsets_.size());
        auto kept = escapeOffsets_.begin();
        std::ptrdiff_t shift = 0;
        const auto shifted = [&shift](std::size_t offset)
        {
            return static_cast<std::size_t>(static_cast<std::ptrdiff_t>(offset) + shift);
        };
        for (auto const* change : ordered)
        {
            for (; kept != escapeOffsets_.end() && *kept < change->rangeOffset; ++kept)
                moved.push_back(shifted(*kept));
            // The escapes in the replaced range are gone.
            kept = std::lower_bound(kept, escapeOffsets_.end(), change->rangeOffset + change->rangeLength);
            const auto start = shifted(change->rangeOffset);
            const auto length = forEachEscape(
                change->text,
                [&moved, start](std::size_t offset, unsigned char)
                {
                    moved.push_back(start + offset);
                }
            );
            shift += static_cast<std::ptrdiff_t>(length) - static_cast<std::ptrdiff_t>(change->rangeLength);
        }
        for (; kept != escapeOffsets_.end(); ++kept)
            moved.push_back(shifted(*kept));
        escapeOffsets_ = std::move(moved);
    }

    bool RawTextLines::tracking() const
    {
        return tracking_;
    }

    std::span<LineEnding const> RawTextLines::endings() const
    {
        return table_.endings();
    }

    EndingCounts RawTextLines::endingCounts() const
    {
        EndingCounts counts{};
        for (const auto ending : table_.endings())
        {
            switch (ending)
            {
                case LineEnding::Lf:
                    ++counts.lf;
                    break;
                case LineEnding::CrLf:
                    ++counts.crLf;
                    break;
                case LineEnding::Cr:
                    ++counts.cr;
                    break;
                case LineEnding::None:
                    break;
            }
        }
        return counts;
    }

    std::vector<std::size_t> RawTextLines::ambiguousLines(std::function<bool(std::size_t)> const& isLineEmpty) const
    {
        return table_.ambiguousLines(isLineEmpty);
    }

    std::size_t RawTextLines::escapedCount() const
    {
        return escapeOffsets_.size();
    }

    std::span<std::size_t const> RawTextLines::escapeOffsets() const
    {
        return escapeOffsets_;
    }

    LineEnding RawTextLines::defaultEnding() const
    {
        return table_.defaultEnding();
    }

    void RawTextLines::defaultEnding(LineEnding ending)
    {
        table_.defaultEnding(ending);
    }

    std::optional<LineEnding> textEndingFor(LineEnding newLineEnding)
    {
        switch (newLineEnding)
        {
            case LineEnding::Lf:
            case LineEnding::CrLf:
                return newLineEnding;
            case LineEnding::Cr:
            case LineEnding::None:
                break;
        }
        return std::nullopt;
    }

    std::size_t endingsOtherThan(EndingCounts const& counts, LineEnding ending)
    {
        assert(ending != LineEnding::None && "None is the last line's, it ends no line");
        switch (ending)
        {
            case LineEnding::Lf:
                return counts.crLf + counts.cr;
            case LineEnding::CrLf:
                return counts.lf + counts.cr;
            case LineEnding::Cr:
                return counts.lf + counts.crLf;
            case LineEnding::None:
                break;
        }
        return counts.lf + counts.crLf + counts.cr;
    }
}
