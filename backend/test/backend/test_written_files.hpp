#pragma once

#include <backend/sftp/written_files.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace Test
{
    class WrittenFilesTests : public ::testing::Test
    {
      protected:
        static WrittenFiles::Writer writerOf(std::string source, std::string server = "server")
        {
            return {
                .destination = {.server = std::move(server), .path = "/target"},
                .partialFile = "/target.filepart",
                .source = std::move(source),
            };
        }

        std::shared_ptr<WrittenFiles::Turn> lineUp(std::string source, std::string server = "server")
        {
            return files_->lineUp(
                writerOf(source, std::move(server)),
                [this, source]()
                {
                    woken_.push_back(source);
                }
            );
        }

        std::shared_ptr<WrittenFiles> files_{std::make_shared<WrittenFiles>()};
        std::vector<std::string> woken_{};
    };

    TEST_F(WrittenFilesTests, TheOthersWaitInTheOrderTheyCame)
    {
        auto first = lineUp("first");
        auto second = lineUp("second");
        const auto third = lineUp("third");
        EXPECT_TRUE(first->hasCome());
        EXPECT_FALSE(second->hasCome());
        EXPECT_FALSE(third->hasCome());
        EXPECT_EQ(third->currentSource(), "first");

        first.reset();
        EXPECT_TRUE(second->hasCome());
        EXPECT_FALSE(third->hasCome());
        EXPECT_EQ(third->currentSource(), "second");
        EXPECT_TRUE(std::ranges::contains(woken_, "second"));

        second.reset();
        EXPECT_TRUE(third->hasCome());
        EXPECT_TRUE(std::ranges::contains(woken_, "third"));
    }

    TEST_F(WrittenFilesTests, AnotherServerIsAnotherFile)
    {
        const auto here = lineUp("here", "one");
        const auto there = lineUp("there", "other");
        EXPECT_TRUE(here->hasCome());
        EXPECT_TRUE(there->hasCome());
    }

    TEST_F(WrittenFilesTests, OneThatStopsWaitingLetsNobodyIn)
    {
        const auto first = lineUp("first");
        auto second = lineUp("second");
        const auto third = lineUp("third");
        second.reset();
        EXPECT_FALSE(third->hasCome());
        EXPECT_TRUE(woken_.empty());
    }

    TEST_F(WrittenFilesTests, OnlyAnArrivalIsRememberedForThoseWhoWaited)
    {
        auto failing = lineUp("failing");
        auto arriving = lineUp("arriving");
        const auto waiting = lineUp("waiting");
        failing.reset();
        EXPECT_FALSE(arriving->othersArrived());

        arriving->arrived();
        EXPECT_FALSE(arriving->hasCome());
        EXPECT_TRUE(waiting->hasCome());
        EXPECT_TRUE(waiting->othersArrived());

        const auto later = lineUp("later");
        EXPECT_FALSE(later->othersArrived());
    }

    TEST_F(WrittenFilesTests, AnArrivalStaysTrueWhenTheNextOneGivesUp)
    {
        const auto arriving = lineUp("arriving");
        auto givingUp = lineUp("giving up");
        const auto waiting = lineUp("waiting");
        arriving->arrived();
        givingUp.reset();
        EXPECT_TRUE(waiting->hasCome());
        EXPECT_TRUE(waiting->othersArrived());
    }

    TEST_F(WrittenFilesTests, PartialFilesAreThoseOfTheOnesWhoseTurnItIs)
    {
        auto first = lineUp("first");
        const auto second = lineUp("second");
        EXPECT_EQ(files_->partialFiles("server"), std::vector<std::string>{"/target.filepart"});
        EXPECT_TRUE(files_->partialFiles("other").empty());
    }

    TEST_F(WrittenFilesTests, OneAtATimeFromManyThreads)
    {
        constexpr int threadCount = 8;
        constexpr int rounds = 200;
        std::atomic_int writing{0};
        std::atomic_bool overlapped{false};
        std::vector<std::jthread> threads{};
        for (int number = 0; number < threadCount; ++number)
        {
            threads.emplace_back(
                [&]()
                {
                    for (int round = 0; round < rounds; ++round)
                    {
                        const auto wakes = std::make_shared<std::atomic_uint>(0u);
                        const auto turn = files_->lineUp(
                            writerOf("some"),
                            [wakes]()
                            {
                                ++*wakes;
                                wakes->notify_one();
                            }
                        );
                        for (auto seen = wakes->load(); !turn->hasCome(); seen = wakes->load())
                            wakes->wait(seen);
                        if (writing.fetch_add(1) != 0)
                            overlapped = true;
                        writing.fetch_sub(1);
                    }
                }
            );
        }
        threads.clear();
        EXPECT_FALSE(overlapped.load());
    }
}
