#pragma once

#include <utility/link_copy.hpp>
#include <utility/link_safe_remove.hpp>
#include <utility/temporary_directory.hpp>

#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

extern std::filesystem::path temporaryRoot;

namespace Utility::Test
{
    class LinkCopyTests : public ::testing::Test
    {
      protected:
        void SetUp() override
        {
            std::filesystem::create_directories(target_);
            std::ofstream{target_ / "keep.txt"} << "keep";
        }

        static std::string read(std::filesystem::path const& path)
        {
            std::ifstream stream{path, std::ios::binary};
            return {std::istreambuf_iterator<char>{stream}, std::istreambuf_iterator<char>{}};
        }

        TemporaryDirectory root_{temporaryRoot, true};
        std::filesystem::path target_{root_.path() / "target"};
    };

    TEST_F(LinkCopyTests, ASymlinkIsCopiedWithItsTarget)
    {
        std::error_code error{};
        std::filesystem::create_symlink("target/keep.txt", root_.path() / "link", error);
        if (error)
            GTEST_SKIP() << "symlinks cannot be created here: " << error.message();

        const auto copied = copyLink(root_.path() / "link", root_.path() / "copy");

        ASSERT_TRUE(copied.has_value()) << copied.error().message();
        EXPECT_TRUE(std::filesystem::is_symlink(root_.path() / "copy"));
        EXPECT_EQ(std::filesystem::read_symlink(root_.path() / "copy"), std::filesystem::path{"target/keep.txt"});
        EXPECT_EQ(read(root_.path() / "copy"), "keep");
    }

    TEST_F(LinkCopyTests, AnExistingDestinationIsNotReplaced)
    {
        std::error_code error{};
        std::filesystem::create_symlink("target/keep.txt", root_.path() / "link", error);
        if (error)
            GTEST_SKIP() << "symlinks cannot be created here: " << error.message();
        std::ofstream{root_.path() / "copy"} << "mine";

        EXPECT_FALSE(copyLink(root_.path() / "link", root_.path() / "copy").has_value());
        EXPECT_EQ(read(root_.path() / "copy"), "mine");
    }

#ifdef _WIN32
    TEST_F(LinkCopyTests, AJunctionIsCopiedAsAJunctionToTheSameTarget)
    {
        const auto junction = root_.path() / "junction";
        const auto command = "cmd /c mklink /J \"" + junction.string() + "\" \"" + target_.string() + "\" >nul";
        ASSERT_EQ(std::system(command.c_str()), 0);

        const auto copied = copyLink(junction, root_.path() / "copy");

        ASSERT_TRUE(copied.has_value()) << copied.error().message();
        std::error_code error{};
        EXPECT_EQ(noFollowKindOf(root_.path() / "copy", error), NoFollowKind::Link);
        EXPECT_FALSE(std::filesystem::is_symlink(root_.path() / "copy")) << "a junction, not a symlink";
        EXPECT_TRUE(std::filesystem::equivalent(root_.path() / "copy", target_));
        EXPECT_EQ(read(root_.path() / "copy" / "keep.txt"), "keep");

        EXPECT_TRUE(removeNoFollow(root_.path() / "copy", error)) << error.message();
        EXPECT_EQ(read(target_ / "keep.txt"), "keep") << "removing the copy keeps the target";
    }

    TEST_F(LinkCopyTests, AJunctionIsNotCopiedOntoAnExistingDirectory)
    {
        const auto junction = root_.path() / "junction";
        const auto command = "cmd /c mklink /J \"" + junction.string() + "\" \"" + target_.string() + "\" >nul";
        ASSERT_EQ(std::system(command.c_str()), 0);
        std::filesystem::create_directories(root_.path() / "copy");
        std::ofstream{root_.path() / "copy" / "mine.txt"} << "mine";

        EXPECT_FALSE(copyLink(junction, root_.path() / "copy").has_value());
        EXPECT_EQ(read(root_.path() / "copy" / "mine.txt"), "mine");
    }
#endif

