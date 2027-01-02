#pragma once

#include <frontend/app_demo/demo_data.hpp>
#include <frontend/app_demo/shell.hpp>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <string>

namespace NuiSftpPage::AppDemo::Test
{
    class ShellTest : public ::testing::Test
    {
      protected:
        static constexpr std::int64_t now = 1'798'800'000;

        FileTree files_{remoteFiles(now)};
        Shell shell_{
            files_,
            {.user = remoteUser, .host = remoteHost, .home = remoteHome},
            []()
            {
                return now;
            },
        };

        std::string run(std::string const& line)
        {
            return shell_.input(line + "\r");
        }
    };

    using ::testing::EndsWith;
    using ::testing::HasSubstr;
    using ::testing::Not;

    TEST_F(ShellTest, StartsInTheHomeDirectoryWithAPrompt)
    {
        EXPECT_THAT(shell_.start(), HasSubstr("demo@example.com"));
        EXPECT_THAT(run("pwd"), HasSubstr("/home/demo\r\n"));
    }

    TEST_F(ShellTest, TheIntegrationLineOfTheAppShowsNothing)
    {
        EXPECT_EQ(shell_.input(" [ -n \"$BASH_VERSION$ZSH_VERSION\" ] && eval 'something'\r"), "");
    }

    TEST_F(ShellTest, CommandsAreReportedForTheCommandHistory)
    {
        std::string reported{};
        shell_.onCommand = [&reported](std::string const& line)
        {
            reported = line;
        };
        EXPECT_THAT(run("uptime"), HasSubstr("\x1b]633;E; uptime\a"));
        EXPECT_EQ(reported, "uptime");
    }

    TEST_F(ShellTest, FoldersAreChangedAndListed)
    {
        run("cd /var/www/website");
        const auto listing = run("ls -la");
        EXPECT_THAT(listing, HasSubstr("index.html"));
        EXPECT_THAT(listing, HasSubstr("drwxr-xr-x"));
        EXPECT_THAT(run("cd missing"), HasSubstr("No such file or directory"));
    }

    TEST_F(ShellTest, PipesAndRedirectionsWork)
    {
        run("cd /var/www/website");
        run("grep title index.html > /tmp/title");
        EXPECT_THAT(run("cat /tmp/title"), HasSubstr("<title>Example Studio</title>"));
        EXPECT_THAT(run("cat /var/log/nginx/access.log | grep zip | wc -l"), HasSubstr("10\r\n"));
    }

    TEST_F(ShellTest, DiskUsageCountsWholeBlocks)
    {
        run("cd /var/www/website");
        EXPECT_THAT(run("du -sh index.html"), HasSubstr("4.0K\tindex.html"));
        // A block for the folder and one for its style sheet.
        EXPECT_THAT(run("du -sh css"), HasSubstr("8.0K\tcss"));
    }

    TEST_F(ShellTest, IsBusyWhileALineIsBegunOrAProgramRuns)
    {
        EXPECT_FALSE(shell_.isBusy());
        shell_.input("ls");
        EXPECT_TRUE(shell_.isBusy());
        shell_.input("\r");
        EXPECT_FALSE(shell_.isBusy());
        run("tail -f /var/log/nginx/access.log");
        EXPECT_TRUE(shell_.isBusy());
        shell_.input("\x03");
        EXPECT_FALSE(shell_.isBusy());
    }

    TEST_F(ShellTest, UnknownCommandsAreRefused)
    {
        EXPECT_THAT(run("vim index.html"), HasSubstr("bash: vim: command not found"));
    }

    TEST_F(ShellTest, AFailedCommandStopsAnAndChain)
    {
        EXPECT_THAT(run("cd missing && echo after"), Not(HasSubstr("directory\r\nafter")));
        EXPECT_THAT(run("cd missing; echo after"), HasSubstr("directory\r\nafter"));
    }

    TEST_F(ShellTest, TabCompletesPathsAndCommands)
    {
        EXPECT_EQ(shell_.input("cd /var/www/web\t"), "cd /var/www/website/");
        shell_.input("\x03");
        EXPECT_EQ(shell_.input("upti\t"), "uptime ");
    }

    TEST_F(ShellTest, TheArrowUpBringsTheLastLineBack)
    {
        run("uptime");
        EXPECT_THAT(shell_.input("\x1b[A"), EndsWith("uptime"));
    }

    TEST_F(ShellTest, EditingInTheMiddleOfALineKeepsTheRest)
    {
        shell_.input("echo ac");
        shell_.input("\x1b[D");
        shell_.input("b");
        EXPECT_THAT(shell_.input("\r"), HasSubstr("abc\r\n"));
    }

    TEST_F(ShellTest, AFollowedLogGoesOnUntilItIsInterrupted)
    {
        using namespace std::chrono_literals;
        run("tail -f /var/log/nginx/access.log");
        EXPECT_THAT(shell_.advance(2s), HasSubstr("HTTP/2.0"));
        EXPECT_THAT(shell_.input("\x03"), HasSubstr("^C"));
        EXPECT_EQ(shell_.advance(2s), "");
    }
}
