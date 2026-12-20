#pragma once

#include <backend/process/environment.hpp>
#include <backend/process/process.hpp>
#ifdef _WIN32
#    include <backend/pty/windows/conpty.hpp>
#endif

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <fmt/format.h>
#include <gtest/gtest.h>

#ifdef _WIN32
#    include <windows.h>
#else
#    include <signal.h>
#endif

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <filesystem>
#include <future>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

extern std::filesystem::path temporaryRoot;

namespace Test
{
    class ProcessTests : public ::testing::Test
    {
      protected:
        void TearDown() override
        {
            work_.reset();
            context_.stop();
            runner_.join();
        }

        /**
         * @brief Waits until @p done holds for what was read, at most 10 seconds.
         */
        template <typename PredicateT>
        bool waitFor(PredicateT done)
        {
            std::unique_lock lock{mutex_};
            return changed_.wait_for(
                lock,
                std::chrono::seconds{10},
                [&]()
                {
                    return done();
                }
            );
        }

        /**
         * @brief Waits until @p process ended by itself, at most 10 seconds. exitSync on a running child asks it to
         *        end with SIGTERM, so a child about to exit on its own would report that signal instead of its code.
         */
        static bool waitForExit(Process const& process)
        {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
            while (process.running())
            {
                if (std::chrono::steady_clock::now() >= deadline)
                    return false;
                std::this_thread::sleep_for(std::chrono::milliseconds{5});
            }
            return true;
        }

        /**
         * @brief Whether the process with @p pid is gone: ended and reaped. Windows ends a terminated process
         *        asynchronously, there it may take up to 5 seconds.
         */
        static bool processGone(boost::process::v2::pid_type pid)
        {
#ifdef _WIN32
            HANDLE const handle = OpenProcess(SYNCHRONIZE, FALSE, pid);
            if (handle == nullptr)
                return true;
            const auto waited = WaitForSingleObject(handle, 5000u);
            CloseHandle(handle);
            return waited == WAIT_OBJECT_0;
#else
            return ::kill(pid, 0) == -1 && errno == ESRCH;
#endif
        }

        /**
         * @brief Returns once the handlers that ran before are done. A read handler holds the process while it runs, a
         *        reset() meanwhile would leave the destruction to the runner thread.
         */
        void flushHandlers()
        {
            std::promise<void> flushed;
            boost::asio::post(
                context_,
                [&flushed]()
                {
                    flushed.set_value();
                }
            );
            flushed.get_future().wait();
        }

#ifdef _WIN32
        /**
         * @brief Starts @p arguments of cmd.exe on @p console.
         */
        std::shared_ptr<Process> spawnInConsole(
            ConPTY::PseudoConsole& console,
            std::vector<std::string> const& arguments,
            std::chrono::seconds exitTimeout
        )
        {
            namespace bp2 = boost::process::v2;
            auto launcher = std::make_shared<bp2::windows::default_launcher>();
            if (!console.prepareProcessLauncher(*launcher))
                return nullptr;

            auto process = std::make_shared<Process>(context_.get_executor(), [](){});
            Environment environment{};
            environment.loadFromCurrent();
            process->spawn(
                "cmd.exe",
                arguments,
                environment,
                exitTimeout,
                [launcher](
                    auto executor, auto const& executable, auto const& launchArguments, auto const& launchEnvironment
                )
                {
                    return std::make_unique<bp2::process>(
                        (*launcher)(executor, executable, launchArguments, bp2::process_environment{launchEnvironment})
                    );
                }
            );
            console.closeOtherPipeEnd();
            return process;
        }

        /**
         * @brief Waits until the reader of output_ stopped at @p limit: @p acknowledged trails it by at least the limit
         *        and nothing arrives for a while. Also returns, with false, once output_ holds @p end.
         *
         * The reader gives no sign of its stop, so the quiet period only decides when a test acknowledges. Whether the
         * limit holds is checked on the output itself.
         */
        bool waitForStopAtLimit(std::size_t acknowledged, std::size_t limit, std::string_view end = {})
        {
            const auto reachedLimit = waitFor(
                [&]()
                {
                    return output_.size() - acknowledged >= limit ||
                        (!end.empty() && output_.find(end) != std::string::npos);
                }
            );
            if (!reachedLimit || (!end.empty() && outputContains(end)))
                return false;
            const auto stoppedAt = outputSize();
            std::this_thread::sleep_for(std::chrono::milliseconds{300});
            return outputSize() == stoppedAt;
        }

