#pragma once

#ifndef _WIN32
#    include "error_log_capture.hpp"

#    include <backend/process/fork_pool.hpp>
#    include <backend/process/json_process_io.hpp>
#    include <persistence/state/termios.hpp>
#    include <roar/utility/base64.hpp>
#    include <version.hpp>

#    include <boost/asio/executor_work_guard.hpp>
#    include <fmt/format.h>
#    include <boost/asio/io_context.hpp>
#    include <gtest/gtest.h>
#    include <nlohmann/json.hpp>

#    include <chrono>
#    include <condition_variable>
#    include <cstdlib>
#    include <filesystem>
#    include <fstream>
#    include <functional>
#    include <iterator>
#    include <mutex>
#    include <optional>
#    include <string>
#    include <thread>
#    include <vector>

#    include <unistd.h>

extern std::filesystem::path programDirectory;
extern std::filesystem::path temporaryRoot;

namespace Test
{
    class ForkPoolTests : public ::testing::Test
    {
      protected:
        void SetUp() override
        {
            // The worker logs below %state_home2%, keep that inside the build directory.
            if (auto const* previous = std::getenv("XDG_STATE_HOME"))
                previousStateHome_ = previous;
            ::setenv("XDG_STATE_HOME", (temporaryRoot / "fork_pool_state").c_str(), 1);

            ioThread_ = std::thread{[this]()
                {
                    context_.run();
                }};
            pool_.start(
                context_.get_executor(),
                [this](nlohmann::json const& message)
                {
                    {
                        std::scoped_lock lock{mutex_};
                        messages_.push_back(message);
                    }
                    changed_.notify_all();
                }
            );
        }

        void TearDown() override
        {
            pool_.stop();
            workGuard_.reset();
            context_.stop();
            ioThread_.join();
            if (previousStateHome_)
                ::setenv("XDG_STATE_HOME", previousStateHome_->c_str(), 1);
            else
                ::unsetenv("XDG_STATE_HOME");
        }

        void spawn(
            std::string const& id,
            std::string const& exe,
            std::vector<std::string> const& args,
            nlohmann::json const& environment = {{"PATH", "/usr/bin:/bin"}}
        )
        {
            pool_.send({
                {"id", id},
                {"command", "spawn"},
                {"payload",
                    {
                        {"exe", exe},
                        {"args", args},
                        {"env", environment},
                        {"termios", Persistence::Termios::saneDefaults()},
                        {"responseId", id + "-open"},
                    }},
            });
        }

        std::optional<nlohmann::json> waitForMessage(
            std::function<bool(nlohmann::json const&)> const& predicate,
            std::chrono::seconds timeout = std::chrono::seconds{10}
        )
        {
            std::unique_lock lock{mutex_};
            std::optional<nlohmann::json> found;
            changed_.wait_for(
                lock,
                timeout,
                [&]()
                {
                    for (auto const& message : messages_)
                    {
                        if (predicate(message))
                        {
                            found = message;
                            return true;
                        }
                    }
                    return false;
                }
            );
            return found;
        }

        std::optional<nlohmann::json> waitForType(std::string const& id, std::string const& type)
        {
            return waitForMessage(
                [&](nlohmann::json const& message)
                {
                    return message.value("id", "") == id && message.value("type", "") == type;
                }
            );
        }

        std::string collectedOutput(std::string const& id)
        {
            std::scoped_lock lock{mutex_};
            std::string output;
            for (auto const& message : messages_)
            {
                if (message.value("id", "") == id && message.value("type", "") == "stdout")
                    output += Roar::base64Decode(message["data"].get<std::string>());
            }
            return output;
        }

        bool waitForOutput(std::string const& id, std::string const& needle)
        {
            return waitForMessage(
                [&](nlohmann::json const&)
                {
                    std::string output;
                    for (auto const& message : messages_)
                    {
                        if (message.value("id", "") == id && message.value("type", "") == "stdout")
                            output += Roar::base64Decode(message["data"].get<std::string>());
                    }
                    return output.find(needle) != std::string::npos;
                }
            ).has_value();
        }

        /**
         * @brief The logs of the worker, rotated ones too. Their names may hold the version.
         */
        static std::string workerLogs()
        {
            std::string text{};
            for (
                auto const& entry :
                std::filesystem::directory_iterator{temporaryRoot / "fork_pool_state" / "nui-sftp" / "logs"}
            )
            {
                if (!entry.path().filename().string().starts_with("worker"))
                    continue;
                std::ifstream file{entry.path()};
                text.append(std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{});
            }
            return text;
        }

