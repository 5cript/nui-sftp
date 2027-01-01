#pragma once

#include "test_remote_file_system_helpers.hpp"

#include <remote_io/async/copy_context.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <future>
#include <memory>
#include <optional>
#include <utility>

namespace RemoteIo::Test
{
    /**
     * @brief The copy on the server of the fake, which the tests of the copy operation rely on.
     */
    class FakeServerSideCopyTests
        : public ::testing::Test
        , protected RemoteFileSystemHelperFixture
    {
      protected:
        struct Copy
        {
            std::shared_ptr<CopyContext> context{};
            std::future<void> settled{};

            bool settles()
            {
                return settled.wait_for(helperReplyTimeout) == std::future_status::ready;
            }
        };

        FakeServerSideCopyTests()
        {
            fileSystem_->addFile(source, "content");
        }

        Copy startCopy(std::optional<CopyRemoteFile::FinalPlace> finalPlace = std::nullopt)
        {
            auto context = runInStrand(
                *fileSystem_,
                [this, &finalPlace]()
                {
                    return fileSystem_->inStrand(
                        CopyRemoteFile{
                            .source = source, .destination = destination, .finalPlace = std::move(finalPlace)
                        }
                    );
                }
            );
            auto copy = Copy{.context = context.value()};
            const auto settled = std::make_shared<std::promise<void>>();
            copy.settled = settled->get_future();
            copy.context->observe(
                [settled, weakContext = std::weak_ptr{copy.context}]()
                {
                    if (const auto context = weakContext.lock(); context && context->settled())
                        settled->set_value();
                }
            );
            return copy;
        }

        std::shared_ptr<FakeRemoteFileSystem> fileSystem_{makeFileSystem({
            .capabilities = {
                .renameSemantics = RenameSemantics::Replaces,
                .probeEntries = true,
                .serverSideCopy = true,
            },
        })};
    };

    TEST_F(FakeServerSideCopyTests, ACopyEndsAfterItsCallerCanObserveIt)
    {
        fileSystem_->holdCopies(true);
        auto copy = startCopy();
        EXPECT_FALSE(copy.context->hasEnded());

        fileSystem_->holdCopies(false);
        ASSERT_TRUE(copy.settles());
        EXPECT_EQ(copy.context->outcome(), AsyncTransferContext::Outcome::Completed);
        EXPECT_EQ(fileSystem_->contentOf(destination), "content");
    }

    TEST_F(FakeServerSideCopyTests, ACanceledCopySettlesLaterAndLeavesNoFile)
    {
        fileSystem_->holdCopies(true);
        auto copy = startCopy();
        copy.context->cancel();
        EXPECT_TRUE(copy.context->hasEnded());
        EXPECT_FALSE(copy.context->settled());

        fileSystem_->holdCopies(false);
        ASSERT_TRUE(copy.settles());
        EXPECT_FALSE(fileSystem_->contentOf(destination).has_value());
    }

    TEST_F(FakeServerSideCopyTests, ATakenDestinationIsReportedAsSuch)
    {
        fileSystem_->addFile(destination, "mine");
        fileSystem_->holdCopies(true);
        auto copy = startCopy();
        fileSystem_->holdCopies(false);

        ASSERT_TRUE(copy.settles());
        ASSERT_TRUE(copy.context->error().has_value());
        EXPECT_EQ(copy.context->error()->kind, RemoteErrorKind::AlreadyExists);
        EXPECT_EQ(fileSystem_->contentOf(destination), "mine");
    }

    TEST_F(FakeServerSideCopyTests, ACopyEndsAtItsFinalPlaceAndReplacesWhatItMay)
    {
        const auto finalPlace = remotePath("/home/user/final.txt");
        const auto copyTo = [this](CopyRemoteFile::FinalPlace place)
        {
            fileSystem_->holdCopies(true);
            auto copy = startCopy(std::move(place));
            fileSystem_->holdCopies(false);
            EXPECT_TRUE(copy.settles());
            return copy.context;
        };
        EXPECT_TRUE(copyTo({.path = finalPlace})->arrived());
        EXPECT_EQ(fileSystem_->contentOf(finalPlace), "content");
        EXPECT_FALSE(fileSystem_->contentOf(destination).has_value());

        fileSystem_->addFile(finalPlace, "mine");
        const auto refused = copyTo({.path = finalPlace});
        ASSERT_TRUE(refused->error().has_value());
        EXPECT_EQ(refused->error()->kind, RemoteErrorKind::AlreadyExists);
        EXPECT_FALSE(refused->arrived());
        EXPECT_EQ(fileSystem_->contentOf(finalPlace), "mine");

        EXPECT_TRUE(copyTo({.path = finalPlace, .mayReplace = true})->arrived());
        EXPECT_EQ(fileSystem_->contentOf(finalPlace), "content");
    }

    TEST_F(FakeServerSideCopyTests, ClosingFailsTheCopies)
    {
        fileSystem_->holdCopies(true);
        auto copy = startCopy();
        fileSystem_->close();

        ASSERT_TRUE(copy.settles());
        ASSERT_TRUE(copy.context->error().has_value());
        EXPECT_EQ(copy.context->error()->kind, RemoteErrorKind::ConnectionLost);
    }
}
