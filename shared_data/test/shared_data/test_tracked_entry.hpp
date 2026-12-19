#pragma once

#include <shared_data/file_tracking/tracked_entry.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

namespace SharedData::Test
{
    TEST(TrackedEntryTests, ADocumentEntryWithoutALocalPathIsReadBack)
    {
        const auto documentId = Ids::generateDocumentId();
        const TrackedEntry entry{
            .watchId = Ids::generateWatchId(),
            .name = "deploy.sh",
            .remotePath = Paths::RemotePath::make("/srv/deploy.sh").value(),
            .options = {},
            .documentId = documentId,
        };

        const nlohmann::json json = entry;
        const auto read = json.get<TrackedEntry>();

        EXPECT_FALSE(read.localPath.has_value());
        EXPECT_EQ(read.documentId, documentId);
        EXPECT_EQ(read.remotePath.value(), "/srv/deploy.sh");
    }
}
