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
                .source = {.path = std::move(source)},
            };
        }

        static SharedData::ComparedState someFile()
        {
            return {.exists = true, .type = SharedData::FileType::Regular, .size = 1u, .mtime = 1u};
        }

        std::shared_ptr<WrittenFiles::Turn> lineUp(std::string source, std::string server = "server")
        {
            auto turn = files_->queue(writerOf(source, std::move(server)));
            turn->lineUp(
                [this, source]()
                {
                    woken_.push_back(source);
                }
            );
            return turn;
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
        EXPECT_FALSE(arriving->arrivedState().has_value());

        arriving->arrived(someFile());
        EXPECT_FALSE(arriving->hasCome());
        EXPECT_TRUE(waiting->hasCome());
        EXPECT_TRUE(waiting->arrivedState().has_value());

        const auto later = lineUp("later");
        EXPECT_FALSE(later->arrivedState().has_value());
    }

    TEST_F(WrittenFilesTests, AnArrivalStaysTrueWhenTheNextOneGivesUp)
    {
        const auto arriving = lineUp("arriving");
        auto givingUp = lineUp("giving up");
        const auto waiting = lineUp("waiting");
        arriving->arrived(someFile());
        givingUp.reset();
        EXPECT_TRUE(waiting->hasCome());
        EXPECT_TRUE(waiting->arrivedState().has_value());
    }

    TEST_F(WrittenFilesTests, OneThatIsOnlyQueuedHoldsNobodyUp)
    {
        const auto queued = files_->queue(writerOf("queued"));
        const auto lined = lineUp("lined");
        EXPECT_TRUE(lined->hasCome());
        EXPECT_FALSE(queued->hasCome());
        EXPECT_FALSE(queued->waits());
    }

    TEST_F(WrittenFilesTests, OnlyThoseQueuedLaterHearOfAnArrival)
    {
        const auto earlier = files_->queue(writerOf("earlier"));
        const auto arriving = lineUp("arriving");
        const auto later = files_->queue(writerOf("later"));
        arriving->arrived(someFile());
        EXPECT_FALSE(earlier->arrivedState().has_value()) << "it would put back what the user replaced since";
        EXPECT_TRUE(later->arrivedState().has_value());
    }

    TEST_F(WrittenFilesTests, AWrittenPartialFileIsNotTheOneOfTheOthersAnyMore)
    {
        auto writing = lineUp("writing");
        const auto queued = files_->queue(writerOf("queued"));
        const auto waiting = lineUp("waiting");
        writing->writes();
        writing.reset();
        EXPECT_TRUE(queued->othersWrote());
        EXPECT_TRUE(waiting->othersWrote());

        EXPECT_TRUE(waiting->otherSourceWrote());
        waiting->writes();
        EXPECT_FALSE(waiting->othersWrote());
        EXPECT_FALSE(waiting->otherSourceWrote());
    }

    TEST_F(WrittenFilesTests, OneThatOnlyWaitedLeavesThePartialFileToItsOwner)
    {
        const auto queued = files_->queue(writerOf("queued"));
        lineUp("not writing").reset();
        EXPECT_FALSE(queued->othersWrote());
    }

    TEST_F(WrittenFilesTests, OneThatStoppedHearsOfTheOthersButNotOfItself)
    {
        auto stopping = lineUp("stopping");
        auto other = lineUp("other");
        stopping->writes();
        const auto successor = stopping->successor();
        stopping.reset();
        EXPECT_FALSE(successor->othersWrote());
        EXPECT_TRUE(other->hasCome()) << "one that stopped holds nobody up";

        other->writes();
        other->arrived(someFile());
        EXPECT_TRUE(successor->othersWrote());

        const auto again = files_->queue(writerOf("stopping"));
        EXPECT_FALSE(again->othersWrote());
        EXPECT_TRUE(again->continues(*successor));
        EXPECT_TRUE(again->othersWrote());
        EXPECT_FALSE(again->arrivedState().has_value()) << "the other one was queued later";
    }

    TEST_F(WrittenFilesTests, OnlyTheSameSourceGoesOnWithWhatAStoppedOneLeft)
    {
        auto stopping = lineUp("stopping");
        stopping->writes();
        const auto successor = stopping->successor();
        stopping.reset();
        EXPECT_FALSE(files_->queue(writerOf("stopping"))->otherSourceWrote());
        EXPECT_TRUE(files_->queue(writerOf("other"))->otherSourceWrote());
        auto ofAnotherServer = writerOf("stopping");
        ofAnotherServer.source.server = "another";
        EXPECT_TRUE(files_->queue(std::move(ofAnotherServer))->otherSourceWrote());
    }

    TEST_F(WrittenFilesTests, OneThatWaitedMayContinueThePartOfItsSourceButDoesNotOwnIt)
    {
        auto writing = lineUp("same");
        const auto waiting = lineUp("same");
        writing->writes();
        writing.reset();
        EXPECT_TRUE(waiting->othersWrote());
        EXPECT_FALSE(waiting->otherSourceWrote());

        // The latest one tells what is there.
        const auto queued = files_->queue(writerOf("same"));
        for (std::string const& source : {"other", "same"})
        {
            const auto stopped = files_->queue(writerOf(source));
            stopped->lineUp({});
            stopped->writes();
            stopped->arrived(std::nullopt);
            EXPECT_EQ(queued->otherSourceWrote(), source == "other");
        }
    }

    TEST_F(WrittenFilesTests, OneThatStoppedTwiceStillKnowsWhatItHeard)
    {
        const auto stopTwice = [this](std::shared_ptr<WrittenFiles::Turn> turn, std::string const& source)
        {
            for (int stop = 0; stop < 2; ++stop)
            {
                const auto successor = turn->successor();
                turn.reset();
                turn = files_->queue(writerOf(source));
                EXPECT_TRUE(turn->continues(*successor));
            }
            return turn;
        };

        {
            auto writing = lineUp("writing");
            writing->writes();
            const auto again = stopTwice(std::move(writing), "writing");
            EXPECT_TRUE(files_->queue(writerOf("other"))->otherSourceWrote()) << "its part is still there";
        }
        {
            auto earlier = files_->queue(writerOf("earlier"));
            const auto later = lineUp("later");
            earlier = stopTwice(std::move(earlier), "earlier");
            later->arrived(someFile());
            EXPECT_FALSE(earlier->arrivedState().has_value()) << "it is still the earlier one";
        }
        {
            auto waiting = files_->queue(writerOf("waiting"));
            const auto later = lineUp("later");
            waiting->lineUp({});
            waiting = stopTwice(std::move(waiting), "waiting");
            later->arrived(someFile());
            EXPECT_TRUE(waiting->arrivedState().has_value()) << "it waited for the later one";
        }
        {
            auto stopping = files_->queue(writerOf("stopping"));
            auto other = lineUp("other");
            other->writes();
            other.reset();
            stopping = stopTwice(std::move(stopping), "stopping");
            EXPECT_TRUE(stopping->othersWrote());
            EXPECT_TRUE(stopping->otherSourceWrote());
        }
    }

    TEST_F(WrittenFilesTests, APartThatWasWrittenOverIsNotTheOneOfTheFirstAnyMore)
    {
        auto stopping = lineUp("stopping");
        stopping->writes();
        const auto successor = stopping->successor();
        stopping.reset();
        auto other = lineUp("other");
        other->writes();
        other.reset();
        EXPECT_FALSE(files_->queue(writerOf("other"))->otherSourceWrote());
    }

    TEST_F(WrittenFilesTests, OneThatStoppedWhileItWaitedStillHearsOfTheArrival)
    {
        auto waiting = files_->queue(writerOf("waiting"));
        const auto arriving = lineUp("arriving");
        waiting->lineUp({});
        const auto successor = waiting->successor();
        waiting.reset();
        arriving->arrived(someFile());
        EXPECT_TRUE(successor->arrivedState().has_value());
    }

    TEST_F(WrittenFilesTests, NobodyHearsOfAnArrivalWithoutOthers)
    {
        const auto alone = lineUp("alone");
        EXPECT_TRUE(alone->leaveUnnoticed());
        const auto noticed = lineUp("noticed");
        const auto queued = files_->queue(writerOf("queued"));
        EXPECT_FALSE(noticed->leaveUnnoticed());
        EXPECT_TRUE(noticed->hasCome());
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
                        const auto turn = files_->queue(writerOf("some"));
                        turn->lineUp(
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
