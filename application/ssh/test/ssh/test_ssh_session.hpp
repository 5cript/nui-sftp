#pragma once

#include "common_fixture.hpp"
#include <ssh/session.hpp>
#include <ssh/sftp_session.hpp>
#include <paths/native.hpp>
#include <nui/utility/scope_exit.hpp>

#include <fmt/format.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <future>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

extern std::filesystem::path programDirectory;
extern std::filesystem::path temporaryRoot;

using namespace std::chrono_literals;
using namespace std::string_literals;

namespace SecureShell::Test
{
    class SshSessionTests : public CommonFixture
    {
        void TearDown() override
        {
            if (std::filesystem::exists(isolateDirectory_.path() / "log.txt"))
            {
                std::filesystem::rename(
                    isolateDirectory_.path() / "log.txt",
                    temporaryRoot /
                        ("log_"s + ::testing::UnitTest::GetInstance()->current_test_info()->test_case_name() + "_"s +
                            ::testing::UnitTest::GetInstance()->current_test_info()->name() + ".txt")
                );
            }
        }
    };

    TEST_F(SshSessionTests, CanCreateSshSession)
    {
        SecureShell::Session client{[]() {}};
    }

    TEST_F(SshSessionTests, CanConnectToSshServer)
    {
        auto [result, processThread] = createSshServer();
        ASSERT_TRUE(result);
        auto joiner = Nui::ScopeExit{[&]() noexcept
            {
                if (processThread.joinable())
                    processThread.join();
            }};

        auto expectedSession = makePasswordTestSession(result->port);

        ASSERT_TRUE(expectedSession.has_value());
        auto session = std::move(expectedSession).value();
        session->start();

        auto expectedChannel = session->createPtyChannel({}).get();
        ASSERT_TRUE(expectedChannel.has_value());
        auto channel = expectedChannel.value().lock();

        std::promise<void> awaiter{};
        channelStartReading(channel, awaiter);

        channel->write("exit");
        channel->write("\r");
        ASSERT_EQ(awaiter.get_future().wait_for(5s), std::future_status::ready);

        channel->close();

        EXPECT_EQ(result->killed, false);
        EXPECT_EQ(result->code, 0);
    }

    TEST_F(SshSessionTests, CanConnectToSshServerAndDestructWithoutCrash)
    {
        auto [result, processThread] = createSshServer();
        ASSERT_TRUE(result);
        auto joiner = Nui::ScopeExit{[&]() noexcept
            {
                result->command("exit");
                if (processThread.joinable())
                    processThread.join();
            }};

        auto sessionScope = [this, &result]()
        {
            auto expectedSession = makePasswordTestSession(result->port);

            ASSERT_TRUE(expectedSession.has_value());
            auto session = std::move(expectedSession).value();
            session->start();
        };

        ASSERT_NO_FATAL_FAILURE(sessionScope());
    }

    TEST_F(SshSessionTests, CanConnectToSshServerCreateChannelAndDestructWithoutCrash)
    {
        auto [result, processThread] = createSshServer();
        ASSERT_TRUE(result);
        auto joiner = Nui::ScopeExit{[&]() noexcept
            {
                result->command("exit");
                if (processThread.joinable())
                    processThread.join();
            }};

        auto sessionScope = [this, &result]()
        {
            auto expectedSession = makePasswordTestSession(result->port);

            ASSERT_TRUE(expectedSession.has_value());
            auto session = std::move(expectedSession).value();
            session->start();

            auto expectedChannel = session->createPtyChannel({}).get();
            ASSERT_TRUE(expectedChannel.has_value());
            auto channel = expectedChannel.value().lock();
        };

        ASSERT_NO_FATAL_FAILURE(sessionScope());
    }