        boost::asio::io_context context_{};
        boost::asio::executor_work_guard<boost::asio::io_context::executor_type> workGuard_{
            boost::asio::make_work_guard(context_)
        };
        std::thread ioThread_{};
        ForkPool pool_{};
        std::mutex mutex_{};
        std::condition_variable changed_{};
        std::vector<nlohmann::json> messages_{};
        std::optional<std::string> previousStateHome_{};
    };

    TEST_F(ForkPoolTests, SpawnedProcessReportsOutputAndExitCode)
    {
        spawn("exit", "/bin/sh", {"-c", "printf ready; exit 3"});

        ASSERT_TRUE(waitForType("exit", "open").has_value());
        const auto exit = waitForType("exit", "exit");
        ASSERT_TRUE(exit.has_value());
        EXPECT_EQ((*exit)["code"].get<int>(), 3);
        EXPECT_NE(collectedOutput("exit").find("ready"), std::string::npos);
    }

    TEST_F(ForkPoolTests, StdinReachesTheProcessThroughThePty)
    {
        spawn("cat", "/bin/cat", {});
        ASSERT_TRUE(waitForType("cat", "open").has_value());

        pool_.send({
            {"id", "cat"},
            {"command", "stdin"},
            {"payload", {{"data", Roar::base64Encode(std::string{"marker\n"})}}},
        });
        EXPECT_TRUE(waitForOutput("cat", "marker"));

        pool_.send({{"id", "cat"}, {"command", "kill"}});
        EXPECT_TRUE(waitForType("cat", "exit").has_value());
    }

    TEST_F(ForkPoolTests, StdinLargerThanThePtyBufferArrivesCompletely)
    {
        spawn("paste", "/bin/cat", {});
        ASSERT_TRUE(waitForType("paste", "open").has_value());

        // A macOS pty takes about 1 KiB at a time, the rest has to wait instead of being dropped.
        std::string paste;
        for (int line = 0; line < 200; ++line)
            paste += fmt::format("line-{:03}-{}\n", line, std::string(90, 'x'));
        pool_.send({
            {"id", "paste"},
            {"command", "stdin"},
            {"payload", {{"data", Roar::base64Encode(paste)}}},
        });
        EXPECT_TRUE(waitForOutput("paste", "line-199-"));

        pool_.send({{"id", "paste"}, {"command", "kill"}});
        EXPECT_TRUE(waitForType("paste", "exit").has_value());
    }

    TEST_F(ForkPoolTests, ListProcessesFindsTheProcessOnItsTerminal)
    {
        spawn("sleeper", "/bin/sh", {"-c", "printf started; exec sleep 30"});
        ASSERT_TRUE(waitForType("sleeper", "open").has_value());
        ASSERT_TRUE(waitForOutput("sleeper", "started"));

        // "started" arrives before the exec, so ask until the terminal shows sleep.
        std::optional<nlohmann::json> list;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
        for (int attempt = 0; std::chrono::steady_clock::now() < deadline; ++attempt)
        {
            const auto responseId = fmt::format("sleeper-list-{}", attempt);
            pool_.send({
                {"id", "sleeper"},
                {"command", "listProcesses"},
                {"payload", {{"responseId", responseId}}},
            });
            list = waitForMessage(
                [&](nlohmann::json const& message)
                {
                    return message.value("responseId", "") == responseId;
                }
            );
            ASSERT_TRUE(list.has_value());
            ASSERT_TRUE(list->contains("procs")) << list->dump();
            if (!(*list)["procs"].empty() &&
                (*list)["procs"].front()["cmdline"].get<std::string>().find("sleep") != std::string::npos)
                break;
            std::this_thread::sleep_for(std::chrono::milliseconds{20});
        }
        ASSERT_FALSE((*list)["procs"].empty()) << list->dump();
        EXPECT_NE((*list)["procs"].front()["cmdline"].get<std::string>().find("sleep"), std::string::npos)
            << list->dump();

        pool_.send({{"id", "sleeper"}, {"command", "kill"}});
        EXPECT_TRUE(waitForType("sleeper", "exit").has_value());
    }

    TEST_F(ForkPoolTests, TheLogOfTheWorkerNamesTheVersion)
    {
        spawn("logged", "/bin/sh", {"-c", "exit 0"});
        ASSERT_TRUE(waitForType("logged", "exit").has_value());

        const std::string version{VERSION};
        EXPECT_TRUE(
            std::filesystem::exists(
                temporaryRoot / "fork_pool_state" / "nui-sftp" / "logs" /
                fmt::format("worker-{}.log", version.substr(0, version.find('-')))
            )
        );
    }

