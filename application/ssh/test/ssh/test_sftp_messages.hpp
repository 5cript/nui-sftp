#pragma once

#include "common_fixture.hpp"

#include <ssh/sftp_messages.hpp>

#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace SecureShell::Test
{
    using namespace std::string_literals;

    namespace SftpMessageBytes
    {
        inline std::string number32(std::uint32_t value)
        {
            std::string bytes;
            for (const int shift : {24, 16, 8, 0})
                bytes.push_back(static_cast<char>(static_cast<std::uint8_t>(value >> shift)));
            return bytes;
        }

        inline std::string number64(std::uint64_t value)
        {
            return number32(static_cast<std::uint32_t>(value >> 32u)) + number32(static_cast<std::uint32_t>(value));
        }

        inline std::string text(std::string_view value)
        {
            return number32(static_cast<std::uint32_t>(value.size())).append(value);
        }

        inline std::string message(std::uint8_t type, std::string_view body)
        {
            return number32(static_cast<std::uint32_t>(body.size() + 1u))
                .append(1u, static_cast<char>(type))
                .append(body);
        }

        constexpr std::uint8_t version = 2u;
        constexpr std::uint8_t status = 101u;
        constexpr std::uint8_t handle = 102u;
        constexpr std::uint8_t attributes = 105u;
    }

    TEST(SftpRequestsTests, RequestsAreWrittenAsTheProtocolSays)
    {
        using namespace SftpMessageBytes;
        using std::filesystem::perms;
        SftpRequests requests;
        std::string expected;

        requests.initialize();
        expected += message(1u, number32(3u));
        requests.stat(1u, remote("/a"));
        expected += message(17u, number32(1u) + text("/a"));
        requests.lstat(10u, remote("/a"));
        expected += message(7u, number32(10u) + text("/a"));
        requests.openToRead(2u, remote("/a"));
        expected += message(3u, number32(2u) + text("/a") + number32(0x01u) + number32(0u));
        requests.createToWrite(3u, remote("/b"), perms::owner_read | perms::owner_write);
        expected += message(3u, number32(3u) + text("/b") + number32(0x2au) + number32(0x04u) + number32(0600u));
        requests.copyData(4u, "source", "destination", 0x100000000u, 5u);
        expected += message(
            200u,
            number32(4u) + text("copy-data") + text("source") + number64(0x100000000u) + number64(5u) +
                text("destination") + number64(0x100000000u)
        );
        requests.statHandle(5u, "destination");
        expected += message(8u, number32(5u) + text("destination"));
        requests.setAttributes(6u, "destination", perms::owner_all, 7u);
        expected += message(
            10u, number32(6u) + text("destination") + number32(0x0cu) + number32(0700u) + number32(7u) + number32(7u)
        );
        requests.setAttributes(7u, "destination", perms::owner_all, std::nullopt);
        expected += message(10u, number32(7u) + text("destination") + number32(0x04u) + number32(0700u));
        requests.closeHandle(8u, "source");
        expected += message(4u, number32(8u) + text("source"));
        requests.remove(9u, remote("/b"));
        expected += message(13u, number32(9u) + text("/b"));
        requests.rename(11u, remote("/a"), remote("/b"));
        expected += message(18u, number32(11u) + text("/a") + text("/b"));
        requests.renameReplacing(12u, remote("/a"), remote("/b"));
        expected += message(200u, number32(12u) + text("posix-rename@openssh.com") + text("/a") + text("/b"));

        EXPECT_EQ(requests.unsent(), expected);
    }

    TEST(SftpRequestsTests, WhatWasSentIsDropped)
    {
        SftpRequests requests;
        requests.initialize();
        const std::string whole{requests.unsent()};

        requests.markSent(3u);
        EXPECT_EQ(requests.unsent(), whole.substr(3u));
        requests.markSent(whole.size() - 3u);
        EXPECT_TRUE(requests.unsent().empty());
    }

    class SftpAnswersTests : public ::testing::Test
    {
      protected:
        /**
         * @brief Whether the answers end with an error once @p received was read.
         */
        static bool refuses(std::string_view received)
        {
            SftpAnswers answers;
            answers.append(received);
            return !answers.next().has_value();
        }
    };

    TEST_F(SftpAnswersTests, AnswersAreReadHoweverTheyArrive)
    {
        using namespace SftpMessageBytes;
        const auto received = message(version, number32(3u) + text("copy-data") + text("1")) +
            message(handle, number32(1u) + text("\0\0\0\1"s)) +
            message(status, number32(2u) + number32(4u) + text("Failure") + text("en")) +
            message(
                attributes,
                number32(3u) + number32(0x0fu) + number64(0x100000001u) + number32(1000u) + number32(1000u) +
                    number32(0100644u) + number32(5u) + number32(6u)
            );

        for (const std::size_t step : {std::size_t{1u}, std::size_t{7u}, received.size()})
        {
            SftpAnswers answers;
            std::vector<SftpAnswer> read;
            for (std::size_t at = 0u; at < received.size(); at += step)
            {
                answers.append(std::string_view{received}.substr(at, step));
                auto next = answers.next();
                for (; next && *next; next = answers.next())
                    read.push_back(**next);
                ASSERT_TRUE(next.has_value()) << next.error();
            }

            ASSERT_EQ(read.size(), 4u) << "step " << step;
            EXPECT_EQ(std::get<SftpVersionAnswer>(read[0]).version, 3u);
            EXPECT_EQ(std::get<SftpHandleAnswer>(read[1]).id, 1u);
            EXPECT_EQ(std::get<SftpHandleAnswer>(read[1]).handle, "\0\0\0\1"s);
            EXPECT_EQ(std::get<SftpStatusAnswer>(read[2]).id, 2u);
            EXPECT_EQ(std::get<SftpStatusAnswer>(read[2]).code, 4u);
            EXPECT_EQ(std::get<SftpStatusAnswer>(read[2]).message, "Failure");
            EXPECT_EQ(std::get<SftpAttributesAnswer>(read[3]).size, 0x100000001u);
            EXPECT_EQ(std::get<SftpAttributesAnswer>(read[3]).mode, 0100644u);
        }
    }

    TEST_F(SftpAnswersTests, WhatAServerLeavesOutStaysUnset)
    {
        using namespace SftpMessageBytes;
        SftpAnswers answers;
        answers.append(message(status, number32(1u) + number32(0u)));
        answers.append(message(attributes, number32(2u) + number32(0u)));

        const auto withoutMessage = answers.next();
        ASSERT_TRUE(withoutMessage && *withoutMessage);
        EXPECT_EQ(std::get<SftpStatusAnswer>(**withoutMessage).message, "");
        const auto withoutAttributes = answers.next();
        ASSERT_TRUE(withoutAttributes && *withoutAttributes);
        EXPECT_FALSE(std::get<SftpAttributesAnswer>(**withoutAttributes).size.has_value());
        EXPECT_FALSE(std::get<SftpAttributesAnswer>(**withoutAttributes).mode.has_value());
    }

    TEST_F(SftpAnswersTests, AMessageOfTheServerBecomesValidUtf8)
    {
        using namespace SftpMessageBytes;
        SftpAnswers answers;
        answers.append(message(status, number32(1u) + number32(4u) + text("bad \xff")));

        const auto answer = answers.next();
        ASSERT_TRUE(answer && *answer);
        EXPECT_EQ(std::get<SftpStatusAnswer>(**answer).message, "bad \xef\xbf\xbd");
    }

    TEST_F(SftpAnswersTests, AnAnswerOfAnImpossibleLengthIsRefusedBeforeItArrived)
    {
        using namespace SftpMessageBytes;
        EXPECT_TRUE(refuses(number32(0u)));
        EXPECT_TRUE(refuses(number32(static_cast<std::uint32_t>(SftpAnswers::maximumLength) + 1u)));
        EXPECT_TRUE(refuses(number32(0xffffffffu)));
        EXPECT_FALSE(refuses(number32(static_cast<std::uint32_t>(SftpAnswers::maximumLength))));
    }

    TEST_F(SftpAnswersTests, AnAnswerThatEndsEarlyIsRefused)
    {
        using namespace SftpMessageBytes;
        EXPECT_TRUE(refuses(message(version, "\0\0"s)));
        EXPECT_TRUE(refuses(message(status, number32(1u))));
        EXPECT_TRUE(refuses(message(status, number32(1u) + number32(4u) + number32(100u) + "short")));
        EXPECT_TRUE(refuses(message(handle, number32(1u))));
        EXPECT_TRUE(refuses(message(handle, number32(1u) + number32(0xffffffffu) + "short")));
        EXPECT_TRUE(refuses(message(attributes, number32(1u))));
        EXPECT_TRUE(refuses(message(attributes, number32(1u) + number32(0x01u) + number32(0u))));
        EXPECT_TRUE(refuses(message(attributes, number32(1u) + number32(0x02u) + number32(0u))));
        EXPECT_TRUE(refuses(message(attributes, number32(1u) + number32(0x04u))));
    }

    TEST_F(SftpAnswersTests, AnAnswerToNoRequestOfACopyIsRefused)
    {
        using namespace SftpMessageBytes;
        constexpr std::uint8_t data = 103u;
        EXPECT_TRUE(refuses(message(data, number32(1u) + text("data"))));
        EXPECT_TRUE(refuses(message(handle, number32(1u) + text(std::string(257u, 'h')))));
    }
}
