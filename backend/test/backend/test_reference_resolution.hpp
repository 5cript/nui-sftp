#pragma once

#include <persistence/state/state.hpp>

#include <gtest/gtest.h>

#include <optional>

namespace Test
{
    TEST(ReferenceResolutionTests, AReferenceToAMissingGroupTakesTheDefaultGroup)
    {
        Persistence::State state{};
        state.terminalOptions["default"] = Persistence::TerminalOptions{.fontSize = 15u};
        state.queueOptions["default"] = Persistence::QueueOptions{.startInPausedState = true};
        auto session = Persistence::SessionOptions::create(std::nullopt, Persistence::TerminalEngineType::ssh);
        session.terminalOptions.ref(Persistence::Reference{"deleted"});
        session.queueOptions.ref(Persistence::Reference{"deleted"});

        state.resolveReferencesOf(session);

        EXPECT_EQ(session.terminalOptions.value().fontSize, 15u);
        EXPECT_EQ(session.queueOptions.value().startInPausedState, true);
    }

    TEST(ReferenceResolutionTests, WithoutADefaultGroupAMissingGroupLeavesTheOwnValues)
    {
        Persistence::State state{};
        state.terminalOptions["other"] = Persistence::TerminalOptions{.fontSize = 15u, .cursorBlink = true};
        auto session = Persistence::SessionOptions::create(std::nullopt, Persistence::TerminalEngineType::ssh);
        session.terminalOptions.ref(Persistence::Reference{"deleted"});
        session.terminalOptions.value().fontSize = 11u;

        state.resolveReferencesOf(session);

        EXPECT_EQ(session.terminalOptions.value().fontSize, 11u);
        EXPECT_FALSE(session.terminalOptions.value().cursorBlink.has_value());
    }
}
