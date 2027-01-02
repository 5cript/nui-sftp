#pragma once

#include <ssh/async/copy_piece_length.hpp>

#include <gtest/gtest.h>

#include <chrono>

namespace SecureShell::Test
{
    using namespace std::chrono_literals;

    TEST(CopyPieceLengthTests, FollowsTheSpeedOfTheServerWithinItsLimits)
    {
        CopyPieceLength length;
        for (int piece = 0; piece < 5; ++piece)
            length.record(length.bytes(), 1ms);
        EXPECT_EQ(length.bytes(), CopyPieceLength::largest);

        for (int piece = 0; piece < 5; ++piece)
            length.record(length.bytes(), 60s);
        EXPECT_EQ(length.bytes(), CopyPieceLength::smallest);
    }

    TEST(CopyPieceLengthTests, APieceThatTakesTheTargetTimeKeepsItsLength)
    {
        CopyPieceLength length;
        length.record(length.bytes(), CopyPieceLength::target);
        EXPECT_NEAR(static_cast<double>(length.bytes()), static_cast<double>(CopyPieceLength::initial), 1.0);
    }

    TEST(CopyPieceLengthTests, OneMeasurementChangesItByAFactorOfFourAtMost)
    {
        CopyPieceLength length;
        length.record(length.bytes(), 0ms);
        EXPECT_EQ(length.bytes(), 4u * CopyPieceLength::initial);
        length.record(length.bytes(), 1h);
        EXPECT_EQ(length.bytes(), CopyPieceLength::initial);
    }

    TEST(CopyPieceLengthTests, ASmallFileTellsNothingAboutTheSpeed)
    {
        CopyPieceLength length;
        length.record(CopyPieceLength::smallest - 1u, 1h);
        EXPECT_EQ(length.bytes(), CopyPieceLength::initial);
    }
}