    TEST_F(SshSessionTests, CanOpenMultipleChannels)
    {
        auto [result, processThread] = createSshServer();
        ASSERT_TRUE(result);
        auto joiner = Nui::ScopeExit{[&]() noexcept
            {
                result->command("exit");
                if (processThread.joinable())
                    processThread.join();
            }};

        auto expectedSession = makePasswordTestSession(result->port);

        ASSERT_TRUE(expectedSession.has_value());
        auto session = std::move(expectedSession).value();
        session->start();

        auto expectedChannel1 = session->createPtyChannel({}).get();
        ASSERT_TRUE(expectedChannel1.has_value());
        auto channel1 = expectedChannel1.value().lock();

        auto expectedChannel2 = session->createPtyChannel({}).get();
        ASSERT_TRUE(expectedChannel2.has_value()) << expectedChannel2.error();
        auto channel2 = expectedChannel2.value().lock();

        std::string channel1Output{};
        std::string channel2Output{};

        std::promise<void> awaiter1{};
        bool awaiter1Set = false;
        channelStartReading(
            channel1,
            [&channel1Output, &awaiter1, &awaiter1Set](std::string const& output)
            {
                channel1Output += output;
                if (!awaiter1Set && channel1Output.find("bashrc") != std::string::npos)
                {
                    awaiter1Set = true;
                    awaiter1.set_value();
                }
            }
        );

        std::promise<void> awaiter2{};
        bool awaiter2Set = false;
        channelStartReading(
            channel2,
            [&channel2Output, &awaiter2, &awaiter2Set](std::string const& output)
            {
                channel2Output += output;
                if (!awaiter2Set && channel2Output.find("bashrc") != std::string::npos)
                {
                    awaiter2Set = true;
                    awaiter2.set_value();
                }
            }
        );

        channel1->write("ls -lah");
        channel1->write("\r");

        channel2->write("ls -lah");
        channel2->write("\r");

        ASSERT_EQ(awaiter1.get_future().wait_for(5s), std::future_status::ready);
        ASSERT_EQ(awaiter2.get_future().wait_for(5s), std::future_status::ready);

        channel1->close();
        channel2->close();

        EXPECT_GT(channel1Output.size(), 0);
        EXPECT_GT(channel2Output.size(), 0);

        EXPECT_NE(channel1Output, channel2Output);

        EXPECT_EQ(result->killed, false);
        EXPECT_EQ(result->code, 0);
    }

    TEST_F(SshSessionTests, ConnectFailsWithWrongCredentials)
    {
        auto [result, processThread] = createSshServer();
        ASSERT_TRUE(result);
        auto joiner = Nui::ScopeExit{[&]() noexcept
            {
                result->command("exit");
                if (processThread.joinable())
                    processThread.join();
            }};

        auto session = makeSession(
            getSessionOptions(result->port),
            +[](char const*, char* buf, std::size_t length, int, int, void*)
            {
                static constexpr std::string_view pw = "wrong";
                std::strncpy(buf, pw.data(), std::min(pw.size(), length - 1));
                return 0;
            },
            nullptr,
            nullptr,
            nullptr,
            trustingTheMockServer(),
            []() {},
            withoutProxyVariables()
        );

        EXPECT_FALSE(session.has_value());
    }

    TEST_F(SshSessionTests, ConnectFailsWithWrongUser)
    {
        auto [result, processThread] = createSshServer();
        ASSERT_TRUE(result);
        auto joiner = Nui::ScopeExit{[&]() noexcept
            {
                result->command("exit");
                if (processThread.joinable())
                    processThread.join();
            }};

        auto session = makeSession(
            getSessionOptions(result->port, "wrong"),
            +[](char const*, char* buf, std::size_t length, int, int, void*)
            {
                static constexpr std::string_view pw = "test";
                std::strncpy(buf, pw.data(), std::min(pw.size(), length - 1));
                return 0;
            },
            nullptr,
            nullptr,
            nullptr,
            trustingTheMockServer(),
            []() {},
            withoutProxyVariables()
        );

        EXPECT_FALSE(session.has_value());
    }

    TEST_F(SshSessionTests, ConnectWithUnreadableKeyFileNamesTheKeyFile)
    {
        auto [result, processThread] = createSshServer();
        ASSERT_TRUE(result);
        auto joiner = Nui::ScopeExit{[&]() noexcept
            {
                result->command("exit");
                if (processThread.joinable())
                    processThread.join();
            }};

        const auto missingKey = temporaryRoot / "missing_key";
        auto options = getSessionOptions(result->port);
        options.users.front().sshKeyPrivate = missingKey;
        options.sshOptions->usePasswordAuth = false;

        auto session = makeSession(
            options,
            +[](char const*, char*, std::size_t, int, int, void*)
            {
                return -1;
            },
            nullptr,
            nullptr,
            nullptr,
            trustingTheMockServer(),
            []() {},
            withoutProxyVariables()
        );

        ASSERT_FALSE(session.has_value());
        const auto& error = session.error();
        EXPECT_NE(error.find("Cannot open the private key file"), std::string::npos) << error;
        EXPECT_NE(error.find(Paths::nativeToUtf8(missingKey)), std::string::npos) << error;
        EXPECT_EQ(error.find("Unknown authentication result"), std::string::npos) << error;
    }