        std::size_t outputSize()
        {
            std::scoped_lock lock{mutex_};
            return output_.size();
        }

        bool outputContains(std::string_view text)
        {
            std::scoped_lock lock{mutex_};
            return output_.find(text) != std::string::npos;
        }
#endif

        bool append(std::string& target, std::string_view data)
        {
            {
                std::scoped_lock lock{mutex_};
                target.append(data);
            }
            changed_.notify_all();
            return true;
        }

        boost::asio::io_context context_{};
        boost::asio::executor_work_guard<boost::asio::io_context::executor_type> work_{context_.get_executor()};
        std::thread runner_{[this]()
                            {
                                context_.run();
                            }};
        std::mutex mutex_{};
        std::condition_variable changed_{};
        std::string output_{};
        std::string errors_{};
    };

#ifndef _WIN32
    TEST_F(ProcessTests, ChildWithoutLauncherTalksThroughThePipes)
    {
        auto process = std::make_shared<Process>(context_.get_executor(), []() {});
        Environment environment{};
        environment.loadFromCurrent();
        process->spawn("sh", {"-c", "read line; echo \"got $line\"; echo oops >&2"}, environment);
        process->startReading(
            [this](std::string_view data)
            {
                return append(output_, data);
            },
            [this](std::string_view data)
            {
                return append(errors_, data);
            }
        );
        process->write("hello\n");

        EXPECT_TRUE(waitFor(
            [this]()
            {
                return output_.find("got hello\n") != std::string::npos && errors_.find("oops\n") != std::string::npos;
            }
        )) << "stdout: '" << output_ << "', stderr: '" << errors_ << "'";
        ASSERT_TRUE(waitForExit(*process));
        EXPECT_EQ(process->exitSync(std::chrono::seconds{5}), 0);
    }

    TEST_F(ProcessTests, DestroyingTheProcessAsksTheChildToExitAndReturnsOnceItEnded)
    {
        const auto marker = temporaryRoot / "process_exit_request_marker";
        std::filesystem::remove(marker);
        const auto exitTimeout = std::chrono::seconds{30};

        auto process = std::make_shared<Process>(context_.get_executor(), []() {});
        Environment environment{};
        environment.loadFromCurrent();
        process->spawn(
            "sh",
            {"-c",
                fmt::format(
                    "trap 'touch \"{}\"; exit 0' TERM; echo ready; while :; do sleep 0.05; done", marker.string()
                )},
            environment,
            exitTimeout
        );
        process->startReading(
            [this](std::string_view data)
            {
                return append(output_, data);
            },
            [this](std::string_view data)
            {
                return append(errors_, data);
            }
        );
        ASSERT_TRUE(waitFor(
            [this]()
            {
                return output_.find("ready\n") != std::string::npos;
            }
        )) << "stdout: '" << output_ << "', stderr: '" << errors_ << "'";
        const auto pid = process->pid();
        flushHandlers();

        const auto destroyed = std::chrono::steady_clock::now();
        process.reset();

        EXPECT_LT(std::chrono::steady_clock::now() - destroyed, exitTimeout);
        EXPECT_TRUE(std::filesystem::exists(marker));
        EXPECT_TRUE(processGone(pid));
    }
#endif

