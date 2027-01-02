#pragma once

#include <remote_io/async/socket_cutter.hpp>

#include <gtest/gtest.h>

#ifndef _WIN32
#    include <sys/socket.h>
#    include <unistd.h>
#endif

#include <array>
#include <chrono>
#include <future>
#include <memory>
#include <thread>
#include <utility>

using namespace std::chrono_literals;

namespace RemoteIo::Test
{
#ifndef _WIN32
    namespace
    {
        /**
         * @brief A connected pair of blocking local sockets.
         */
        struct BlockingSocketPair
        {
            std::array<int, 2> ends{-1, -1};

            BlockingSocketPair()
            {
                EXPECT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, ends.data()), 0);
            }
            ~BlockingSocketPair()
            {
                closeEnd(0);
                closeEnd(1);
            }
            BlockingSocketPair(BlockingSocketPair const&) = delete;
            BlockingSocketPair& operator=(BlockingSocketPair const&) = delete;
            BlockingSocketPair(BlockingSocketPair&&) = delete;
            BlockingSocketPair& operator=(BlockingSocketPair&&) = delete;

            void closeEnd(int index)
            {
                if (ends[index] >= 0)
                    ::close(std::exchange(ends[index], -1));
            }
        };
    }

    TEST(SocketCutterTests, ACutEndsAReadBlockedOnTheSocket)
    {
        BlockingSocketPair pair{};
        auto cutter = SocketCutter::duplicate(pair.ends[0]);
        ASSERT_TRUE(cutter) << cutter.error();

        auto readEnded = std::async(
            std::launch::async,
            [socket = pair.ends[0]]()
            {
                char byte{};
                return ::read(socket, &byte, 1);
            }
        );
        // Nothing tells when the read blocks, a cut before it ends it all the same.
        EXPECT_EQ(readEnded.wait_for(50ms), std::future_status::timeout);

        cutter->cut();
        ASSERT_EQ(readEnded.wait_for(5s), std::future_status::ready) << "the read outlived the cut";
        EXPECT_EQ(readEnded.get(), 0);
        char const byte = 'x';
        EXPECT_LT(::send(pair.ends[0], &byte, 1, MSG_NOSIGNAL), 0) << "the socket still sends after the cut";
    }

    TEST(SocketCutterTests, ACutAfterTheOwnerClosedItsHandleLeavesASocketWithThatNumberAlone)
    {
        auto first = std::make_unique<BlockingSocketPair>();
        const auto number = first->ends[0];
        auto cutter = SocketCutter::duplicate(number);
        ASSERT_TRUE(cutter) << cutter.error();
        first.reset();

        BlockingSocketPair second{};
        ASSERT_EQ(second.ends[0], number) << "the new socket did not get the freed number, the test proves nothing";
        cutter->cut();

        char const sent = 'x';
        ASSERT_EQ(::send(second.ends[0], &sent, 1, MSG_NOSIGNAL), 1);
        char received{};
        ASSERT_EQ(::read(second.ends[1], &received, 1), 1);
        EXPECT_EQ(received, sent);
    }
#endif

    TEST(SocketCutterTests, ACutterOfNoSocketCutsNothing)
    {
        SocketCutter const cutter{};
        cutter.cut();
    }
}
