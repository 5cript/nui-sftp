#pragma once

#include <utility/flush_to_disk.hpp>
#include <utility/temporary_directory.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <system_error>

extern std::filesystem::path temporaryRoot;

namespace Utility::Test
{
    TEST(FlushToDiskTests, FlushesAWrittenFile)
    {
        const TemporaryDirectory directory{temporaryRoot, true};
        const auto path = directory.path() / "written";
        std::ofstream{path} << "content";
        EXPECT_TRUE(flushToDisk(path).has_value());
    }

    TEST(FlushToDiskTests, AMissingFileIsAnError)
    {
        const TemporaryDirectory directory{temporaryRoot, true};
        const auto flushed = flushToDisk(directory.path() / "missing");
        ASSERT_FALSE(flushed.has_value());
        EXPECT_EQ(flushed.error(), std::errc::no_such_file_or_directory);
    }

    TEST(FlushToDiskTests, FlushesADirectory)
    {
        const TemporaryDirectory directory{temporaryRoot, true};
        std::ofstream{directory.path() / "entry"} << "content";
        EXPECT_TRUE(flushDirectoryToDisk(directory.path()).has_value());
    }
}