    TEST_F(SshSessionTests, ConnectFailsWithWrongPortWithinTheTimeout)
    {
        std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
        auto session = makeSession(
            getSessionOptions(0),
            +[](char const*, char* buf, std::size_t length, int, int, void*)
            {
                static constexpr std::string_view pw = "test";
                std::strncpy(buf, pw.data(), std::min(pw.size(), length - 1));
                return 0;
            },
            nullptr,
            nullptr,
            nullptr,
            trustingTheMockServer(),
            []() {},
            withoutProxyVariables()
        );
        auto diff = std::chrono::steady_clock::now() - start;
        // 1s leniency
        EXPECT_LT(diff, (connectTimeout + 1s));
        EXPECT_FALSE(session.has_value());
    }

    TEST(SshTimeoutTests, WithoutATimeoutEveryCallAfterTheConnectGetsThirtySeconds)
    {
        EXPECT_EQ(callTimeoutOf(Persistence::SshOptions{}), std::chrono::seconds{30});
    }

    TEST(SshTimeoutTests, ZeroTimeoutsAreNoTimeout)
    {
        Persistence::SshOptions options{};
        options.connectTimeoutSeconds = 0;
        options.connectTimeoutUSeconds = 0;
        EXPECT_EQ(callTimeoutOf(options), std::chrono::seconds{30});
    }

    TEST(SshTimeoutTests, EveryCallGetsTheTimeoutOfTheProfile)
    {
        Persistence::SshOptions seconds{};
        seconds.connectTimeoutSeconds = 3;
        EXPECT_EQ(callTimeoutOf(seconds), std::chrono::seconds{3});

        Persistence::SshOptions microseconds{};
        microseconds.connectTimeoutUSeconds = 500'000;
        EXPECT_EQ(callTimeoutOf(microseconds), std::chrono::milliseconds{500});

        Persistence::SshOptions both{};
        both.connectTimeoutSeconds = 2;
        both.connectTimeoutUSeconds = 250'000;
        EXPECT_EQ(callTimeoutOf(both), std::chrono::milliseconds{2250});
    }

    TEST_F(SshSessionTests, ConnectFailsWithWrongAddressWithinTheTimeout)
    {
        // Shorter than the fixture's, where the address is routed the connect waits all of it.
        constexpr std::chrono::seconds shortTimeout{1};
        auto options = getSessionOptions(22, "test", "0100::");
        options.sshOptions->connectTimeoutSeconds = shortTimeout.count();
        std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
        auto session = makeSession(
            options,
            +[](char const*, char* buf, std::size_t length, int, int, void*)
            {
                static constexpr std::string_view pw = "test";
                std::strncpy(buf, pw.data(), std::min(pw.size(), length - 1));
                return 0;
            },
            nullptr,
            nullptr,
            nullptr,
            trustingTheMockServer(),
            []() {},
            withoutProxyVariables()
        );
        auto diff = std::chrono::steady_clock::now() - start;
        // An ignored timeout waits for the system's, a minute or more.
        EXPECT_LT(diff, (shortTimeout + 5s));
        EXPECT_FALSE(session.has_value());
    }

    // Determined by js test program
    TEST_F(SshSessionTests, RequestingInvalidTerminalPtyFails)
    {
        auto [result, processThread] = createSshServer();
        ASSERT_TRUE(result);
        auto joiner = Nui::ScopeExit{[&]() noexcept
            {
                result->command("exit");
                if (processThread.joinable())
                    processThread.join();
            }};

        auto expectedSession = makePasswordTestSession(result->port);

        ASSERT_TRUE(expectedSession.has_value());
        auto session = std::move(expectedSession).value();
        session->start();

        auto expectedChannel = session->createPtyChannel({.terminalType = "invalid", .termios = {}}).get();
        ASSERT_FALSE(expectedChannel.has_value());
    }

    TEST_F(SshSessionTests, CanResizePtyChannel)
    {
        auto [result, processThread] = createSshServer();
        ASSERT_TRUE(result);
        auto joiner = Nui::ScopeExit{[&]() noexcept
            {
                result->command("exit");
                if (processThread.joinable())
                    processThread.join();
            }};

        auto expectedSession = makePasswordTestSession(result->port);

        ASSERT_TRUE(expectedSession.has_value());
        auto session = std::move(expectedSession).value();
        session->start();

        auto expectedChannel = session->createPtyChannel({}).get();
        ASSERT_TRUE(expectedChannel.has_value());
        auto channel = expectedChannel.value().lock();

        auto resizeFut = channel->resizePty(80, 24);
        ASSERT_EQ(resizeFut.wait_for(5s), std::future_status::ready);
        EXPECT_EQ(resizeFut.get(), 0);

        channel->close();

        EXPECT_EQ(result->killed, false);
        EXPECT_EQ(result->code, 0);
    }