    TEST_F(LinkCopyTests, ALinkTakesThePlaceOfAFile)
    {
        std::error_code error{};
        std::filesystem::create_symlink("target/keep.txt", root_.path() / "link", error);
        if (error)
            GTEST_SKIP() << "symlinks cannot be created here: " << error.message();
        for (const bool exchanges : {false, true})
        {
            const auto destination = root_.path() / "copy";
            const auto temporary = root_.path() / "temporary";
            std::filesystem::remove(destination);
            std::ofstream{destination} << "mine";
            if (exchanges)
                std::filesystem::create_symlink("target/keep.txt", temporary);
            const auto replaced = exchanges ? Detail::exchangeForLink(temporary, destination, root_.path() / "aside")
                                            : replaceByLink(root_.path() / "link", temporary, destination);
            ASSERT_TRUE(replaced.has_value()) << replaced.error().error.message();
            EXPECT_EQ(std::filesystem::read_symlink(destination), std::filesystem::path{"target/keep.txt"});
            EXPECT_FALSE(std::filesystem::exists(std::filesystem::symlink_status(temporary)));
            EXPECT_FALSE(std::filesystem::exists(root_.path() / "aside"));
        }
    }

    TEST_F(LinkCopyTests, AFileTakesThePlaceOfALinkToADirectory)
    {
        for (const bool exchanges : {false, true})
        {
            const auto destination = root_.path() / "link";
            const auto item = root_.path() / "item";
            std::error_code error{};
            std::filesystem::remove(destination);
            std::filesystem::create_directory_symlink(target_, destination, error);
            if (error)
                GTEST_SKIP() << "symlinks cannot be created here: " << error.message();
            std::ofstream{item} << "mine";
            const auto replaced = exchanges ? Detail::exchangeLinkFor(item, destination, root_.path() / "aside")
                                            : replaceLink(item, destination, root_.path() / "aside");
            ASSERT_TRUE(replaced.has_value()) << replaced.error().error.message();
            EXPECT_EQ(noFollowKindOf(destination, error), NoFollowKind::Other);
            EXPECT_EQ(read(destination), "mine");
            EXPECT_EQ(read(target_ / "keep.txt"), "keep");
            for (auto const* const name : {"item", "aside"})
                EXPECT_FALSE(std::filesystem::exists(std::filesystem::symlink_status(root_.path() / name))) << name;
        }
    }

    TEST_F(LinkCopyTests, ALinkStaysWhenNothingCanTakeItsPlace)
    {
        const auto destination = root_.path() / "link";
        std::error_code error{};
        std::filesystem::create_directory_symlink(target_, destination, error);
        if (error)
            GTEST_SKIP() << "symlinks cannot be created here: " << error.message();
        EXPECT_FALSE(replaceLink(root_.path() / "missing", destination, root_.path() / "aside").has_value());
        EXPECT_FALSE(
            Detail::exchangeLinkFor(root_.path() / "missing", destination, root_.path() / "aside").has_value()
        );
        EXPECT_EQ(noFollowKindOf(destination, error), NoFollowKind::Link);
        EXPECT_EQ(std::filesystem::read_symlink(destination), target_);
        EXPECT_EQ(read(target_ / "keep.txt"), "keep");
    }

    TEST_F(LinkCopyTests, AFileStaysWhenTheLinkCannotTakeItsPlace)
    {
        const auto destination = root_.path() / "copy";
        std::ofstream{destination} << "mine";
        // Nothing to copy, as on a file system without links.
        EXPECT_FALSE(replaceByLink(root_.path() / "missing", root_.path() / "temporary", destination).has_value());
        EXPECT_EQ(read(destination), "mine");
        EXPECT_FALSE(
            Detail::exchangeForLink(root_.path() / "missing", destination, root_.path() / "aside").has_value()
        );
        EXPECT_EQ(read(destination), "mine");
        EXPECT_FALSE(std::filesystem::exists(root_.path() / "aside"));
    }

    TEST_F(LinkCopyTests, AFileThatIsNotReplacedByALinkIsKeptAndNamed)
    {
        // No link takes its place, so the file must not go.
        const auto destination = root_.path() / "copy";
        const auto aside = root_.path() / "aside";
        std::ofstream{destination} << "mine";
        std::ofstream{root_.path() / "no link"} << "other";
        const auto replaced = Detail::exchangeForLink(root_.path() / "no link", destination, aside);
        ASSERT_FALSE(replaced.has_value());
        EXPECT_EQ(replaced.error().keptAs, aside);
        EXPECT_EQ(read(aside), "mine");
    }
}
