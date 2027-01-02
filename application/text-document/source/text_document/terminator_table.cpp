#include <text_document/terminator_table.hpp>

#include <algorithm>
#include <numeric>
#include <tuple>
#include <utility>

namespace TextDocument
{
    TerminatorTable::TerminatorTable(std::vector<LineEnding> endings, LineEnding defaultEnding, std::uint64_t version)
        : endings_{std::move(endings)}
        , defaultEnding_{defaultEnding}
        , version_{version}
        , records_{}
        , position_{0}
    {}

    std::expected<void, TableError> TerminatorTable::edit(std::span<ContentChange const> changes, std::uint64_t version)
    {
        return splicesFor(changes).transform(
            [this, version](std::vector<Splice>&& splices)
            {
                records_.resize(position_);
                records_.push_back(Record{.before = version_, .after = version, .splices = std::move(splices)});
                apply(records_.back());
                ++position_;
                version_ = version;
            }
        );
    }

    std::expected<void, TableError> TerminatorTable::undo(std::uint64_t version)
    {
        auto position = position_;
        auto reached = version_;
        while (position > 0u && reached != version)
            reached = records_[--position].before;
        if (reached != version)
            return std::unexpected{TableError::UnknownVersion};
        while (position_ > position)
            revert(records_[--position_]);
        version_ = version;
        return {};
    }

    std::expected<void, TableError> TerminatorTable::redo(std::uint64_t version)
    {
        auto position = position_;
        auto reached = version_;
        while (position < records_.size() && reached != version)
            reached = records_[position++].after;
        if (reached != version)
            return std::unexpected{TableError::UnknownVersion};
        while (position_ < position)
            apply(records_[position_++]);
        version_ = version;
        return {};
    }

    std::vector<std::size_t> TerminatorTable::ambiguousLines(std::function<bool(std::size_t)> const& isLineEmpty) const
    {
        std::vector<std::size_t> lines;
        for (std::size_t index = 0; index + 1u < endings_.size(); ++index)
        {
            if (endings_[index] == LineEnding::Cr && endings_[index + 1u] == LineEnding::Lf && isLineEmpty(index + 2u))
                lines.push_back(index + 1u);
        }
        return lines;
    }

    std::span<LineEnding const> TerminatorTable::endings() const
    {
        return endings_;
    }

    std::size_t TerminatorTable::lineCount() const
    {
        return endings_.size();
    }

    std::uint64_t TerminatorTable::version() const
    {
        return version_;
    }

    LineEnding TerminatorTable::defaultEnding() const
    {
        return defaultEnding_;
    }

    void TerminatorTable::defaultEnding(LineEnding ending)
    {
        defaultEnding_ = ending;
    }

    std::expected<std::vector<TerminatorTable::Splice>, TableError>
    TerminatorTable::splicesFor(std::span<ContentChange const> changes) const
    {
        std::vector<std::size_t> order(changes.size());
        std::iota(order.begin(), order.end(), std::size_t{0});
        std::ranges::sort(
            order,
            [changes](std::size_t left, std::size_t right)
            {
                return std::tuple{changes[left].startLine, changes[left].startColumn, changes[left].endLine} <
                    std::tuple{changes[right].startLine, changes[right].startColumn, changes[right].endLine};
            }
        );

        std::vector<Splice> splices;
        std::size_t reached = 0;
        for (const auto index : order)
        {
            auto const& change = changes[index];
            if (change.startLine == 0u || change.endLine < change.startLine || change.endLine > endings_.size() ||
                change.startLine - 1u < reached)
            {
                return std::unexpected{TableError::InvalidChange};
            }
            const auto first = change.startLine - 1u;
            const auto removed = change.endLine - change.startLine;
            const auto inserted = static_cast<std::size_t>(std::ranges::count(change.text, '\n'));
            reached = first + removed;
            // As many line breaks as before keep their endings in order.
            if (removed == inserted)
                continue;
            const auto removedBegin = endings_.begin() + static_cast<std::ptrdiff_t>(first);
            splices.push_back(
                Splice{
                    .index = first,
                    .removed = {removedBegin, removedBegin + static_cast<std::ptrdiff_t>(removed)},
                    .insertedCount = inserted,
                    .inserted = defaultEnding_,
                }
            );
        }
        return splices;
    }

    void TerminatorTable::apply(Record const& record)
    {
        if (record.splices.empty())
            return;
        if (record.splices.size() == 1u)
        {
            auto const& splice = record.splices.front();
            const auto at = endings_.begin() + static_cast<std::ptrdiff_t>(splice.index);
            const auto kept = endings_.erase(at, at + static_cast<std::ptrdiff_t>(splice.removed.size()));
            endings_.insert(kept, splice.insertedCount, splice.inserted);
            return;
        }

        std::vector<LineEnding> result;
        result.reserve(endings_.size());
        std::size_t cursor = 0;
        for (auto const& splice : record.splices)
        {
            result.insert(
                result.end(),
                endings_.begin() + static_cast<std::ptrdiff_t>(cursor),
                endings_.begin() + static_cast<std::ptrdiff_t>(splice.index)
            );
            result.insert(result.end(), splice.insertedCount, splice.inserted);
            cursor = splice.index + splice.removed.size();
        }
        result.insert(result.end(), endings_.begin() + static_cast<std::ptrdiff_t>(cursor), endings_.end());
        endings_ = std::move(result);
    }

    void TerminatorTable::revert(Record const& record)
    {
        if (record.splices.empty())
            return;
        if (record.splices.size() == 1u)
        {
            auto const& splice = record.splices.front();
            const auto at = endings_.begin() + static_cast<std::ptrdiff_t>(splice.index);
            const auto kept = endings_.erase(at, at + static_cast<std::ptrdiff_t>(splice.insertedCount));
            endings_.insert(kept, splice.removed.begin(), splice.removed.end());
            return;
        }

        std::vector<LineEnding> result;
        result.reserve(endings_.size());
        std::size_t cursor = 0;
        std::size_t removedBefore = 0;
        std::size_t insertedBefore = 0;
        for (auto const& splice : record.splices)
        {
            const auto start = splice.index - removedBefore + insertedBefore;
            result.insert(
                result.end(),
                endings_.begin() + static_cast<std::ptrdiff_t>(cursor),
                endings_.begin() + static_cast<std::ptrdiff_t>(start)
            );
            result.insert(result.end(), splice.removed.begin(), splice.removed.end());
            cursor = start + splice.insertedCount;
            removedBefore += splice.removed.size();
            insertedBefore += splice.insertedCount;
        }
        result.insert(result.end(), endings_.begin() + static_cast<std::ptrdiff_t>(cursor), endings_.end());
        endings_ = std::move(result);
    }
}
