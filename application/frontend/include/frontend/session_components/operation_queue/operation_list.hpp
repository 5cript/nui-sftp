#pragma once

#include <ids/ids.hpp>

#include <nui/event_system/observed_map.hpp>

#include <algorithm>
#include <cstddef>
#include <map>
#include <memory>
#include <numeric>
#include <ranges>
#include <utility>
#include <vector>

/**
 * @brief Operations in an order that can be rearranged. Only the rows that come, go or move change on the page.
 *
 * A Nui::ObservedMap has no function to put an entry at an index. Its entries are ordered by their place here, and one
 * that is inserted or moved gets a place between those of its new neighbors.
 */
template <typename OperationT>
class OperationList
{
  public:
    struct Entry
    {
        /** @brief Shared, the same card can be in the history or the failed list too. */
        std::shared_ptr<OperationT> operation;
        double place;
    };

    struct ByPlace
    {
        bool operator()(auto const& lhs, auto const& rhs) const
        {
            return lhs.second.place < rhs.second.place;
        }
    };

    using Entries = Nui::ObservedMap<std::map<Ids::OperationId, Entry>, ByPlace>;

    /**
     * @return The rows for Nui::range and Nui::observe, pointers to pairs of the id and the Entry.
     */
    typename Entries::Rows const& rows() const
    {
        return entries_.rows();
    }

    /**
     * @return The operations in their order. Not usable any more once the list changes.
     */
    auto operations() const
    {
        return rows().value() |
            std::views::transform(
                   [](auto const* entry) -> std::shared_ptr<OperationT> const&
                   {
                       return entry->second.operation;
                   }
            );
    }

    std::size_t size() const
    {
        return rows().size();
    }

    bool empty() const
    {
        return rows().empty();
    }

    /**
     * @return The operation, or nullptr if it is not in the list.
     */
    std::shared_ptr<OperationT> find(Ids::OperationId const& id) const
    {
        const auto entry = entries_.value().find(id);
        return entry == entries_.value().end() ? nullptr : entry->second.operation;
    }

    /**
     * @param index Where the operation goes, clamped to the end.
     * @return Whether the operation was added, false when the id is in the list already.
     */
    bool insert(Ids::OperationId const& id, std::shared_ptr<OperationT> operation, std::size_t index)
    {
        return entries_.tryEmplace(id, std::move(operation), placeBefore(std::min(index, size())));
    }

    /**
     * @return Whether the operation was in the list.
     */
    bool erase(Ids::OperationId const& id)
    {
        return entries_.erase(id);
    }

    /**
     * @brief Moves an operation, its row is not rendered again. Does nothing when it is not in the list.
     *
     * @param newIndex The index after the move, clamped to the end.
     */
    void move(Ids::OperationId const& id, std::size_t newIndex)
    {
        const auto row = std::ranges::find(
            rows().value(),
            id,
            [](auto const* entry) -> Ids::OperationId const&
            {
                return entry->first;
            }
        );
        if (row == rows().cend())
            return;
        const auto index = static_cast<std::size_t>(row - rows().cbegin());
        newIndex = std::min(newIndex, size() - 1u);
        if (index == newIndex)
            return;
        // Moving down, the rows it passes move up by one.
        setPlace(id, placeBefore(newIndex > index ? newIndex + 1u : newIndex));
    }

  private:
    double placeAt(std::size_t index) const
    {
        return rows()[index]->second.place;
    }

    void setPlace(Ids::OperationId const& id, double place)
    {
        entries_.update(
            id,
            [place](Entry& entry)
            {
                entry.place = place;
            }
        );
    }

    /**
     * @return A place between the rows index - 1 and index, size() is the one behind the last row.
     */
    double placeBefore(std::size_t index)
    {
        if (empty())
            return 0.;
        if (index == 0u)
            return placeAt(0u) - 1.;
        if (index == size())
            return placeAt(index - 1u) + 1.;
        if (const auto place = std::midpoint(placeAt(index - 1u), placeAt(index));
            placeAt(index - 1u) < place && place < placeAt(index))
            return place;
        // Halved about 50 times, no number is left in between.
        spreadPlaces();
        return std::midpoint(placeAt(index - 1u), placeAt(index));
    }

    /**
     * @brief Gives every operation a new place with room to the next one, in the order they have.
     */
    void spreadPlaces()
    {
        // Behind all old places and from the last one on, so that the order is right after each step.
        const auto begin = placeAt(size() - 1u) + 1.;
        for (auto index = size(); index-- != 0u;)
            setPlace(rows()[index]->first, begin + static_cast<double>(index));
    }

  private:
    Entries entries_{};
};
