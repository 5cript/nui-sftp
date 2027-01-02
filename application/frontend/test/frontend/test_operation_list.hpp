#pragma once

#include <frontend/session_components/operation_queue/operation_list.hpp>

#include <nui/event_system/event_context.hpp>

#include <gtest/gtest.h>

#include <cstddef>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace OperationQueueTests
{
    class OperationListTests : public ::testing::Test
    {
      protected:
        using List = OperationList<std::string>;

        void TearDown() override
        {
            Nui::globalEventContext.reset();
        }

        static Ids::OperationId idOf(std::string const& name)
        {
            return Ids::makeOperationId(name);
        }

        static std::shared_ptr<std::string> operation(std::string const& name)
        {
            return std::make_shared<std::string>(name);
        }

        void append(std::vector<std::string> const& names)
        {
            for (auto const& name : names)
                EXPECT_TRUE(list.insert(idOf(name), operation(name), list.size()));
        }

        std::vector<std::string> names() const
        {
            std::vector<std::string> result{};
            for (auto const& operation : list.operations())
                result.push_back(*operation);
            return result;
        }

        List list{};
    };

    using Names = std::vector<std::string>;

    TEST_F(OperationListTests, AppendedOperationsKeepTheOrderTheyCameIn)
    {
        append({"c", "a", "b"});

        EXPECT_EQ(names(), (Names{"c", "a", "b"}));
        EXPECT_EQ(list.size(), 3u);
        EXPECT_FALSE(list.empty());
    }

    TEST_F(OperationListTests, AnIdIsInTheListOnce)
    {
        append({"a"});

        EXPECT_FALSE(list.insert(idOf("a"), operation("other"), 0u));
        EXPECT_EQ(names(), (Names{"a"}));
    }

    TEST_F(OperationListTests, OperationsAreInsertedAtTheIndex)
    {
        append({"a", "b"});
        EXPECT_TRUE(list.insert(idOf("front"), operation("front"), 0u));
        EXPECT_TRUE(list.insert(idOf("middle"), operation("middle"), 2u));
        EXPECT_TRUE(list.insert(idOf("clamped"), operation("clamped"), 100u));

        EXPECT_EQ(names(), (Names{"front", "a", "middle", "b", "clamped"}));
    }

    TEST_F(OperationListTests, MovedOperationsEndAtTheNewIndex)
    {
        append({"a", "b", "c", "d"});

        list.move(idOf("a"), 2u);
        EXPECT_EQ(names(), (Names{"b", "c", "a", "d"}));
        list.move(idOf("d"), 0u);
        EXPECT_EQ(names(), (Names{"d", "b", "c", "a"}));
        list.move(idOf("b"), 2u);
        EXPECT_EQ(names(), (Names{"d", "c", "b", "a"}));
        list.move(idOf("d"), 100u);
        EXPECT_EQ(names(), (Names{"c", "b", "a", "d"}));
        list.move(idOf("missing"), 0u);
        list.move(idOf("a"), 2u);
        EXPECT_EQ(names(), (Names{"c", "b", "a", "d"}));
    }

    TEST_F(OperationListTests, ErasedOperationsAreGone)
    {
        append({"a", "b", "c"});

        EXPECT_TRUE(list.erase(idOf("b")));
        EXPECT_FALSE(list.erase(idOf("b")));
        EXPECT_EQ(list.find(idOf("b")), nullptr);
        EXPECT_EQ(names(), (Names{"a", "c"}));
    }

    TEST_F(OperationListTests, AnOperationOutlivesTheListWhenItIsShared)
    {
        append({"a"});
        const auto shared = list.find(idOf("a"));
        list.erase(idOf("a"));

        ASSERT_NE(shared, nullptr);
        EXPECT_EQ(*shared, "a");
    }

    TEST_F(OperationListTests, MovingBetweenTheSameRowsNeverRunsOutOfPlaces)
    {
        append({"first", "a", "b", "last"});

        // Each move halves the room between the first two rows.
        for (int round = 0; round != 200; ++round)
        {
            const auto lower = names().at(2u);
            list.move(idOf(lower), 1u);
            ASSERT_EQ(names().at(1u), lower) << "round " << round;
            ASSERT_EQ(names().front(), "first");
            ASSERT_EQ(names().back(), "last");
        }
    }

    TEST_F(OperationListTests, RandomChangesMatchAPlainList)
    {
        std::mt19937 random{20270102u};
        const auto below = [&random](std::size_t count)
        {
            return std::uniform_int_distribution<std::size_t>{0u, count - 1u}(random);
        };

        Names expected{};
        for (int step = 0; step != 3000; ++step)
        {
            if (const auto action = below(4u); expected.empty() || (action == 0u && expected.size() < 30u))
            {
                const auto name = std::to_string(step);
                const auto index = below(expected.size() + 1u);
                list.insert(idOf(name), operation(name), index);
                expected.insert(expected.begin() + static_cast<std::ptrdiff_t>(index), name);
            }
            else if (action == 1u)
            {
                const auto index = below(expected.size());
                list.erase(idOf(expected[index]));
                expected.erase(expected.begin() + static_cast<std::ptrdiff_t>(index));
            }
            else
            {
                const auto from = below(expected.size());
                const auto to = below(expected.size());
                const auto name = expected[from];
                list.move(idOf(name), to);
                expected.erase(expected.begin() + static_cast<std::ptrdiff_t>(from));
                expected.insert(expected.begin() + static_cast<std::ptrdiff_t>(to), name);
            }
            ASSERT_EQ(names(), expected) << "step " << step;
        }
    }
}
