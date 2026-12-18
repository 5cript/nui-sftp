#pragma once

#include <frontend/close_tab_rules.hpp>

#include <gtest/gtest.h>

namespace CloseTab::Test
{
    TEST(CloseTabRulesTests, CtrlWClosesOutsideMacOs)
    {
        EXPECT_TRUE(isCloseTabPress({.key = "w", .control = true}, false));
        EXPECT_TRUE(isCloseTabPress({.key = "W", .control = true}, false));
    }

    TEST(CloseTabRulesTests, CmdWClosesOnMacOs)
    {
        EXPECT_TRUE(isCloseTabPress({.key = "w", .meta = true}, true));
        EXPECT_FALSE(isCloseTabPress({.key = "w", .control = true}, true));
    }

    TEST(CloseTabRulesTests, MetaWDoesNotCloseOutsideMacOs)
    {
        EXPECT_FALSE(isCloseTabPress({.key = "w", .meta = true}, false));
        EXPECT_FALSE(isCloseTabPress({.key = "w", .control = true, .meta = true}, false));
    }

    TEST(CloseTabRulesTests, OtherModifiersOrKeysDoNotClose)
    {
        EXPECT_FALSE(isCloseTabPress({.key = "w"}, false));
        EXPECT_FALSE(isCloseTabPress({.key = "W", .control = true, .shift = true}, false));
        EXPECT_FALSE(isCloseTabPress({.key = "w", .control = true, .alt = true}, false));
        EXPECT_FALSE(isCloseTabPress({.key = "w", .meta = true, .shift = true}, true));
        EXPECT_FALSE(isCloseTabPress({.key = "q", .control = true}, false));
        EXPECT_FALSE(isCloseTabPress({.key = "Control", .control = true}, false));
    }

    TEST(CloseTabRulesTests, RepeatsOfAHeldKeyDoNotClose)
    {
        EXPECT_FALSE(isCloseTabPress({.key = "w", .control = true, .repeat = true}, false));
        EXPECT_FALSE(isCloseTabPress({.key = "w", .meta = true, .repeat = true}, true));
    }

    TEST(CloseTabRulesTests, MacOsIsToldByTheUserAgent)
    {
        EXPECT_TRUE(isMacOsUserAgent("Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36"));
        EXPECT_FALSE(isMacOsUserAgent("Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36"));
        EXPECT_FALSE(isMacOsUserAgent("Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 Edg/158.0"));
    }

    TEST(CloseTabRulesTests, TypingIsAKeyWithoutCommandModifiers)
    {
        EXPECT_TRUE(isTypingPress({.key = "a"}));
        EXPECT_TRUE(isTypingPress({.key = "A", .shift = true}));
        EXPECT_TRUE(isTypingPress({.key = "Backspace"}));
        EXPECT_TRUE(isTypingPress({.key = "Enter"}));
    }

    TEST(CloseTabRulesTests, ModifierKeysAndCommandChordsAreNoTyping)
    {
        EXPECT_FALSE(isTypingPress({.key = "Control", .control = true}));
        EXPECT_FALSE(isTypingPress({.key = "Meta", .meta = true}));
        EXPECT_FALSE(isTypingPress({.key = "Shift", .shift = true}));
        EXPECT_FALSE(isTypingPress({.key = "Alt", .alt = true}));
        EXPECT_FALSE(isTypingPress({.key = "w", .control = true}));
        EXPECT_FALSE(isTypingPress({.key = "w", .meta = true}));
        EXPECT_FALSE(isTypingPress({.key = "w", .alt = true}));
    }

    TEST(CloseTabRulesTests, EveryClosableTabButTerminalsCloses)
    {
        EXPECT_TRUE(closableByShortcut("document:4f1c", true));
        EXPECT_TRUE(closableByShortcut("file-explorer", true));
        EXPECT_TRUE(closableByShortcut("operation-queue", true));
        EXPECT_TRUE(closableByShortcut("file-tracking", true));
        EXPECT_TRUE(closableByShortcut("session-options", true));
        EXPECT_TRUE(closableByShortcut("command-history", true));
        EXPECT_TRUE(closableByShortcut("command-snippets", true));
    }

    TEST(CloseTabRulesTests, TerminalsStayOpen)
    {
        EXPECT_FALSE(closableByShortcut("terminal", true));
        EXPECT_FALSE(closableByShortcut("local-shell:bash", true));
        EXPECT_FALSE(closableByShortcut("local-shell:", true));
    }

    TEST(CloseTabRulesTests, ATabWithoutCloseButtonOrLayoutIdStaysOpen)
    {
        EXPECT_FALSE(closableByShortcut("file-explorer", false));
        EXPECT_FALSE(closableByShortcut("", true));
    }
}