    TEST_F(SshSessionTests, ClosingOneChannelDoesNotAffectTheOther)
    {
        auto [result, processThread] = createSshServer();
        ASSERT_TRUE(result);
        auto joiner = Nui::ScopeExit{[&]() noexcept
            {
                result->command("exit");
                if (processThread.joinable())
                    processThread.join();
            }};

        auto expectedSession = makePasswordTestSession(result->port);

        ASSERT_TRUE(expectedSession.has_value());
        auto session = std::move(expectedSession).value();
        session->start();

        auto expectedChannel1 = session->createPtyChannel({}).get();
        ASSERT_TRUE(expectedChannel1.has_value());
        auto channel1 = expectedChannel1.value().lock();

        auto expectedChannel2 = session->createPtyChannel({}).get();
        ASSERT_TRUE(expectedChannel2.has_value());
        auto channel2 = expectedChannel2.value().lock();

        std::string channel2Output{};

        channelStartReading(channel1);
        channel1->close();

        std::promise<void> awaiter2{};
        bool awaiter2Set = false;
        channelStartReading(
            channel2,
            [&channel2Output, &awaiter2, &awaiter2Set](std::string const& output)
            {
                channel2Output += output;
                if (!awaiter2Set && channel2Output.find("bashrc") != std::string::npos)
                {
                    awaiter2Set = true;
                    awaiter2.set_value();
                }
            }
        );

        channel2->write("ls -lah");
        channel2->write("\r");

        ASSERT_EQ(awaiter2.get_future().wait_for(5s), std::future_status::ready);

        channel2->close();

        EXPECT_GT(channel2Output.size(), 0);

        EXPECT_EQ(result->killed, false);
        EXPECT_EQ(result->code, 0);
    }

    TEST_F(SshSessionTests, CanRunOutOfScopeWhileReadingWithoutIssue)
    {
        auto [result, processThread] = createSshServer();
        ASSERT_TRUE(result);
        auto joiner = Nui::ScopeExit{[&]() noexcept
            {
                result->command("exit");
                if (processThread.joinable())
                    processThread.join();
            }};

        auto sessionScope = [this, &result]()
        {
            auto expectedSession = makePasswordTestSession(result->port);

            ASSERT_TRUE(expectedSession.has_value());
            auto session = std::move(expectedSession).value();
            session->start();

            auto expectedChannel = session->createPtyChannel({}).get();
            ASSERT_TRUE(expectedChannel.has_value());
            auto channel = expectedChannel.value().lock();

            std::promise<void> awaiter{};
            channelStartReading(channel, awaiter);

            channel->write("ls -lah");
            channel->write("\r");
        };

        ASSERT_NO_FATAL_FAILURE(sessionScope());
    }

    TEST_F(SshSessionTests, CannotStartReadingOnClosedChannel)
    {
        auto [result, processThread] = createSshServer();
        ASSERT_TRUE(result);
        auto joiner = Nui::ScopeExit{[&]() noexcept
            {
                result->command("exit");
                if (processThread.joinable())
                    processThread.join();
            }};

        auto expectedSession = makePasswordTestSession(result->port);

        ASSERT_TRUE(expectedSession.has_value());
        auto session = std::move(expectedSession).value();
        session->start();

        auto expectedChannel = session->createPtyChannel({}).get();
        ASSERT_TRUE(expectedChannel.has_value());
        auto channel = expectedChannel.value().lock();

        channel->close();

        const auto reading = channel->startReading([](std::string const&) {}, [](std::string const&) {}, []() {});
        ASSERT_FALSE(reading) << "a closed channel is read";
        EXPECT_FALSE(reading.error().empty());
    }

    TEST_F(SshSessionTests, CannotWriteAfterChannelClose)
    {
        auto [result, processThread] = createSshServer();
        ASSERT_TRUE(result);
        auto joiner = Nui::ScopeExit{[&]() noexcept
            {
                result->command("exit");
                if (processThread.joinable())
                    processThread.join();
            }};

        auto expectedSession = makePasswordTestSession(result->port);

        ASSERT_TRUE(expectedSession.has_value());
        auto session = std::move(expectedSession).value();
        session->start();

        auto expectedChannel = session->createPtyChannel({}).get();
        ASSERT_TRUE(expectedChannel.has_value());
        auto channel = expectedChannel.value().lock();

        channel->close();

        EXPECT_EQ(channel->write("ls -lah"), false);
    }

