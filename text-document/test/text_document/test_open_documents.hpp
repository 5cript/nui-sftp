#pragma once

#include <text_document/open_documents.hpp>

#include <gtest/gtest.h>

#include <vector>

namespace Test
{
    class OpenDocumentsTests : public ::testing::Test
    {
      protected:
        Ids::DocumentId first_{Ids::makeDocumentId("first")};
        Ids::DocumentId second_{Ids::makeDocumentId("second")};
        Ids::DocumentId third_{Ids::makeDocumentId("third")};
        Ids::DocumentId unknown_{Ids::makeDocumentId("unknown")};
        TextDocument::OpenDocuments documents_{};
    };

    TEST_F(OpenDocumentsTests, UnsavedDocumentsComeInTheOrderTheyWereOpened)
    {
        ASSERT_TRUE(documents_.add(third_, 1));
        ASSERT_TRUE(documents_.add(first_, 2));
        ASSERT_TRUE(documents_.add(second_, 1));
        EXPECT_TRUE(documents_.unsavedDocuments().empty());

        EXPECT_TRUE(documents_.setUnsaved(second_, true));
        EXPECT_TRUE(documents_.setUnsaved(third_, true));
        EXPECT_TRUE(documents_.setUnsaved(first_, true));
        EXPECT_EQ(documents_.unsavedDocuments(), (std::vector{third_, first_, second_}));
        EXPECT_EQ(documents_.unsavedDocuments(1), (std::vector{third_, second_}));
        EXPECT_EQ(documents_.unsavedDocuments(2), (std::vector{first_}));
        EXPECT_TRUE(documents_.unsavedDocuments(3).empty());

        EXPECT_TRUE(documents_.setUnsaved(third_, false));
        EXPECT_FALSE(documents_.isUnsaved(third_));
        EXPECT_TRUE(documents_.isUnsaved(second_));
        EXPECT_EQ(documents_.unsavedDocuments(1), (std::vector{second_}));
    }

    TEST_F(OpenDocumentsTests, DocumentsBelongToTheirOwner)
    {
        documents_.add(first_, 1);
        documents_.add(second_, 2);
        documents_.add(third_, 1);

        EXPECT_EQ(documents_.documentsOf(1), (std::vector{first_, third_}));
        EXPECT_EQ(documents_.documentsOf(2), (std::vector{second_}));
        EXPECT_EQ(documents_.documents(), (std::vector{first_, second_, third_}));
        EXPECT_EQ(documents_.ownerOf(second_), 2);
        EXPECT_FALSE(documents_.ownerOf(unknown_).has_value());
    }

    TEST_F(OpenDocumentsTests, AnOpenDocumentIsAddedOnce)
    {
        EXPECT_TRUE(documents_.add(first_, 1));
        EXPECT_FALSE(documents_.add(first_, 2));
        EXPECT_EQ(documents_.ownerOf(first_), 1);
        EXPECT_EQ(documents_.documentsOf(1), (std::vector{first_}));
    }

    TEST_F(OpenDocumentsTests, RemovedAndUnknownDocumentsAreNotUnsaved)
    {
        documents_.add(first_, 1);
        documents_.add(second_, 1);
        documents_.setUnsaved(first_, true);

        EXPECT_TRUE(documents_.remove(first_));
        EXPECT_FALSE(documents_.remove(first_));
        EXPECT_FALSE(documents_.isUnsaved(first_));
        EXPECT_TRUE(documents_.unsavedDocuments().empty());
        EXPECT_EQ(documents_.documentsOf(1), (std::vector{second_}));

        EXPECT_FALSE(documents_.setUnsaved(unknown_, true));
        EXPECT_FALSE(documents_.isUnsaved(unknown_));
        EXPECT_TRUE(documents_.unsavedDocuments().empty());
    }
}
