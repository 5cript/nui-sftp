#pragma once

#include <algorithm>
#include <utility>
#include <vector>

namespace FileExplorer
{
    /**
     * @brief Whether every one of @p candidates is already where it would go.
     */
    template <typename EntryT>
    bool areInPlace(std::vector<EntryT> const& candidates)
    {
        return std::ranges::all_of(
            candidates,
            [](EntryT const& candidate)
            {
                return candidate.source == candidate.destination;
            }
        );
    }

    /**
     * @brief The first directory among @p candidates that would go into itself, nullptr when none would.
     */
    template <typename EntryT>
    EntryT const* findIntoItself(std::vector<EntryT> const& candidates)
    {
        const auto found = std::ranges::find_if(
            candidates,
            [](EntryT const& candidate)
            {
                return candidate.isDirectory && candidate.source != candidate.destination &&
                    candidate.destination.isWithin(candidate.source);
            }
        );
        return found == candidates.end() ? nullptr : &*found;
    }

    template <typename EntryT>
    struct SplitCandidates
    {
        /** @brief Those that go somewhere else, where something may exist. */
        std::vector<EntryT> elsewhere{};
        /** @brief Those that are already where they would go. */
        std::vector<EntryT> inPlace{};
    };

    template <typename EntryT>
    SplitCandidates<EntryT> splitCandidates(std::vector<EntryT> candidates)
    {
        SplitCandidates<EntryT> split{};
        for (auto& candidate : candidates)
        {
            auto& part = candidate.source == candidate.destination ? split.inPlace : split.elsewhere;
            part.push_back(std::move(candidate));
        }
        return split;
    }
}