    TEST_F(SshSessionTests, CannotResizePtyAfterChannelClose)
    {
        auto [result, processThread] = createSshServer();
        ASSERT_TRUE(result);
        auto joiner = Nui::ScopeExit{[&]() noexcept
            {
                result->command("exit");
                if (processThread.joinable())
                    processThread.join();
            }};

        auto expectedSession = makePasswordTestSession(result->port);

        ASSERT_TRUE(expectedSession.has_value());
        auto session = std::move(expectedSession).value();
        session->start();

        auto expectedChannel = session->createPtyChannel({}).get();
        ASSERT_TRUE(expectedChannel.has_value());
        auto channel = expectedChannel.value().lock();

        channel->close();

        auto resizeFut = channel->resizePty(80, 24);
        ASSERT_EQ(resizeFut.wait_for(5s), std::future_status::ready);
        EXPECT_EQ(resizeFut.get(), SSH_ERROR);
    }

    TEST_F(SshSessionTests, CannotCloseChannelTwice)
    {
        auto [result, processThread] = createSshServer();
        ASSERT_TRUE(result);
        auto joiner = Nui::ScopeExit{[&]() noexcept
            {
                result->command("exit");
                if (processThread.joinable())
                    processThread.join();
            }};

        auto expectedSession = makePasswordTestSession(result->port);

        ASSERT_TRUE(expectedSession.has_value());
        auto session = std::move(expectedSession).value();
        session->start();

        auto expectedChannel = session->createPtyChannel({}).get();
        ASSERT_TRUE(expectedChannel.has_value());
        auto channel = expectedChannel.value().lock();

        channel->close();
        EXPECT_FALSE(channel->close());
    }

    namespace
    {
        /**
         * @brief Collects a terminal's output and lets the test wait for a piece of it.
         */
        struct TerminalOutput
        {
            std::mutex mutex{};
            std::condition_variable arrived{};
            std::string text{};

            std::function<void(std::string const&)> sink()
            {
                return [this](std::string const& data)
                {
                    {
                        std::lock_guard lock{mutex};
                        text += data;
                    }
                    arrived.notify_all();
                };
            }

            bool waitFor(std::string const& piece, std::chrono::milliseconds limit = 5s)
            {
                std::unique_lock lock{mutex};
                return arrived.wait_for(
                    lock,
                    limit,
                    [this, &piece]
                    {
                        return text.find(piece) != std::string::npos;
                    }
                );
            }
        };
    }

    TEST_F(SshSessionTests, TerminalOutputArrivesAtOnceAfterTheConnectionWasIdle)
    {
        auto [result, processThread] = createSshServer();
        ASSERT_TRUE(result);
        auto joiner = Nui::ScopeExit{[&]() noexcept
            {
                result->command("exit");
                if (processThread.joinable())
                    processThread.join();
            }};

        auto expectedSession = makePasswordTestSession(result->port);
        ASSERT_TRUE(expectedSession.has_value());
        auto session = std::move(expectedSession).value();
        session->start();

        auto expectedChannel = session->createPtyChannel({}).get();
        ASSERT_TRUE(expectedChannel.has_value());
        auto channel = expectedChannel.value().lock();
        TerminalOutput output;
        channelStartReading(channel, output.sink());
        ASSERT_TRUE(output.waitFor("Welcome"));

        // The thread sleeps on the socket now, the answer must still come right away.
        std::this_thread::sleep_for(200ms);
        const auto start = std::chrono::steady_clock::now();
        channel->write("echo idle-marker");
        channel->write("\r");
        ASSERT_TRUE(output.waitFor("idle-marker\r\n"));
        // Output stuck in libssh's buffer would never arrive without a fallback timer.
        EXPECT_LT(std::chrono::steady_clock::now() - start, 3s);
        channel->close();
    }

    TEST_F(SshSessionTests, OutputReadByAnotherChannelsCallReachesItsTerminal)
    {
        auto [result, processThread] = createSshServer();
        ASSERT_TRUE(result);
        auto joiner = Nui::ScopeExit{[&]() noexcept
            {
                result->command("exit");
                if (processThread.joinable())
                    processThread.join();
            }};

        auto expectedSession = makePasswordTestSession(result->port);
        ASSERT_TRUE(expectedSession.has_value());
        auto session = std::move(expectedSession).value();
        session->start();

        auto expectedReader = session->createPtyChannel({}).get();
        ASSERT_TRUE(expectedReader.has_value());
        auto reader = expectedReader.value().lock();

        TerminalOutput output;
        channelStartReading(reader, output.sink());
        ASSERT_TRUE(output.waitFor("Welcome"));

        // Opening a channel waits for the server's answers and reads the reader's output that comes before them.
        std::vector<std::shared_ptr<Channel>> others{};
        for (int round = 0; round < 10; ++round)
        {
            reader->write(fmt::format("echo marker-{}", round));
            reader->write("\r");
            auto opened = session->createPtyChannel({});
            ASSERT_EQ(opened.wait_for(5s), std::future_status::ready);
            auto other = opened.get();
            ASSERT_TRUE(other.has_value());
            others.push_back(other.value().lock());
            ASSERT_TRUE(output.waitFor(fmt::format("\r\nmarker-{}", round))) << "round " << round << ": " << output.text;
        }
        reader->close();
        for (auto const& other : others)
            other->close();
    }