    TEST_F(ProcessTests, DestroyingTheProcessTerminatesAChildIgnoringTheExitRequestAfterTheTimeout)
    {
        const auto exitTimeout = std::chrono::seconds{1};

        auto process = std::make_shared<Process>(context_.get_executor(), []() {});
        Environment environment{};
        environment.loadFromCurrent();
#ifdef _WIN32
        process->spawn("ping", {"-n", "60", "127.0.0.1"}, environment, exitTimeout);
        const std::string readyText = "127.0.0.1";
#else
        process->spawn("sh", {"-c", "trap '' TERM; echo ready; exec sleep 60"}, environment, exitTimeout);
        const std::string readyText = "ready\n";
#endif
        process->startReading(
            [this](std::string_view data)
            {
                return append(output_, data);
            },
            [this](std::string_view data)
            {
                return append(errors_, data);
            }
        );
        ASSERT_TRUE(waitFor(
            [this, &readyText]()
            {
                return output_.find(readyText) != std::string::npos;
            }
        )) << "stdout: '" << output_ << "', stderr: '" << errors_ << "'";
        const auto pid = process->pid();
        flushHandlers();

        const auto destroyed = std::chrono::steady_clock::now();
        process.reset();

        EXPECT_GE(std::chrono::steady_clock::now() - destroyed, exitTimeout);
        EXPECT_TRUE(processGone(pid));
    }

    TEST_F(ProcessTests, DestroyingTheProcessEndsTheInputOfAChildReadingIt)
    {
        const auto exitTimeout = std::chrono::seconds{30};

        auto process = std::make_shared<Process>(context_.get_executor(), []() {});
        Environment environment{};
        environment.loadFromCurrent();
#ifdef _WIN32
        process->spawn("cmd.exe", {}, environment, exitTimeout);
        const std::string readyText = ">";
#else
        process->spawn("sh", {"-c", "trap '' TERM; echo ready; exec cat"}, environment, exitTimeout);
        const std::string readyText = "ready\n";
#endif
        process->startReading(
            [this](std::string_view data)
            {
                return append(output_, data);
            },
            [this](std::string_view data)
            {
                return append(errors_, data);
            }
        );
        ASSERT_TRUE(waitFor(
            [this, &readyText]()
            {
                return output_.find(readyText) != std::string::npos;
            }
        )) << "stdout: '" << output_ << "', stderr: '" << errors_ << "'";
        const auto pid = process->pid();
        flushHandlers();

        const auto destroyed = std::chrono::steady_clock::now();
        process.reset();

        EXPECT_LT(std::chrono::steady_clock::now() - destroyed, exitTimeout);
        EXPECT_TRUE(processGone(pid));
    }

#ifdef _WIN32
    TEST_F(ProcessTests, ClosingThePseudoConsoleEndsItsShellWithoutTheExitTimeout)
    {
        const auto exitTimeout = std::chrono::seconds{30};

        auto console = ConPTY::createPseudoConsole();
        auto process = spawnInConsole(console, {}, exitTimeout);
        ASSERT_TRUE(process);
        console.startReading(
            [this](std::string_view data)
            {
                append(output_, data);
            },
            {}
        );
        ASSERT_TRUE(waitFor(
            [this]()
            {
                return output_.find('>') != std::string::npos;
            }
        )) << "output: '" << output_ << "'";
        const auto pid = process->pid();

        const auto closed = std::chrono::steady_clock::now();
        console.close();
        process.reset();

        EXPECT_LT(std::chrono::steady_clock::now() - closed, exitTimeout);
        EXPECT_TRUE(processGone(pid));
    }

