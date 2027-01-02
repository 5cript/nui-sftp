#pragma once

#include <frontend/file_explorer/transfer_candidates.hpp>
#include <shared_data/file_operations/bulk_transfer_request.hpp>

#include <gtest/gtest.h>

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace FileExplorer::Test
{
    TEST(TransferCandidatesTests, ADownloadTellsLinksFilesAndDirectoriesApart)
    {
        using enum SharedData::FileType;
        const auto item = [](std::string name, SharedData::FileType type, std::uint64_t size)
        {
            NuiFileExplorer::Item result{
                SharedData::DirectoryEntry{.name = name, .type = type, .size = size, .mtime = 1700000000u}
            };
            result.fullPath = "/srv/" + name;
            return result;
        };
        // What a link leads to does not matter, a link to a directory is no directory to download.
        auto toDirectory = item("current", Symlink, 8u);
        toDirectory.resolvedTarget =
            std::make_shared<SharedData::DirectoryEntry>(SharedData::DirectoryEntry{.type = Directory});

#ifdef _WIN32
        const auto directory = Paths::LocalPath::fromUtf8("C:/downloads").value();
#else
        const auto directory = Paths::LocalPath::fromUtf8("/downloads").value();
#endif
        const auto candidates = transferCandidates<SharedData::BulkDownloadEntry>(
            std::vector{
                item("real.txt", Regular, 20000u),
                item("link.lnk", Symlink, 8u),
                toDirectory,
                item("sub", Directory, 0u),
            },
            [](NuiFileExplorer::Item const& source)
            {
                return Paths::RemotePath::make(source.fullPath.generic_string());
            },
            directory
        );

        ASSERT_TRUE(candidates.has_value()) << candidates.error().toString();
        std::map<std::string, SharedData::FileType> types{};
        for (auto const& candidate : *candidates)
        {
            EXPECT_FALSE(candidate.isSymlink && candidate.isDirectory) << candidate.source.value();
            auto& type = types[candidate.source.value()];
            type = Regular;
            if (candidate.isSymlink)
                type = Symlink;
            if (candidate.isDirectory)
                type = Directory;
        }
        EXPECT_EQ(
            types,
            (std::map<std::string, SharedData::FileType>{
                {"/srv/current", Symlink},
                {"/srv/link.lnk", Symlink},
                {"/srv/real.txt", Regular},
                {"/srv/sub", Directory},
            })
        );
        EXPECT_EQ(candidates->front().sizeBytes, 20000u);
        EXPECT_EQ(candidates->front().mtime, 1700000000u);
    }
}
