#pragma once

#include <frontend/file_explorer/side_paths.hpp>
#include <nui-file-explorer/item.hpp>
#include <paths/paths.hpp>

#include <expected>
#include <utility>
#include <vector>

namespace FileExplorer
{
    /**
     * @brief One transfer entry per item of @p items: the source @p sourceOf gives for it, the destination with the
     *        source's name in @p destinationDirectory. Refused when an item names no source or its name cannot be
     *        used at the destination.
     */
    template <typename EntryT, typename SourceOfT, typename DirectoryT>
    std::expected<std::vector<EntryT>, Paths::PathError> transferCandidates(
        std::vector<NuiFileExplorer::Item> const& items,
        SourceOfT const& sourceOf,
        DirectoryT const& destinationDirectory
    )
    {
        std::vector<EntryT> candidates;
        candidates.reserve(items.size());
        for (auto const& item : items)
        {
            auto source = sourceOf(item);
            if (!source)
                return std::unexpected(source.error());
            const auto name = source->filename();
            if (!name)
                return std::unexpected(
                    Paths::PathError{.reason = Paths::PathRejection::Empty, .input = pathText(*source)}
                );
            auto destination = childOf(destinationDirectory, *name);
            if (!destination)
                return std::unexpected(destination.error());
            EntryT entry{};
            entry.source = *std::move(source);
            entry.destination = *std::move(destination);
            entry.isDirectory = item.isDirectory();
            if constexpr (requires { entry.isSymlink; })
                entry.isSymlink = item.isSymlink();
            if constexpr (requires { entry.sizeBytes; })
                entry.sizeBytes = item.size;
            if constexpr (requires { entry.mtime; })
            {
                entry.mtime = item.mtime;
                entry.mtimeNsec = item.mtimeNsec;
            }
            if constexpr (requires { entry.mtimePrecision; })
                entry.mtimePrecision = item.mtimePrecision;
            candidates.push_back(std::move(entry));
        }
        return candidates;
    }
}