    TEST_F(ProcessTests, PseudoConsoleOutputBeyondTheUnacknowledgedLimitWaitsForAnAcknowledgement)
    {
        constexpr std::size_t limit = 8u * 1024u;
        // What the reader takes from the pipe in one read, it may pass the limit by less than that.
        constexpr std::size_t readSize = 4096u;

        // Both guarded by mutex_, written by this thread only. Declared before the console, whose destruction stops
        // the reader that uses them.
        std::size_t acknowledged = 0u;
        std::size_t largestUnacknowledged = 0u;
        auto console = ConPTY::createPseudoConsole();
        auto process = spawnInConsole(
            console, {"/c", "(for /L %i in (1,1,2000) do @echo %i) & echo nui-done"}, std::chrono::seconds{30}
        );
        ASSERT_TRUE(process);
        console.startReading(
            [&](std::string_view data)
            {
                {
                    std::scoped_lock lock{mutex_};
                    output_.append(data);
                    largestUnacknowledged = std::max(largestUnacknowledged, output_.size() - acknowledged);
                }
                changed_.notify_all();
            },
            {},
            limit
        );

        int pauses = 0;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{60};
        // Reaching the end after the pauses shows that each acknowledgement let the reader go on.
        while (!outputContains("nui-done"))
        {
            ASSERT_LT(std::chrono::steady_clock::now(), deadline) << "output so far: " << outputSize();
            if (!waitForStopAtLimit(acknowledged, limit, "nui-done"))
                continue;
            ++pauses;
            std::size_t newlyAcknowledged = 0u;
            {
                std::scoped_lock lock{mutex_};
                newlyAcknowledged = output_.size() - std::exchange(acknowledged, output_.size());
            }
            console.acknowledgeOutput(newlyAcknowledged);
        }

        EXPECT_GT(pauses, 0);
        // Checked before the console closes: a closing console reads past the limit.
        std::scoped_lock lock{mutex_};
        EXPECT_LT(largestUnacknowledged, limit + readSize);
    }

    TEST_F(ProcessTests, ClosingAPseudoConsoleWhoseReaderStoppedAtTheLimitEndsItsShellWithoutTheExitTimeout)
    {
        constexpr std::size_t limit = 8u * 1024u;
        const auto exitTimeout = std::chrono::seconds{10};

        auto console = ConPTY::createPseudoConsole();
        auto process = spawnInConsole(console, {"/c", "for /L %i in (0,0,1) do @echo flooding"}, exitTimeout);
        ASSERT_TRUE(process);
        console.startReading(
            [this](std::string_view data)
            {
                append(output_, data);
            },
            {},
            limit
        );
        ASSERT_TRUE(waitForStopAtLimit(0u, limit)) << "output: " << outputSize();
        const auto pid = process->pid();

        const auto closed = std::chrono::steady_clock::now();
        auto closing = std::async(
            std::launch::async,
            [&console]()
            {
                console.close();
            }
        );
        EXPECT_EQ(closing.wait_for(exitTimeout), std::future_status::ready)
            << "the close waited for output the reader did not take";
        // Lets a hanging close end, so a failure does not hang the test run.
        while (closing.wait_for(std::chrono::milliseconds{10}) != std::future_status::ready)
            console.acknowledgeOutput(std::numeric_limits<std::size_t>::max());
        // A shell whose output nobody reads ends only when the exit timeout kills it.
        process.reset();

        EXPECT_LT(std::chrono::steady_clock::now() - closed, exitTimeout);
        EXPECT_TRUE(processGone(pid));
    }

    TEST_F(ProcessTests, FinishingTheReadingOfAnEndedShellPassesOnTheOutputHeldAtTheLimit)
    {
        constexpr std::size_t limit = 8u * 1024u;

        // Set by the reader, declared before the console whose destruction stops it.
        std::promise<bool> finished;
        auto console = ConPTY::createPseudoConsole();
        // About 9 KB: past the limit, and the rest fits into the pipe, so the shell can end. A shell with more output
        // blocks in its writes until the reader goes on.
        auto process = spawnInConsole(
            console, {"/c", "(for /L %i in (1,1,1700) do @echo %i) & echo nui-done"}, std::chrono::seconds{30}
        );
        ASSERT_TRUE(process);
        console.startReading(
            [this](std::string_view data)
            {
                append(output_, data);
            },
            {},
            limit
        );
        ASSERT_TRUE(waitForExit(*process)) << "output: " << outputSize();
        ASSERT_FALSE(outputContains("nui-done")) << "the shell ended below the limit";

        ASSERT_TRUE(console.closeAndFinishReading(
            [this, &finished]()
            {
                finished.set_value(outputContains("nui-done"));
            }
        ));
        auto passedOnEverything = finished.get_future();
        ASSERT_EQ(passedOnEverything.wait_for(std::chrono::seconds{10}), std::future_status::ready);
        EXPECT_TRUE(passedOnEverything.get()) << "output: " << outputSize();
    }
#endif
}
