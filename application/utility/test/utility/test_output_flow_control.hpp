#pragma once

#include <utility/output_acknowledger.hpp>
#include <utility/output_credit.hpp>

#include <gtest/gtest.h>

#include <cstddef>
#include <memory>
#include <thread>
#include <vector>

namespace Utility::Tests
{
    using namespace ::testing;

    TEST(OutputCreditTests, EverythingIsAvailableWhileNothingIsOutstanding)
    {
        const OutputCredit credit{1000u};
        EXPECT_EQ(credit.available(), 1000u);
        EXPECT_EQ(credit.outstanding(), 0u);
    }

    TEST(OutputCreditTests, SpendingTakesFromWhatIsAvailable)
    {
        OutputCredit credit{1000u};
        credit.spend(300u);
        EXPECT_EQ(credit.available(), 700u);
        EXPECT_EQ(credit.outstanding(), 300u);
    }

    TEST(OutputCreditTests, NothingIsAvailableOnceTheLimitIsSpent)
    {
        OutputCredit credit{1000u};
        credit.spend(1000u);
        EXPECT_EQ(credit.available(), 0u);
    }

    TEST(OutputCreditTests, OverspendingWaitsForAcknowledgementsLikeTheRest)
    {
        OutputCredit credit{1000u};
        credit.spend(1500u);
        EXPECT_EQ(credit.available(), 0u);
        credit.acknowledge(400u);
        EXPECT_EQ(credit.available(), 0u);
        credit.acknowledge(200u);
        EXPECT_EQ(credit.available(), 100u);
    }

    TEST(OutputCreditTests, AcknowledgingGivesCreditBack)
    {
        OutputCredit credit{1000u};
        credit.spend(1000u);
        credit.acknowledge(250u);
        EXPECT_EQ(credit.available(), 250u);
        EXPECT_EQ(credit.outstanding(), 750u);
    }

    TEST(OutputCreditTests, AcknowledgingMoreThanOutstandingAcknowledgesEverything)
    {
        OutputCredit credit{1000u};
        credit.spend(100u);
        credit.acknowledge(500u);
        EXPECT_EQ(credit.outstanding(), 0u);
        EXPECT_EQ(credit.available(), 1000u);
    }

    TEST(OutputCreditTests, SpendingAndAcknowledgingOnTwoThreadsLosesNothing)
    {
        OutputCredit credit{1000u};
        constexpr std::size_t rounds = 100000u;
        credit.spend(rounds);
        std::thread spender{[&credit]()
                            {
                                for (std::size_t round = 0u; round < rounds; ++round)
                                    credit.spend(1u);
                            }};
        for (std::size_t round = 0u; round < rounds; ++round)
            credit.acknowledge(1u);
        spender.join();
        EXPECT_EQ(credit.outstanding(), rounds);
    }

    class OutputAcknowledgerTests : public Test
    {
      protected:
        std::vector<std::size_t> acknowledgements{};

        std::shared_ptr<OutputAcknowledger> makeAcknowledger(std::size_t batch)
        {
            return OutputAcknowledger::create(
                [this](std::size_t bytes)
                {
                    acknowledgements.push_back(bytes);
                },
                batch
            );
        }
    };

    TEST_F(OutputAcknowledgerTests, ReceivingAcknowledgesNothing)
    {
        const auto acknowledger = makeAcknowledger(100u);
        auto receipt = acknowledger->receive(500u);
        EXPECT_TRUE(acknowledgements.empty());
        EXPECT_EQ(acknowledger->unprocessed(), 500u);
        EXPECT_EQ(receipt.bytes(), 500u);
    }

    TEST_F(OutputAcknowledgerTests, ProcessedOutputIsCollectedUntilTheBatchIsFull)
    {
        const auto acknowledger = makeAcknowledger(100u);
        auto first = acknowledger->receive(60u);
        auto second = acknowledger->receive(60u);
        auto third = acknowledger->receive(60u);
        first.complete();
        EXPECT_TRUE(acknowledgements.empty());
        second.complete();
        EXPECT_EQ(acknowledgements, (std::vector<std::size_t>{120u}));
    }

