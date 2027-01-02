#pragma once

#include <frontend/app_demo/file_tree.hpp>

#include <gtest/gtest.h>

namespace NuiSftpPage::AppDemo::Test
{
    TEST(FileTreeTest, PathsAreNormalized)
    {
        EXPECT_EQ(normalPath("/a//b/./c/../d/"), "/a/b/d");
        EXPECT_EQ(normalPath("/../.."), "/");
        EXPECT_EQ(joinPath("/a/b", "../c"), "/a/c");
        EXPECT_EQ(joinPath("/a/b", "/c"), "/c");
        EXPECT_EQ(parentPath("/a"), "/");
        EXPECT_EQ(fileName("/a/b.txt"), "b.txt");
    }

    TEST(FileTreeTest, WrittenFilesAreFoundWithTheirSize)
    {
        FileTree tree{"demo"};
        tree.write("/var/www/index.html", "hello", 100);
        auto const* const file = tree.find("/var/www/index.html");
        ASSERT_NE(file, nullptr);
        EXPECT_EQ(file->size, 5u);
        EXPECT_EQ(tree.find("/var")->totalSize(), 5u);
        EXPECT_EQ(tree.find("/var")->entryCount(), 2u);
    }

    TEST(FileTreeTest, AFileInTheWayOfADirectoryIsReported)
    {
        FileTree tree{"demo"};
        tree.write("/var", "a file", 100);
        EXPECT_EQ(tree.makeDirectories("/var/www", 100), nullptr);
        EXPECT_EQ(tree.write("/var/www/index.html", "hello", 100), nullptr);
    }

    TEST(FileTreeTest, RenameMovesTheContentOfADirectory)
    {
        FileTree tree{"demo"};
        tree.write("/a/file", "hello", 100);
        EXPECT_TRUE(tree.rename("/a", "/b/c", 200));
        EXPECT_FALSE(tree.exists("/a"));
        EXPECT_TRUE(tree.exists("/b/c/file"));
    }

    TEST(FileTreeTest, RenameRefusesAnExistingTargetAndTheInsideOfItself)
    {
        FileTree tree{"demo"};
        tree.write("/a/file", "hello", 100);
        tree.write("/b", "other", 100);
        EXPECT_FALSE(tree.rename("/a", "/b", 200));
        EXPECT_FALSE(tree.rename("/a", "/a/inside", 200));
        EXPECT_TRUE(tree.exists("/a/file"));
    }

    TEST(FileTreeTest, BytesOfAFileWithoutContentHaveItsSizeAndKind)
    {
        const FileNode archive{.name = "photos.zip", .size = 1000u};
        const auto bytes = FileTree::bytesOf(archive);
        EXPECT_EQ(bytes.size(), 1000u);
        EXPECT_TRUE(bytes.starts_with("PK"));
        EXPECT_EQ(bytes, FileTree::bytesOf(archive));
    }
}