    TEST_F(ForkPoolTests, ResizeDoesNotDisturbTheProcess)
    {
        spawn("size", "/bin/sh", {"-c", "read line; stty size"});
        ASSERT_TRUE(waitForType("size", "open").has_value());

        pool_.send({{"id", "size"}, {"command", "resize"}, {"payload", {{"cols", 123}, {"rows", 45}}}});
        pool_.send({
            {"id", "size"},
            {"command", "stdin"},
            {"payload", {{"data", Roar::base64Encode(std::string{"go\n"})}}},
        });
        EXPECT_TRUE(waitForOutput("size", "45 123"));
        EXPECT_TRUE(waitForType("size", "exit").has_value());
    }

    TEST_F(ForkPoolTests, NeitherLogShowsTheEnvironmentTheArgumentsOrTheTypedInput)
    {
        // Lengths divisible by 3, so their Base64 is a prefix of that of any text they start.
        const std::string environmentSecret{"environment-secret"};
        const std::string argumentSecret{"argument-secret"};
        const std::string typedSecret{"typed-secret"};
        const LogCapture log{spdlog::level::trace};

        spawn(
            "secrets",
            "/bin/sh",
            {"-c", "cat; :", argumentSecret},
            {{"PATH", "/usr/bin:/bin"}, {"TOKEN", environmentSecret}}
        );
        ASSERT_TRUE(waitForType("secrets", "open").has_value());
        pool_.send({
            {"id", "secrets"},
            {"command", "stdin"},
            {"payload", {{"data", Roar::base64Encode(typedSecret + "\n")}}},
        });
        ASSERT_TRUE(waitForOutput("secrets", typedSecret));
        // Nothing logs anymore once the pool stopped, only then the capture may end.
        pool_.stop();

        const auto worker = workerLogs();
        // Both logs recorded something at all.
        EXPECT_GE(log.mentioning(""), 1u);
        EXPECT_NE(worker.find("spawn id='secrets'"), std::string::npos);
        for (auto const& secret : {environmentSecret, argumentSecret, typedSecret})
        {
            for (auto const& text : {secret, Roar::base64Encode(secret)})
            {
                EXPECT_EQ(log.mentioning(text), 0u) << text;
                EXPECT_EQ(worker.find(text), std::string::npos) << text;
            }
        }
    }

    TEST_F(ForkPoolTests, AMessageThatIsNotUtf8ThrowsToTheSender)
    {
        EXPECT_THROW(
            pool_.send({{"id", "latin"}, {"command", "spawn"}, {"payload", {{"env", {{"NAME", "\xFC"}}}}}}),
            nlohmann::json::exception
        );
    }

    /**
     * @brief The error a reader reports for @p bytes on its pipe.
     */
    inline std::string framingErrorOf(std::string const& bytes)
    {
        int descriptors[2]{-1, -1};
        if (::pipe(descriptors) != 0)
            return "no pipe";
        const auto written = ::write(descriptors[1], bytes.data(), bytes.size());
        ::close(descriptors[1]);

        std::string error{};
        FdJsonIo reader{descriptors[0], -1};
        reader.readAvailable(
            [&error](FdJsonIo::ResultType const& result)
            {
                error = result ? "no error" : result.error();
            }
        );
        ::close(descriptors[0]);
        return written == static_cast<ssize_t>(bytes.size()) ? error : "short write";
    }

    TEST(JsonFramingTests, ABrokenBodyIsReportedWithoutItsText)
    {
        const std::string body{R"({"env": typed-secret})"};
        std::string size(4u, '\0');
        JsonFraming::writeU32LE(size.data(), static_cast<std::uint32_t>(body.size()));

        const auto error = framingErrorOf(std::string{JsonFraming::MAGIC} + size + body);

        EXPECT_EQ(error, "JSON parse error at byte 10 of 21");
    }

    TEST(JsonFramingTests, ABrokenHeaderIsLoggedWithoutItsText)
    {
        const LogCapture log{spdlog::level::trace};

        EXPECT_EQ(framingErrorOf("typed-secret and more text"), "Invalid frame header");

        EXPECT_EQ(log.mentioning("Invalid frame header"), 1u);
        EXPECT_EQ(log.mentioning("typed-secret"), 0u);
    }
}
#endif
