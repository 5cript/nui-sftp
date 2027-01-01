#pragma once

#include "test_metadata.hpp"

#include <character_set/converter.hpp>
#include <ftp/client/listing_time_offset.hpp>
#include <shared_data/character_set.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace FileTransferProtocol::Test
{
    TEST(ListingTimeOffsetBetweenTests, IsATimeZoneOrNothing)
    {
        using namespace std::chrono;
        const auto listedAhead = [](seconds ahead)
        {
            constexpr auto modified = sys_days{2026y / July / 15} + 12h + 30s;
            constexpr auto listed = local_days{2026y / July / 15} + 12h;
            return listingTimeOffsetBetween(listed + ahead, modified);
        };
        EXPECT_EQ(listedAhead(0s), 0min);
        EXPECT_EQ(listedAhead(1h), 1h);
        EXPECT_EQ(listedAhead(-8h), -8h);
        EXPECT_EQ(listedAhead(5h + 45min), 5h + 45min);
        EXPECT_EQ(listedAhead(-(3h + 30min)), -(3h + 30min));
        EXPECT_EQ(listedAhead(14h), 14h);
        EXPECT_EQ(listedAhead(-12h), -12h);
        EXPECT_EQ(listedAhead(1h + 1min), 1h) << "the listing rounded its seconds up";

        EXPECT_EQ(listedAhead(1h + 7min), std::nullopt);
        EXPECT_EQ(listedAhead(15h), std::nullopt);
        EXPECT_EQ(listedAhead(-13h), std::nullopt);
        EXPECT_EQ(listedAhead(-days{40}), std::nullopt);
    }

    /**
     * @brief Listings in the time zone of the server, as IIS and pure-ftpd print them.
     */
    class ListingTimeOffsetTests : public MetadataTests
    {
      protected:
        ListingTimeOffsetTests()
        {
            dialect_->learnListAll(Support::Refused);
            dialect_->learnStatus(Support::Refused);
        }

        ListingResult listUtc(std::shared_ptr<ControlConnection> const& connection, std::string path)
        {
            return run(
                connection,
                [session = measuringSession(connection), path = std::move(path)]() -> asio::awaitable<ListingResult>
                {
                    co_return co_await listDirectory(session, path);
                }
            );
        }

        /**
         * @brief @p result has @p name listed as modified at noon of @p day.
         */
        static void expectNoonOf(ListingResult const& result, std::string_view name, std::chrono::local_days day)
        {
            using namespace std::chrono_literals;
            ASSERT_TRUE(result) << result.error().toString();
            const auto entry = std::ranges::find(result->entries, name, &FileTransferProtocol::ListingEntry::name);
            ASSERT_NE(entry, result->entries.end()) << name;
            EXPECT_EQ(entry->listedTime, (ListedTime{.time = day + 12h, .precision = ListedTimePrecision::Minute}))
                << name;
        }

        const std::shared_ptr<ListingTimeOffset> offset_ = std::make_shared<ListingTimeOffset>();
        static constexpr std::chrono::local_days summer_{
            std::chrono::year{2026} / std::chrono::July / std::chrono::day{15}
        };
        static constexpr std::chrono::local_days winter_{
            std::chrono::year{2026} / std::chrono::January / std::chrono::day{15}
        };
        static constexpr std::string_view winterAheadByOne_ = "01-15-26  01:00PM                    3 winter.txt\r\n";
        static constexpr std::string_view summerAheadByOne_ = "07-15-26  01:00PM                    3 summer.txt\r\n";

        MetadataSession measuringSession(std::shared_ptr<ControlConnection> const& connection) const
        {
            auto session = sessionOf(connection);
            session.transfer.listingTimeOffset = offset_;
            return session;
        }
    };

    TEST_F(ListingTimeOffsetTests, IsMeasuredByTheNewestAndTheOldestFileOnceAndMakesEveryListedTimeUtc)
    {
        Script script{};
        script.reply("220 Ready");
        listingOf(
            enters(script, "/one"),
            "LIST",
            "",
            std::string{summerAheadByOne_} + std::string{winterAheadByOne_} +
                "07-15-26  01:00PM       <DIR>          directory\r\n"
        );
        script.expect("MDTM", "/one/summer.txt")
            .reply("213 20260715120042")
            .expect("MDTM", "/one/winter.txt")
            .reply("213 20260115120042");
        listingOf(enters(script, "/two"), "LIST", "", std::string{summerAheadByOne_});
        script.expectDisconnect();
        const auto connection = plainConnection(std::move(script));

        const auto first = listUtc(connection, "/one");
        ASSERT_NO_FATAL_FAILURE(expectNoonOf(first, "winter.txt", winter_));
        ASSERT_NO_FATAL_FAILURE(expectNoonOf(first, "summer.txt", summer_));
        ASSERT_NO_FATAL_FAILURE(expectNoonOf(first, "directory", summer_));
        EXPECT_EQ(offset_->known(), std::chrono::hours{1});
        ASSERT_NO_FATAL_FAILURE(expectNoonOf(listUtc(connection, "/two"), "summer.txt", summer_));
    }

    TEST_F(ListingTimeOffsetTests, AListingThatExplainsAMissingDirectoryIsUtcToo)
    {
        Script script{};
        script.reply("220 Ready");
        listingOf(enters(script, "/one"), "LIST", "", std::string{winterAheadByOne_});
        script.expect("MDTM", "/one/winter.txt").reply("213 20260115120000").expectDisconnect();
        const auto connection = plainConnection(std::move(script));

        const auto listed =
            run(connection,
                [session = measuringSession(connection)]() -> asio::awaitable<ListingResult>
                {
                    co_return co_await listDirectoryExplained(session, "/one");
                });

        ASSERT_NO_FATAL_FAILURE(expectNoonOf(listed, "winter.txt", winter_));
        EXPECT_EQ(offset_->known(), std::chrono::hours{1});
    }

    TEST_F(ListingTimeOffsetTests, IsMeasuredAgainOnceForgotten)
    {
        Script script{};
        script.reply("220 Ready");
        listingOf(enters(script, "/"), "LIST", "", std::string{winterAheadByOne_});
        script.expect("MDTM", "/winter.txt").reply("213 20260115120000");
        listingOf(enters(script, "/"), "LIST", "", "01-15-26  04:00AM                    3 winter.txt\r\n");
        script.expect("MDTM", "/winter.txt").reply("213 20260115120000").expectDisconnect();
        const auto connection = plainConnection(std::move(script));

        ASSERT_NO_FATAL_FAILURE(expectNoonOf(listUtc(connection, "/"), "winter.txt", winter_));
        offset_->forget();
        ASSERT_NO_FATAL_FAILURE(expectNoonOf(listUtc(connection, "/"), "winter.txt", winter_));
        EXPECT_EQ(offset_->known(), -std::chrono::hours{8});
    }

    TEST_F(ListingTimeOffsetTests, AFileThatChangedOrDoesNotTellIsPassedOver)
    {
        Script script{};
        script.reply("220 Ready");
        listingOf(
            enters(script, "/"),
            "LIST",
            "",
            std::string{winterAheadByOne_} +
                "07-17-26  01:00PM                    3 changed.txt\r\n"
                "07-16-26  01:00PM                    3 denied.txt\r\n" +
                std::string{summerAheadByOne_}
        );
        script.expect("MDTM", "/changed.txt")
            .reply("213 20260729120000")
            .expect("MDTM", "/denied.txt")
            .reply("550 Access is denied. ")
            .expect("MDTM", "/winter.txt")
            .reply("213 20260115120000")
            .expectDisconnect();
        const auto connection = plainConnection(std::move(script));

        ASSERT_NO_FATAL_FAILURE(expectNoonOf(listUtc(connection, "/"), "summer.txt", summer_));
        EXPECT_EQ(offset_->known(), std::chrono::hours{1});
    }

    TEST_F(ListingTimeOffsetTests, TheOldestFileDecidesWhenTheNewestWasWrittenToALaterHour)
    {
        Script script{};
        script.reply("220 Ready");
        listingOf(enters(script, "/"), "LIST", "", std::string{summerAheadByOne_} + std::string{winterAheadByOne_});
        script.expect("MDTM", "/summer.txt")
            .reply("213 20260715150000")
            .expect("MDTM", "/winter.txt")
            .reply("213 20260115120000")
            .expectDisconnect();
        const auto connection = plainConnection(std::move(script));

        ASSERT_NO_FATAL_FAILURE(expectNoonOf(listUtc(connection, "/"), "winter.txt", winter_));
        EXPECT_EQ(offset_->known(), std::chrono::hours{1});
    }

    TEST_F(ListingTimeOffsetTests, RecentFilesAreRightOnAServerWithTheSummerTimeOfEachFile)
    {
        Script script{};
        script.reply("220 Ready");
        listingOf(
            enters(script, "/"),
            "LIST",
            "",
            "07-15-25  02:00PM                    3 last-summer.txt\r\n" + std::string{winterAheadByOne_}
        );
        script.expect("MDTM", "/winter.txt")
            .reply("213 20260115120000")
            .expect("MDTM", "/last-summer.txt")
            .reply("213 20250715120000")
            .expectDisconnect();
        const auto connection = plainConnection(std::move(script));

        ASSERT_NO_FATAL_FAILURE(expectNoonOf(listUtc(connection, "/"), "winter.txt", winter_));
        EXPECT_EQ(offset_->known(), std::chrono::hours{1});
    }

    TEST_F(ListingTimeOffsetTests, ANameTheCharacterSetLacksIsPassedOver)
    {
        const auto names = CharacterSets::Converter::create(SharedData::CharacterSet::Windows1252);
        ASSERT_TRUE(names) << names.error();
        Script script{};
        script.reply("220 Ready");
        listingOf(
            enters(script, "/"),
            "LIST",
            "",
            std::string{summerAheadByOne_} + "07-16-26  01:00PM                    3 bad\x81.txt\r\n" +
                "01-14-26  01:00PM                    3 older\x81.txt\r\n" + std::string{winterAheadByOne_}
        );
        script.expect("MDTM", "/summer.txt")
            .reply("213 20260715120000")
            .expect("MDTM", "/winter.txt")
            .reply("213 20260115120000")
            .expectDisconnect();
        auto options = relaxedOptions();
        options.names = *names;
        const auto connection = plainConnection(std::move(script), std::move(options));

        const auto listing = listUtc(connection, "/");
        ASSERT_NO_FATAL_FAILURE(expectNoonOf(listing, "summer.txt", summer_));
        EXPECT_EQ(listing->entries.size(), 4u);
    }

    TEST_F(ListingTimeOffsetTests, AServerThatNeverTellsIsNotAskedForever)
    {
        const std::string noon = "01-15-26  12:00PM                    3 winter.txt\r\n";
        Script script{};
        script.reply("220 Ready");
        for (std::size_t listing = 0u; listing < ListingTimeOffset::failuresUntilUtc; ++listing)
        {
            listingOf(enters(script, "/"), "LIST", "", noon);
            script.expect("MDTM", "/winter.txt").reply("550 Permission denied.");
        }
        listingOf(enters(script, "/"), "LIST", "", noon);
        script.expectDisconnect();
        const auto connection = plainConnection(std::move(script));

        for (std::size_t listing = 0u; listing <= ListingTimeOffset::failuresUntilUtc; ++listing)
            ASSERT_NO_FATAL_FAILURE(expectNoonOf(listUtc(connection, "/"), "winter.txt", winter_));
        offset_->forget();
        offset_->countFailure();
        EXPECT_EQ(offset_->known(), std::nullopt) << "failures of an earlier connection still count";
    }

    TEST_F(ListingTimeOffsetTests, AListingWithoutAFileLeavesItToTheNext)
    {
        const std::string directory = "07-15-26  01:00PM       <DIR>          directory\r\n";
        Script script{};
        script.reply("220 Ready");
        listingOf(enters(script, "/"), "LIST", "", directory);
        listingOf(enters(script, "/directory"), "LIST", "", std::string{winterAheadByOne_});
        script.expect("MDTM", "/directory/winter.txt").reply("213 20260115120000");
        listingOf(enters(script, "/"), "LIST", "", directory);
        script.expectDisconnect();
        const auto connection = plainConnection(std::move(script));

        ASSERT_TRUE(listUtc(connection, "/"));
        EXPECT_EQ(offset_->known(), std::nullopt);
        ASSERT_NO_FATAL_FAILURE(expectNoonOf(listUtc(connection, "/directory"), "winter.txt", winter_));
        ASSERT_NO_FATAL_FAILURE(expectNoonOf(listUtc(connection, "/"), "directory", summer_));
    }

    TEST_F(ListingTimeOffsetTests, AServerWithoutTheCommandIsAskedOnce)
    {
        const std::string noon = "01-15-26  12:00PM                    3 winter.txt\r\n";
        Script script{};
        script.reply("220 Ready");
        listingOf(enters(script, "/"), "LIST", "", noon);
        script.expect("MDTM", "/winter.txt").reply("502 Command not implemented.");
        listingOf(enters(script, "/"), "LIST", "", noon);
        script.expectDisconnect();
        const auto connection = plainConnection(std::move(script));

        ASSERT_NO_FATAL_FAILURE(expectNoonOf(listUtc(connection, "/"), "winter.txt", winter_));
        ASSERT_NO_FATAL_FAILURE(expectNoonOf(listUtc(connection, "/"), "winter.txt", winter_));
    }

    TEST_F(ListingTimeOffsetTests, ADateWithoutATimeStaysTheDayOfTheServer)
    {
        offset_->remember(std::chrono::hours{1});
        Script script{};
        script.reply("220 Ready");
        listingOf(enters(script, "/"), "LIST", "", "-rw-r--r-- 1 u g 5 Jan 15  2020 old.txt\r\n");
        script.expectDisconnect();
        const auto connection = plainConnection(std::move(script));

        const auto listing = listUtc(connection, "/");
        ASSERT_TRUE(listing) << listing.error().toString();
        ASSERT_EQ(listing->entries.size(), 1u);
        using namespace std::chrono;
        EXPECT_EQ(
            listing->entries.front().listedTime,
            (ListedTime{.time = local_days{2020y / January / 15}, .precision = ListedTimePrecision::Day})
        );
    }

    TEST_F(ListingTimeOffsetTests, TheLineOfAStatIsMadeUtcToo)
    {
        const auto dialect = std::make_shared<ServerDialect>();
        dialect->learnStatusListsDots(Support::Works);
        Script script{};
        script.reply("220 Ready")
            .expect("STAT", "/directory/winter.txt")
            .reply("213-Status follows:\r\n" + std::string{winterAheadByOne_} + "213 End of status\r\n")
            .expect("MDTM", "/directory/winter.txt")
            .reply("213 20260115120000")
            .expectDisconnect();
        const auto connection = plainConnection(std::move(script));
        auto session = sessionOf(connection);
        session.dialect = dialect;
        session.transfer.listingTimeOffset = offset_;

        const auto entry =
            run(connection,
                [session]() -> asio::awaitable<EntryResult>
                {
                    co_return co_await lstatPath(session, "/directory/winter.txt");
                });
        ASSERT_TRUE(entry) << entry.error().toString();
        EXPECT_EQ(
            entry->listedTime,
            (ListedTime{.time = winter_ + std::chrono::hours{12}, .precision = ListedTimePrecision::Minute})
        );
    }

    TEST_F(ListingTimeOffsetTests, AConnectionLostWhileMeasuringFailsTheListing)
    {
        Script script{};
        script.reply("220 Ready");
        listingOf(enters(script, "/"), "LIST", "", std::string{winterAheadByOne_});
        script.expect("MDTM", "/winter.txt").resetControl();
        const auto connection = plainConnection(std::move(script));

        EXPECT_FALSE(listUtc(connection, "/")) << "times of an unknown zone would be taken for UTC";
        EXPECT_EQ(offset_->known(), std::nullopt);
    }
}
