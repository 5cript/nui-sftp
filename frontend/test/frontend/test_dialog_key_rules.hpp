#pragma once

#include <frontend/dialog/dialog_key_rules.hpp>

#include <gtest/gtest.h>

#include <string>

namespace DialogKeyRules::Test
{
    namespace
    {
        KeyDown press(std::string const& key, bool isRepeat = false)
        {
            return {.code = key, .key = key, .isRepeat = isRepeat, .isOnButton = true};
        }
    }

    TEST(DialogKeyRulesTests, AShortPressDoesNotCloseADialogThatWantsItHeld)
    {
        for (auto const* const key : {"Enter", " ", "Escape"})
        {
            Rules rules{};
            rules.opened(true, true);
            const auto down = rules.down(press(key));
            EXPECT_EQ(down.action, Action::StartHold);
            EXPECT_TRUE(down.swallows);
            const auto up = rules.up(key);
            EXPECT_EQ(up.action, Action::EndHold);
            EXPECT_TRUE(up.swallows);
        }
    }

    TEST(DialogKeyRulesTests, TheRestOfAHeldPressDoesNotReachWhatGetsTheFocusBack)
    {
        Rules rules{};
        rules.opened(true, true);
        rules.down(press("Enter"));
        EXPECT_TRUE(rules.down(press("Enter", true)).swallows);
        rules.closed();
        EXPECT_TRUE(rules.down(press("Enter", true)).swallows);
        EXPECT_TRUE(rules.up("Enter").swallows);
        EXPECT_FALSE(rules.down(press("Enter")).swallows) << "a new press is for the terminal";
        EXPECT_FALSE(rules.up("Enter").swallows);
    }

    TEST(DialogKeyRulesTests, ANewPressIsForTheTerminalWhenTheReleaseWasNotSeen)
    {
        Rules rules{};
        rules.opened(true, true);
        rules.down(press("Enter"));
        rules.closed();
        EXPECT_FALSE(rules.down(press("Enter")).swallows);

        rules.opened(true, true);
        rules.down(press("Enter"));
        rules.closed();
        rules.focusLost();
        EXPECT_FALSE(rules.up("Enter").swallows);
    }

    TEST(DialogKeyRulesTests, AHeldKeyDoesNotAnswerTheNextDialog)
    {
        Rules rules{};
        rules.opened(true, true);
        rules.down(press("Enter"));
        rules.closed();
        rules.opened(true, true);
        const auto repeat = rules.down(press("Enter", true));
        EXPECT_EQ(repeat.action, Action::None);
        EXPECT_TRUE(repeat.swallows);
    }

    TEST(DialogKeyRulesTests, AKeyThatIsDownBeforeTheDialogComesDoesNotCloseIt)
    {
        for (const bool mustHold : {false, true})
        {
            Rules rules{};
            rules.opened(mustHold, true);
            for (auto const* const key : {"Enter", " ", "Escape"})
            {
                const auto repeat = rules.down(press(key, true));
                EXPECT_EQ(repeat.action, Action::None);
                EXPECT_TRUE(repeat.swallows);
            }
        }
    }

    TEST(DialogKeyRulesTests, AShortPressClosesAnyOtherDialog)
    {
        Rules rules{};
        rules.opened(false, true);
        EXPECT_FALSE(rules.down(press("Enter")).swallows) << "the button gets it";
        rules.closed();
        EXPECT_TRUE(rules.up("Enter").swallows);

        rules.opened(false, true);
        EXPECT_EQ(rules.down(press("Escape")).action, Action::CloseByEscape);
        rules.closed();
        EXPECT_TRUE(rules.up("Escape").swallows);
    }

    TEST(DialogKeyRulesTests, EscapeDoesNothingWithoutAButtonItStandsFor)
    {
        for (const bool mustHold : {false, true})
        {
            Rules rules{};
            rules.opened(mustHold, false);
            const auto reaction = rules.down(press("Escape"));
            EXPECT_EQ(reaction.action, Action::None);
            EXPECT_TRUE(reaction.swallows);
        }
    }

    TEST(DialogKeyRulesTests, OtherKeysGoOnAndEndTheHold)
    {
        Rules rules{};
        rules.opened(true, true);
        rules.down(press("Enter"));
        const auto tab = rules.down(press("Tab"));
        EXPECT_EQ(tab.action, Action::EndHold);
        EXPECT_FALSE(tab.swallows);
        EXPECT_EQ(rules.focusLost().action, Action::None);
    }

    TEST(DialogKeyRulesTests, NothingIsSwallowedWithoutADialog)
    {
        Rules rules{};
        for (auto const* const key : {"Enter", " ", "Escape", "a"})
        {
            EXPECT_FALSE(rules.down(press(key)).swallows);
            EXPECT_FALSE(rules.down(press(key, true)).swallows);
            EXPECT_FALSE(rules.up(key).swallows);
        }
    }
}