    TEST_F(OutputAcknowledgerTests, NothingLeftUnprocessedSendsTheBatchEarly)
    {
        const auto acknowledger = makeAcknowledger(100u);
        auto first = acknowledger->receive(10u);
        auto second = acknowledger->receive(20u);
        first.complete();
        EXPECT_TRUE(acknowledgements.empty());
        second.complete();
        EXPECT_EQ(acknowledgements, (std::vector<std::size_t>{30u}));
        EXPECT_EQ(acknowledger->unprocessed(), 0u);
    }

    TEST_F(OutputAcknowledgerTests, OnlyTheFirstCompletionCounts)
    {
        const auto acknowledger = makeAcknowledger(100u);
        auto receipt = acknowledger->receive(10u);
        receipt.complete();
        receipt.complete();
        EXPECT_EQ(acknowledgements, (std::vector<std::size_t>{10u}));
        EXPECT_EQ(receipt.bytes(), 0u);
    }

    TEST_F(OutputAcknowledgerTests, ADroppedReceiptCompletes)
    {
        const auto acknowledger = makeAcknowledger(100u);
        {
            auto receipt = acknowledger->receive(10u);
        }
        EXPECT_EQ(acknowledgements, (std::vector<std::size_t>{10u}));
    }

    TEST_F(OutputAcknowledgerTests, AMovedReceiptCompletesOnce)
    {
        const auto acknowledger = makeAcknowledger(100u);
        {
            auto receipt = acknowledger->receive(10u);
            auto moved = std::move(receipt);
            EXPECT_EQ(receipt.bytes(), 0u);
            EXPECT_EQ(moved.bytes(), 10u);
        }
        EXPECT_EQ(acknowledgements, (std::vector<std::size_t>{10u}));
    }

    TEST_F(OutputAcknowledgerTests, AssigningOverAReceiptCompletesTheOldOne)
    {
        const auto acknowledger = makeAcknowledger(1000u);
        auto first = acknowledger->receive(10u);
        auto second = acknowledger->receive(20u);
        first = std::move(second);
        EXPECT_EQ(acknowledger->unprocessed(), 20u);
        first.complete();
        EXPECT_EQ(acknowledgements, (std::vector<std::size_t>{30u}));
    }

    TEST_F(OutputAcknowledgerTests, CompletionOutOfOrderAcknowledgesEverythingOnce)
    {
        const auto acknowledger = makeAcknowledger(1000u);
        auto first = acknowledger->receive(10u);
        auto second = acknowledger->receive(20u);
        second.complete();
        first.complete();
        EXPECT_EQ(acknowledgements, (std::vector<std::size_t>{30u}));
    }

    TEST_F(OutputAcknowledgerTests, AReceiptOutlivingItsAcknowledgerDoesNothing)
    {
        auto acknowledger = makeAcknowledger(100u);
        auto receipt = acknowledger->receive(10u);
        acknowledger.reset();
        receipt.complete();
        EXPECT_TRUE(acknowledgements.empty());
    }

    TEST_F(OutputAcknowledgerTests, AnEmptyReceiptDoesNothing)
    {
        OutputReceipt receipt{};
        receipt.complete();
        EXPECT_EQ(receipt.bytes(), 0u);
    }

    TEST_F(OutputAcknowledgerTests, AcknowledgementsKeepACreditFromStalling)
    {
        OutputCredit credit{300u};
        const auto acknowledger = OutputAcknowledger::create(
            [&credit](std::size_t bytes)
            {
                credit.acknowledge(bytes);
            },
            100u
        );
        std::vector<OutputReceipt> inFlight{};
        std::size_t delivered = 0u;
        constexpr std::size_t chunk = 70u;
        constexpr std::size_t total = 10000u;
        while (delivered < total)
        {
            while (credit.available() > 0u && delivered < total)
            {
                credit.spend(chunk);
                delivered += chunk;
                inFlight.push_back(acknowledger->receive(chunk));
            }
            ASSERT_FALSE(inFlight.empty()) << "the producer waits for output nobody holds";
            EXPECT_LE(credit.outstanding(), 300u + chunk);
            inFlight.front().complete();
            inFlight.erase(inFlight.begin());
        }
        inFlight.clear();
        EXPECT_EQ(credit.outstanding(), 0u);
    }
}
