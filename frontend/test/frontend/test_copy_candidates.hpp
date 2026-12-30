#pragma once

#include <frontend/file_explorer/copy_candidates.hpp>
#include <paths/paths.hpp>
#include <shared_data/file_operations/local_copy_request.hpp>
#include <shared_data/file_operations/remote_copy_request.hpp>

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <vector>

namespace FileExplorer::Test
{
    namespace CopyCandidatesTestDetail
    {
        inline Paths::RemotePath pathOf(std::string_view path, Paths::RemotePath const*)
        {
            return Paths::RemotePath::make(path).value();
        }

        inline Paths::LocalPath pathOf(std::string_view path, Paths::LocalPath const*)
        {
#ifdef _WIN32
            return Paths::LocalPath::fromUtf8("C:" + std::string{path}).value();
#else
            return Paths::LocalPath::fromUtf8(path).value();
#endif
        }
    }

    /**
     * @brief What a side checks before it moves or copies within its machine, on this computer and on a server.
     */
    template <typename EntryT>
    class CopyCandidatesTests : public ::testing::Test
    {
      protected:
        static EntryT entry(std::string_view source, std::string_view destination, bool isDirectory = false)
        {
            using Path = decltype(EntryT::source);
            EntryT result{};
            result.source = CopyCandidatesTestDetail::pathOf(source, static_cast<Path const*>(nullptr));
            result.destination = CopyCandidatesTestDetail::pathOf(destination, static_cast<Path const*>(nullptr));
            result.isDirectory = isDirectory;
            return result;
        }
    };

    using CopyEntries = ::testing::Types<SharedData::LocalCopyEntry, SharedData::RemoteCopyEntry>;
    TYPED_TEST_SUITE(CopyCandidatesTests, CopyEntries);

    TYPED_TEST(CopyCandidatesTests, ItemsAreInPlaceOnlyWhenEachOfThemIs)
    {
        EXPECT_TRUE(areInPlace(std::vector{this->entry("/a/x", "/a/x"), this->entry("/a/y", "/a/y")}));
        EXPECT_FALSE(areInPlace(std::vector{this->entry("/a/x", "/a/x"), this->entry("/b/y", "/a/y")}));
    }

    TYPED_TEST(CopyCandidatesTests, ADirectoryDoesNotGoIntoItselfNorBelow)
    {
        for (auto const* const destination : {"/a/x/x", "/a/x/deep/x"})
        {
            const std::vector candidates{this->entry("/a/file", "/a/x/file"), this->entry("/a/x", destination, true)};
            auto const* const found = findIntoItself(candidates);
            ASSERT_NE(found, nullptr) << destination;
            EXPECT_EQ(found->source, candidates.back().source);
        }
    }

    TYPED_TEST(CopyCandidatesTests, OtherPlacesAreNotTakenForTheDirectoryItself)
    {
        EXPECT_EQ(findIntoItself(std::vector{this->entry("/a/x", "/a/x", true)}), nullptr) << "a copy next to itself";
        EXPECT_EQ(findIntoItself(std::vector{this->entry("/a/x", "/a/xy/x", true)}), nullptr);
        EXPECT_EQ(findIntoItself(std::vector{this->entry("/a/x/x", "/a/x", true)}), nullptr) << "out of itself";
        EXPECT_EQ(findIntoItself(std::vector{this->entry("/a/link", "/a/link/link")}), nullptr) << "a link moves";
    }

    TYPED_TEST(CopyCandidatesTests, WhatIsInPlaceIsSplitFromWhatGoesElsewhere)
    {
        const auto split = splitCandidates(
            std::vector{this->entry("/a/x", "/a/x"), this->entry("/b/y", "/a/y"), this->entry("/a/z", "/a/z")}
        );
        ASSERT_EQ(split.elsewhere.size(), 1u);
        EXPECT_NE(split.elsewhere.front().source, split.elsewhere.front().destination);
        EXPECT_EQ(split.inPlace.size(), 2u);
        EXPECT_TRUE(areInPlace(split.inPlace));
    }
}
