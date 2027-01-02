#pragma once

#include <shared_data/file_operations/remote_copy_request.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <stdexcept>

namespace SharedData::Test
{
    TEST(RemoteCopyRequestTests, RoundTripsThroughJson)
    {
        const RemoteCopyRequest request{
            .entries =
                {
                    {.source = Paths::RemotePath::make("/home/test/a\\b").value(),
                        .destination = Paths::RemotePath::make("/srv/a\\b").value(),
                        .mayOverwrite = true},
                    {.source = Paths::RemotePath::make("/home/test/directory").value(),
                        .destination = Paths::RemotePath::make("/srv/directory").value(),
                        .isDirectory = true},
                },
            .move = true,
        };
        const nlohmann::json json = request;
        const auto read = json.get<RemoteCopyRequest>();
        ASSERT_EQ(read.entries.size(), 2u);
        EXPECT_EQ(read.entries[0].source.value(), "/home/test/a\\b");
        EXPECT_EQ(read.entries[0].destination.value(), "/srv/a\\b");
        EXPECT_TRUE(read.entries[0].mayOverwrite);
        EXPECT_FALSE(read.entries[0].isDirectory);
        EXPECT_TRUE(read.entries[1].isDirectory);
        EXPECT_FALSE(read.entries[1].mayOverwrite);
        EXPECT_TRUE(read.move);
    }

    TEST(RemoteCopyRequestTests, RelativeOrParentPathsAreRefusedOnRead)
    {
        for (auto const* path : {"home/test/a", "/home/test/../etc", ""})
        {
            for (auto const* member : {"source", "destination"})
            {
                nlohmann::json json = RemoteCopyRequest{
                    .entries = {{.source = Paths::RemotePath::root(), .destination = Paths::RemotePath::root()}},
                };
                json["entries"][0][member] = path;
                EXPECT_THROW(json.get<RemoteCopyRequest>(), std::exception) << member << " " << path;
            }
        }
    }
}