    TEST_F(SshSessionTests, ConnectionLossIsReportedWhileTheThreadWaitsOnTheConnection)
    {
        auto [result, processThread] = createSshServer();
        ASSERT_TRUE(result);
        auto joiner = Nui::ScopeExit{[&]() noexcept
            {
                result->command("exit");
                if (processThread.joinable())
                    processThread.join();
            }};

        std::promise<void> lost{};
        std::atomic_bool reported{false};
        auto expectedSession = makePasswordTestSession(
            result->port,
            [&lost, &reported]()
            {
                if (!reported.exchange(true))
                    lost.set_value();
            }
        );
        ASSERT_TRUE(expectedSession.has_value());
        auto session = std::move(expectedSession).value();
        session->start();

        auto expectedChannel = session->createPtyChannel({}).get();
        ASSERT_TRUE(expectedChannel.has_value());
        auto channel = expectedChannel.value().lock();
        TerminalOutput output;
        std::promise<void> exited{};
        channelStartReading(channel, exited, output.sink());
        ASSERT_TRUE(output.waitFor("Welcome"));
        std::this_thread::sleep_for(100ms);

        // The server ends the whole connection.
        channel->write("logout");
        channel->write("\r");
        EXPECT_EQ(lost.get_future().wait_for(5s), std::future_status::ready);
        EXPECT_EQ(exited.get_future().wait_for(5s), std::future_status::ready);
    }

    TEST_F(SshSessionTests, ATerminalOfACutConnectionReportsNoExit)
    {
        auto [result, processThread] = createSshServer();
        ASSERT_TRUE(result);
        auto joiner = Nui::ScopeExit{[&]() noexcept
            {
                result->command("exit");
                if (processThread.joinable())
                    processThread.join();
            }};

        std::atomic_int losses{0};
        auto expectedSession = makePasswordTestSession(
            result->port,
            [&losses]()
            {
                ++losses;
            }
        );
        ASSERT_TRUE(expectedSession.has_value());
        auto session = std::move(expectedSession).value();
        session->start();

        auto expectedChannel = session->createPtyChannel({}).get();
        ASSERT_TRUE(expectedChannel.has_value());
        auto channel = expectedChannel.value().lock();
        TerminalOutput output;
        std::atomic_int exits{0};
        channelStartReading(
            channel,
            output.sink(),
            {},
            [&exits]()
            {
                ++exits;
            }
        );
        ASSERT_TRUE(output.waitFor("Welcome"));

        session->cutOff();
        // Permanent tasks run before the queued ones of a cycle: the second task runs in a cycle whose read began
        // after the cut.
        for (int round = 0; round < 2; ++round)
            ASSERT_EQ(channel->resizePty(80, 24).wait_for(5s), std::future_status::ready);
        EXPECT_EQ(exits.load(), 0);
        EXPECT_EQ(losses.load(), 0);
    }

    TEST_F(SshSessionTests, ACutBeforeTheStartEndsTheConnection)
    {
        auto [result, processThread] = createSshServer();
        ASSERT_TRUE(result);
        auto joiner = Nui::ScopeExit{[&]() noexcept
            {
                result->command("exit");
                if (processThread.joinable())
                    processThread.join();
            }};

        std::atomic_int losses{0};
        auto expectedSession = makePasswordTestSession(
            result->port,
            [&losses]()
            {
                ++losses;
            }
        );
        ASSERT_TRUE(expectedSession.has_value());
        auto session = std::move(expectedSession).value();

        session->cutOff();
        session->start();

        auto channel = session->createPtyChannel({});
        ASSERT_EQ(channel.wait_for(5s), std::future_status::ready);
        EXPECT_FALSE(channel.get().has_value()) << "a channel opened on a connection that was cut off";
        EXPECT_EQ(losses.load(), 0);
    }

