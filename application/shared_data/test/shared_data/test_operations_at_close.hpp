#pragma once

#include <shared_data/file_operations/operations_at_close.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

namespace SharedData::Test
{
    TEST(OperationsAtCloseTests, RoundTripsThroughJsonWithTheFieldsTheFrontendReads)
    {
        const OperationsAtClose operations{
            .sessions = {{.sessionId = Ids::makeSessionId("first"), .operations = 3u}},
            .local = 2u,
        };
        const nlohmann::json json = operations;
        EXPECT_EQ(json["sessions"][0]["sessionId"], "first");
        EXPECT_EQ(json["sessions"][0]["operations"], 3u);
        EXPECT_EQ(json["local"], 2u);

        const auto read = json.get<OperationsAtClose>();
        ASSERT_EQ(read.sessions.size(), 1u);
        EXPECT_EQ(read.sessions.front().sessionId, Ids::makeSessionId("first"));
        EXPECT_EQ(read.sessions.front().operations, 3u);
        EXPECT_EQ(read.local, 2u);
    }
}
