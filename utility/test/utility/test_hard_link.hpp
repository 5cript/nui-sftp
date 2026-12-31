#pragma once

#include <utility/hard_link.hpp>
#include <utility/temporary_directory.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

extern std::filesystem::path temporaryRoot;

namespace Test
{
    TEST(HardLinkTests, OnlyTwoNamesOfOneFileAreHardLinks)
    {
        const Utility::TemporaryDirectory root{temporaryRoot, true};
        const auto file = root.path() / "file";
        const auto linked = root.path() / "linked";
        const auto other = root.path() / "other";
        std::ofstream{file} << "content";
        std::ofstream{other} << "content";

        EXPECT_FALSE(Utility::areHardLinksOfOneFile(file, file).value()) << "it has one name";
        EXPECT_FALSE(Utility::areHardLinksOfOneFile(file, other).value());
        EXPECT_FALSE(Utility::areHardLinksOfOneFile(root.path(), root.path()).value()) << "a directory";
        EXPECT_FALSE(Utility::areHardLinksOfOneFile(file, root.path() / "missing").value_or(false));
        std::filesystem::create_hard_link(file, linked);
        EXPECT_TRUE(Utility::areHardLinksOfOneFile(file, linked).value());
        EXPECT_FALSE(Utility::areHardLinksOfOneFile(linked, other).value());

#ifndef _WIN32
        std::filesystem::create_symlink(file, root.path() / "link");
        EXPECT_FALSE(Utility::areHardLinksOfOneFile(file, root.path() / "link").value()) << "a link is not followed";
#endif
    }

    TEST(HardLinkTests, TheIdentityIsThatOfTheItemAndNotOfItsName)
    {
        const Utility::TemporaryDirectory root{temporaryRoot, true};
        const auto file = root.path() / "file";
        const auto other = root.path() / "other";
        std::ofstream{file} << "content";
        std::ofstream{other} << "content";
        const auto before = Utility::identityNoFollow(file).value();
        EXPECT_NE(before, Utility::identityNoFollow(other).value());
        EXPECT_FALSE(Utility::identityNoFollow(root.path() / "missing").has_value());

        std::filesystem::rename(file, root.path() / "renamed");
        EXPECT_EQ(before, Utility::identityNoFollow(root.path() / "renamed").value());
        std::filesystem::rename(other, root.path() / "renamed");
        EXPECT_NE(before, Utility::identityNoFollow(root.path() / "renamed").value());
#ifndef _WIN32
        std::filesystem::create_symlink("renamed", root.path() / "link");
        EXPECT_NE(
            Utility::identityNoFollow(root.path() / "link").value(),
            Utility::identityNoFollow(root.path() / "renamed").value()
        );
#endif
    }

    TEST(HardLinkTests, OnlyAFileWithTwoNamesHasOtherNames)
    {
        const Utility::TemporaryDirectory root{temporaryRoot, true};
        const auto file = root.path() / "file";
        std::ofstream{file} << "content";
        std::filesystem::create_directories(root.path() / "directory" / "inside");
        EXPECT_FALSE(Utility::hasOtherNames(file).value());
        EXPECT_FALSE(Utility::hasOtherNames(root.path() / "missing").value());
        EXPECT_FALSE(Utility::hasOtherNames(root.path() / "directory").value());
        std::filesystem::create_hard_link(file, root.path() / "linked");
        EXPECT_TRUE(Utility::hasOtherNames(file).value());
    }
}