    TEST_F(SshSessionTests, ATaskThatThrowsEndsTheSessionAsALostConnection)
    {
        auto [result, processThread] = createSftpServer();
        ASSERT_TRUE(result);
        auto joiner = Nui::ScopeExit{[&]() noexcept
            {
                result->command("exit");
                if (processThread.joinable())
                    processThread.join();
            }};

        std::promise<void> lost{};
        std::atomic_bool reported{false};
        auto expectedSession = makePasswordTestSession(
            result->port,
            [&lost, &reported]()
            {
                if (!reported.exchange(true))
                    lost.set_value();
            }
        );
        ASSERT_TRUE(expectedSession.has_value());
        auto session = std::move(expectedSession).value();
        session->start();

        auto expectedSftp = session->createSftpSession().get();
        ASSERT_TRUE(expectedSftp.has_value());
        const auto sftp = expectedSftp.value().lock();
        ASSERT_TRUE(sftp);

        ASSERT_TRUE(sftp->strand()->pushTask(
            []()
            {
                throw std::runtime_error("boom");
            }
        ));
        EXPECT_EQ(lost.get_future().wait_for(5s), std::future_status::ready);
        // The session's thread is gone, the next task is refused.
        EXPECT_FALSE(sftp->strand()->pushTask([]() {}));
    }

    TEST_F(SshSessionTests, AnOutputHandlerThatThrowsEndsTheSessionAsALostConnection)
    {
        auto [result, processThread] = createSshServer();
        ASSERT_TRUE(result);
        auto joiner = Nui::ScopeExit{[&]() noexcept
            {
                result->command("exit");
                if (processThread.joinable())
                    processThread.join();
            }};

        std::promise<void> lost{};
        std::atomic_bool reported{false};
        auto expectedSession = makePasswordTestSession(
            result->port,
            [&lost, &reported]()
            {
                if (!reported.exchange(true))
                    lost.set_value();
            }
        );
        ASSERT_TRUE(expectedSession.has_value());
        auto session = std::move(expectedSession).value();
        session->start();

        auto expectedChannel = session->createPtyChannel({}).get();
        ASSERT_TRUE(expectedChannel.has_value());
        const auto channel = expectedChannel.value().lock();
        ASSERT_TRUE(channel);
        // The shell greets, whichever call of libssh reads that hands it to the handler.
        channelStartReading(
            channel,
            [](std::string const&)
            {
                throw std::runtime_error("boom");
            }
        );

        EXPECT_EQ(lost.get_future().wait_for(5s), std::future_status::ready);
        // The session's thread is gone, the next task is refused.
        EXPECT_FALSE(channel->write("exit\r"));
    }

    TEST_F(SshSessionTests, ClosingATerminalWhileTheThreadWaitsOnTheConnectionReturns)
    {
        auto [result, processThread] = createSshServer();
        ASSERT_TRUE(result);
        auto joiner = Nui::ScopeExit{[&]() noexcept
            {
                result->command("exit");
                if (processThread.joinable())
                    processThread.join();
            }};

        auto expectedSession = makePasswordTestSession(result->port);
        ASSERT_TRUE(expectedSession.has_value());
        auto session = std::move(expectedSession).value();
        session->start();

        auto expectedChannel = session->createPtyChannel({}).get();
        ASSERT_TRUE(expectedChannel.has_value());
        auto channel = expectedChannel.value().lock();
        TerminalOutput output;
        std::atomic_bool exitReported{false};
        channelStartReading(
            channel,
            output.sink(),
            {},
            [&exitReported]()
            {
                exitReported = true;
            }
        );
        ASSERT_TRUE(output.waitFor("Welcome"));
        std::this_thread::sleep_for(100ms);

        auto closed = std::async(
            std::launch::async,
            [&channel]
            {
                return channel->close();
            }
        );
        ASSERT_EQ(closed.wait_for(5s), std::future_status::ready);
        EXPECT_TRUE(closed.get());
        EXPECT_FALSE(exitReported.load());

        auto destroyed = std::async(
            std::launch::async,
            [&session]
            {
                session.reset();
            }
        );
        EXPECT_EQ(destroyed.wait_for(5s), std::future_status::ready);
    }

#ifdef __linux__
    namespace
    {
        /**
         * @brief Voluntary context switches of all threads of this process, each one a thread going to sleep.
         */
        long long voluntaryContextSwitches()
        {
            long long total = 0;
            for (auto const& task : std::filesystem::directory_iterator{"/proc/self/task"})
            {
                std::ifstream status{task.path() / "status"};
                std::string line{};
                while (std::getline(status, line))
                {
                    constexpr std::string_view key = "voluntary_ctxt_switches:";
                    if (line.starts_with(key))
                        total += std::stoll(line.substr(key.size()));
                }
            }
            return total;
        }
    }

