#pragma once

#include <text_document/unsaved_sequence.hpp>

#include <gtest/gtest.h>

#include <functional>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace Test
{
    class UnsavedSequenceTests : public ::testing::Test
    {
      protected:
        using UnsavedAnswer = TextDocument::UnsavedAnswer;

        /**
         * @brief Starts the sequence for @p documents. Questions and saves wait until the test answers them.
         */
        void start(std::vector<Ids::DocumentId> documents)
        {
            TextDocument::askAboutUnsaved(
                std::move(documents),
                {
                    .isUnsaved =
                        [this](Ids::DocumentId const& id)
                    {
                        return unsaved_.contains(id.value());
                    },
                    .ask =
                        [this](Ids::DocumentId const& id, std::function<void(UnsavedAnswer)> answer)
                    {
                        asked_.push_back(id.value());
                        pendingAnswer_ = std::move(answer);
                    },
                    .save =
                        [this](Ids::DocumentId const& id, std::function<void(bool)> done)
                    {
                        saving_.push_back(id.value());
                        pendingSave_ = std::move(done);
                    },
                    .onAnswered =
                        [this](std::vector<Ids::DocumentId> discarded)
                    {
                        std::vector<std::string> names{};
                        for (auto const& id : discarded)
                            names.push_back(id.value());
                        answered_ = std::move(names);
                    },
                    .onStopped =
                        [this]()
                    {
                        ++stopped_;
                    },
                }
            );
        }

        void answer(UnsavedAnswer given)
        {
            ASSERT_TRUE(pendingAnswer_);
            std::exchange(pendingAnswer_, {})(given);
        }

        /** @brief Ends the pending save; a successful one leaves @p clean without unsaved changes first. */
        void finishSave(bool saved, std::string const& clean)
        {
            ASSERT_TRUE(pendingSave_);
            if (saved)
                unsaved_.erase(clean);
            std::exchange(pendingSave_, {})(saved);
        }

        static Ids::DocumentId id(std::string const& name)
        {
            return Ids::makeDocumentId(name);
        }

        std::set<std::string> unsaved_{"first", "second", "third"};
        std::vector<std::string> asked_{};
        std::vector<std::string> saving_{};
        std::function<void(UnsavedAnswer)> pendingAnswer_{};
        std::function<void(bool)> pendingSave_{};
        std::optional<std::vector<std::string>> answered_{};
        int stopped_{0};
    };

    TEST_F(UnsavedSequenceTests, AsksInOrderAndSkipsDocumentsWithoutUnsavedChanges)
    {
        unsaved_.erase("second");
        start({id("first"), id("second"), id("third"), id("unknown")});

        answer(UnsavedAnswer::Discard);
        answer(UnsavedAnswer::Discard);
        EXPECT_EQ(asked_, (std::vector<std::string>{"first", "third"}));
        ASSERT_TRUE(answered_.has_value());
        EXPECT_EQ(*answered_, (std::vector<std::string>{"first", "third"}));
        EXPECT_EQ(stopped_, 0);
    }

    TEST_F(UnsavedSequenceTests, NothingToAskGoesAheadAtOnce)
    {
        unsaved_.clear();
        start({id("first"), id("second")});

        EXPECT_TRUE(asked_.empty());
        ASSERT_TRUE(answered_.has_value());
        EXPECT_TRUE(answered_->empty());
    }

    TEST_F(UnsavedSequenceTests, SaveWaitsForTheSaveThenAsksTheNext)
    {
        start({id("first"), id("second")});

        answer(UnsavedAnswer::Save);
        EXPECT_EQ(saving_, (std::vector<std::string>{"first"}));
        EXPECT_EQ(asked_.size(), 1u) << "the next question waits for the save";
        finishSave(true, "first");
        answer(UnsavedAnswer::Discard);

        EXPECT_EQ(asked_, (std::vector<std::string>{"first", "second"}));
        ASSERT_TRUE(answered_.has_value());
        EXPECT_EQ(*answered_, (std::vector<std::string>{"second"})) << "the saved document is not discarded";
    }

    TEST_F(UnsavedSequenceTests, ADocumentTypedIntoDuringItsSaveIsAskedAgain)
    {
        start({id("first")});

        answer(UnsavedAnswer::Save);
        // The save went through, but the document has unsaved changes again.
        std::exchange(pendingSave_, {})(true);
        EXPECT_EQ(asked_, (std::vector<std::string>{"first", "first"}));
        EXPECT_FALSE(answered_.has_value());

        answer(UnsavedAnswer::Save);
        finishSave(true, "first");
        ASSERT_TRUE(answered_.has_value());
        EXPECT_TRUE(answered_->empty());
    }

    TEST_F(UnsavedSequenceTests, AFailedSaveStopsTheSequence)
    {
        start({id("first"), id("second")});

        answer(UnsavedAnswer::Save);
        finishSave(false, "first");
        EXPECT_EQ(asked_, (std::vector<std::string>{"first"}));
        EXPECT_FALSE(answered_.has_value());
        EXPECT_FALSE(pendingAnswer_);
        EXPECT_EQ(stopped_, 1);
    }

    TEST_F(UnsavedSequenceTests, CancelStopsWithoutDiscardingAnything)
    {
        start({id("first"), id("second"), id("third")});

        answer(UnsavedAnswer::Discard);
        answer(UnsavedAnswer::Cancel);
        EXPECT_EQ(asked_, (std::vector<std::string>{"first", "second"}));
        EXPECT_FALSE(answered_.has_value()) << "the discarded first document stays open";
        EXPECT_FALSE(pendingAnswer_);
        EXPECT_EQ(stopped_, 1);
    }
}
