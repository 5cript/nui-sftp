#pragma once

#ifndef _WIN32

#    include <ftp/support/virtual_machine.hpp>

#    include <fmt/format.h>
#    include <gtest/gtest.h>

#    include <sys/stat.h>
#    include <unistd.h>

#    include <chrono>
#    include <filesystem>
#    include <fstream>
#    include <iterator>
#    include <map>
#    include <string>
#    include <string_view>

extern std::filesystem::path temporaryRoot;

namespace FileTransferProtocol::Test
{
    /**
     * @brief How the VM is driven, with a small script in place of vm/run.sh.
     */
    class VirtualMachineTests : public ::testing::Test
    {
      protected:
        void SetUp() override
        {
            std::filesystem::create_directories(directory_);
        }

        std::filesystem::path script(std::string_view body) const
        {
            const auto file = directory_ / "run.sh";
            std::ofstream{file} << "#!/bin/bash\n" << body;
            std::filesystem::permissions(file, std::filesystem::perms::owner_all);
            return file;
        }

        auto start(std::string_view body, VirtualMachine::Limits limits = {}) const
        {
            return VirtualMachine::start(script(body), log_, limits);
        }

        std::string logContent() const
        {
            std::ifstream stream{log_};
            return {std::istreambuf_iterator<char>{stream}, {}};
        }

        /**
         * @brief It ends with its input and creates @p ended then.
         */
        static std::string scriptThatNeverAnswers(std::filesystem::path const& ended)
        {
            return fmt::format(
                "trap 'touch \"{}\"' EXIT\necho ready\nwhile read -r name; do :; done\n", ended.string()
            );
        }

      protected:
        const std::filesystem::path directory_ =
            temporaryRoot / ::testing::UnitTest::GetInstance()->current_test_info()->name();
        const std::filesystem::path log_ = directory_ / "logs" / "vm.log";
    };

    TEST_F(VirtualMachineTests, KnowsItsSitesAndMakesWorkspaces)
    {
        const auto machine = start(R"(
echo "$1" > "$(dirname "$0")/argument"
echo 'site default 127.0.0.1'
echo 'site limits 127.64.0.1'
echo ready
while read -r name; do printf 'noise\r\n\r\nworkspace %s 0\r\n' "$name"; done
)");
        ASSERT_TRUE(machine) << machine.error().message;
        EXPECT_EQ(
            (*machine)->sites(),
            (std::map<std::string, std::string>{{"default", "127.0.0.1"}, {"limits", "127.64.0.1"}})
        );
        for (auto const* const name : {"first", "second"})
        {
            const auto made = (*machine)->makeWorkspace(name);
            EXPECT_TRUE(made) << made.error();
        }
        std::string argument{};
        std::ifstream{directory_ / "argument"} >> argument;
        EXPECT_EQ(argument, "--for-tests");
        EXPECT_FALSE(std::filesystem::exists(log_)) << "a log without a problem";
    }

    TEST_F(VirtualMachineTests, IsGoneWithItsObject)
    {
        const auto ended = directory_ / "ended";
        {
            const auto machine = start(scriptThatNeverAnswers(ended));
            ASSERT_TRUE(machine) << machine.error().message;
            EXPECT_FALSE(std::filesystem::exists(ended));
        }
        EXPECT_TRUE(std::filesystem::exists(ended));
    }

    TEST_F(VirtualMachineTests, StatusTwoMeansThatThisMachineLacksSomething)
    {
        const auto machine = start("echo 'not available: no image, run this' >&2\nexit 2\n");
        ASSERT_FALSE(machine);
        EXPECT_TRUE(machine.error().unavailable);
        EXPECT_EQ(machine.error().message, "no image, run this");
    }

    TEST_F(VirtualMachineTests, AVmThatDoesNotComeUpLeavesItsLog)
    {
        const auto machine = start("echo 'error: it burns' >&2\nexit 1\n");
        ASSERT_FALSE(machine);
        EXPECT_FALSE(machine.error().unavailable);
        EXPECT_NE(machine.error().message.find(log_.generic_string()), std::string::npos) << machine.error().message;
        EXPECT_EQ(logContent(), "error: it burns\n");
    }

    TEST_F(VirtualMachineTests, AFailedWorkspaceAndAVmThatEndedAreErrors)
    {
        const auto machine = start("echo ready\nread -r name\necho \"workspace $name 1\"\nread -r name\n");
        ASSERT_TRUE(machine) << machine.error().message;
        for (auto const* const name : {"refused", "ends", "gone"})
        {
            const auto made = (*machine)->makeWorkspace(name);
            ASSERT_FALSE(made) << name;
            EXPECT_NE(made.error().find(log_.generic_string()), std::string::npos) << made.error();
        }
        EXPECT_EQ(logContent(), "ready\nworkspace refused 1\n");
    }

    TEST_F(VirtualMachineTests, AVmThatDoesNotAnswerIsEnded)
    {
        const auto ended = directory_ / "ended";
        const auto machine = start(scriptThatNeverAnswers(ended), {.workspace = std::chrono::milliseconds{200}});
        ASSERT_TRUE(machine) << machine.error().message;
        const auto hung = (*machine)->makeWorkspace("hung");
        ASSERT_FALSE(hung);
        EXPECT_NE(hung.error().find("did not answer in time"), std::string::npos) << hung.error();
        EXPECT_TRUE(std::filesystem::exists(ended));
        const auto next = (*machine)->makeWorkspace("next");
        ASSERT_FALSE(next);
        EXPECT_NE(next.error().find("The VM is gone"), std::string::npos) << next.error();
    }

    TEST_F(VirtualMachineTests, WritingToAVmThatEndedIsAnError)
    {
        // The script opens the pipe once nothing of it holds the channel any more.
        const auto closed = directory_ / "closed";
        ASSERT_EQ(::mkfifo(closed.c_str(), 0600), 0);
        const auto machine = start(fmt::format("echo ready\nexec 0<&- 1>&- 2>&-\n: > '{}'\n", closed.string()));
        ASSERT_TRUE(machine) << machine.error().message;
        const std::ifstream waitsForTheScript{closed};
        const auto made = (*machine)->makeWorkspace("gone");
        ASSERT_FALSE(made);
        EXPECT_NE(made.error().find("The VM is gone"), std::string::npos) << made.error();
    }

    TEST_F(VirtualMachineTests, RunsInAProcessGroupOfItsOwn)
    {
        const auto machine = start("echo \"site group $(ps -o pgid= -p $$ | tr -d ' ')\"\necho ready\nread -r name\n");
        ASSERT_TRUE(machine) << machine.error().message;
        EXPECT_NE((*machine)->sites().at("group"), std::to_string(::getpgrp()));
    }
}

#endif