    TEST_F(SshSessionTests, AnIdleSessionWithAnOpenTerminalDoesNotWakeUp)
    {
        auto [result, processThread] = createSshServer();
        ASSERT_TRUE(result);
        auto joiner = Nui::ScopeExit{[&]() noexcept
            {
                result->command("exit");
                if (processThread.joinable())
                    processThread.join();
            }};

        auto expectedSession = makePasswordTestSession(result->port);
        ASSERT_TRUE(expectedSession.has_value());
        auto session = std::move(expectedSession).value();
        session->start();

        auto expectedChannel = session->createPtyChannel({}).get();
        ASSERT_TRUE(expectedChannel.has_value());
        auto channel = expectedChannel.value().lock();
        TerminalOutput output;
        channelStartReading(channel, output.sink());
        ASSERT_TRUE(output.waitFor("Welcome"));
        std::this_thread::sleep_for(100ms);

        const auto before = voluntaryContextSwitches();
        std::this_thread::sleep_for(500ms);
        const auto woken = voluntaryContextSwitches() - before;
        // Polling every millisecond woke the processing thread about 500 times in this time.
        EXPECT_LT(woken, 25);
        channel->close();
    }
#endif
    namespace
    {
        /**
         * @brief Collects terminal output and what of it was acknowledged, on the processing thread and the test's.
         */
        struct AcknowledgedOutput
        {
            std::mutex mutex{};
            std::condition_variable arrived{};
            std::string text{};
            std::size_t acknowledged{0u};
            std::size_t largestOutstanding{0u};

            std::function<void(std::string const&)> sink()
            {
                return [this](std::string const& data)
                {
                    {
                        std::lock_guard lock{mutex};
                        text += data;
                        largestOutstanding = std::max(largestOutstanding, text.size() - acknowledged);
                    }
                    arrived.notify_all();
                };
            }

            /**
             * @brief Waits until @p limit bytes are outstanding or @p piece arrived.
             * @return Whether @p piece arrived, nothing when neither happened in time.
             */
            std::optional<bool> waitForLimitOr(std::size_t limit, std::string const& piece)
            {
                std::unique_lock lock{mutex};
                const auto happened = arrived.wait_for(
                    lock,
                    10s,
                    [this, limit, &piece]
                    {
                        return text.size() - acknowledged >= limit || text.find(piece) != std::string::npos;
                    }
                );
                if (!happened)
                    return std::nullopt;
                return text.find(piece) != std::string::npos;
            }

            /**
             * @brief Marks everything received as acknowledged.
             * @return How many bytes that acknowledges.
             */
            std::size_t acknowledgeAll()
            {
                std::lock_guard lock{mutex};
                return text.size() - std::exchange(acknowledged, text.size());
            }
        };
    }

    TEST_F(SshSessionTests, OutputBeyondTheUnacknowledgedLimitWaitsForAnAcknowledgement)
    {
        auto [result, processThread] = createSshServer();
        ASSERT_TRUE(result);
        auto joiner = Nui::ScopeExit{[&]() noexcept
            {
                result->command("exit");
                if (processThread.joinable())
                    processThread.join();
            }};

        auto expectedSession = makePasswordTestSession(result->port);
        ASSERT_TRUE(expectedSession.has_value());
        auto session = std::move(expectedSession).value();
        session->start();

        auto expectedChannel = session->createPtyChannel({}).get();
        ASSERT_TRUE(expectedChannel.has_value());
        auto channel = expectedChannel.value().lock();

        constexpr std::size_t limit = 16u * 1024u;
        AcknowledgedOutput output;
        const auto reading = channel->startReading(output.sink(), [](std::string const&) {}, []() {}, limit);
        ASSERT_TRUE(reading) << reading.error();

        constexpr int count = 30000;
        channel->write(fmt::format("seq {}", count));
        channel->write("\r");

        int pauses = 0;
        bool done = false;
        while (!done)
        {
            const auto arrived = output.waitForLimitOr(limit, "seq-done");
            ASSERT_TRUE(arrived.has_value()) << "The output stopped below the limit: " << output.text.size();
            done = *arrived;
            if (!done)
                ++pauses;
            channel->acknowledgeOutput(output.acknowledgeAll());
        }

        std::string expected{};
        for (int number = 1; number <= count; ++number)
            expected += fmt::format("{}\r\n", number);
        expected += "seq-done";
        std::lock_guard lock{output.mutex};
        EXPECT_LE(output.largestOutstanding, limit);
        EXPECT_GT(pauses, 0);
        EXPECT_NE(output.text.find(expected), std::string::npos) << "The output arrived incomplete or reordered.";
        channel->close();
    }
}
