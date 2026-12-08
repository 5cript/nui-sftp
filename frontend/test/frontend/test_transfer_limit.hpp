#pragma once

#include <frontend/session_components/operation_queue/transfer_limit.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>

namespace TransferLimit::Test
{
    namespace TransferLimitTestDetail
    {
        inline constexpr int megabyte = 1024;
        inline constexpr int gigabyte = 1024 * 1024;

        inline ButtonTexts texts()
        {
            return ButtonTexts{.off = "Limit off", .noneSet = "No limit set"};
        }
    }

    TEST(TransferLimitTests, TheEndsOfTheSliderAreTheLowestAndTheHighestLimit)
    {
        EXPECT_EQ(rateAt(0), minimumRate);
        EXPECT_EQ(rateAt(sliderScale.steps), maximumRate);
    }

    TEST(TransferLimitTests, ThePositionPastTheScaleIsNoLimit)
    {
        EXPECT_EQ(rateAt(noLimitPosition), noLimit);
        EXPECT_EQ(positionOf(noLimit), noLimitPosition);
    }

    TEST(TransferLimitTests, TheRateGrowsWithEveryPosition)
    {
        for (int position = 1; position <= sliderScale.steps; ++position)
            EXPECT_GT(rateAt(position), rateAt(position - 1)) << "position " << position;
    }

    TEST(TransferLimitTests, TheSliderStaysWhereItWasLeft)
    {
        for (int position = 0; position <= noLimitPosition; ++position)
            EXPECT_EQ(positionOf(rateAt(position)), position) << "position " << position;
    }

    TEST(TransferLimitTests, TheThumbOnATickGivesTheRateOfTheTick)
    {
        for (auto const& tick : ticks)
            EXPECT_EQ(rateAt(positionOf(tick.rate)), tick.rate) << tick.label;
    }

    TEST(TransferLimitTests, TheTicksAreAtDifferentPositions)
    {
        for (std::size_t index = 1; index < ticks.size(); ++index)
            EXPECT_GT(positionOf(ticks[index].rate), positionOf(ticks[index - 1].rate)) << ticks[index].label;
        EXPECT_GT(noLimitPosition, positionOf(ticks.back().rate));
    }

    TEST(TransferLimitTests, ARateBetweenTheTicksHasTwoDigitsInItsUnit)
    {
        using namespace TransferLimitTestDetail;

        for (int position = 0; position <= sliderScale.steps; ++position)
        {
            const int rate = rateAt(position);
            const Unit unit = naturalUnit(rate);
            const std::string number = numberText(rate, unit);
            const auto digits = std::ranges::count_if(number, [](char character) {
                return character != '.' && character != '0';
            });
            EXPECT_LE(digits, 2) << rateText(rate) << " at position " << position;
        }
    }

    TEST(TransferLimitTests, TheNaturalUnitIsTheLargestTheRateFills)
    {
        using namespace TransferLimitTestDetail;

        EXPECT_EQ(naturalUnit(minimumRate), Unit::Kilobytes);
        EXPECT_EQ(naturalUnit(megabyte - 1), Unit::Kilobytes);
        EXPECT_EQ(naturalUnit(megabyte), Unit::Megabytes);
        EXPECT_EQ(naturalUnit(gigabyte - 1), Unit::Megabytes);
        EXPECT_EQ(naturalUnit(gigabyte), Unit::Gigabytes);
    }

    TEST(TransferLimitTests, AUnitIsFoundByItsLabel)
    {
        for (const Unit unit : units)
            EXPECT_EQ(unitOf(label(unit)), unit) << label(unit);
        EXPECT_EQ(unitOf("TB/s"), std::nullopt);
        EXPECT_EQ(unitOf(""), std::nullopt);
    }

    TEST(TransferLimitTests, TheNumberOfAFieldCountsInItsUnit)
    {
        using namespace TransferLimitTestDetail;

        EXPECT_EQ(numberText(512, Unit::Kilobytes), "512");
        EXPECT_EQ(numberText(2 * megabyte, Unit::Megabytes), "2");
        EXPECT_EQ(numberText(2 * megabyte, Unit::Kilobytes), "2048");
        EXPECT_EQ(numberText(megabyte + megabyte / 2, Unit::Megabytes), "1.5");
        EXPECT_EQ(numberText(100 * megabyte, Unit::Megabytes), "100");
        EXPECT_EQ(numberText(gigabyte + gigabyte / 4, Unit::Gigabytes), "1.25");
        EXPECT_EQ(numberText(512, Unit::Megabytes), "0.5");
    }

    TEST(TransferLimitTests, TheNumberOfAFieldHasThreeDigitsAtMost)
    {
        using namespace TransferLimitTestDetail;

        EXPECT_EQ(numberText(1264, Unit::Megabytes), "1.23");
        EXPECT_EQ(numberText(1049, Unit::Gigabytes), "0.001");
    }

    TEST(TransferLimitTests, TheFieldOfNoLimitIsEmpty)
    {
        for (const Unit unit : units)
            EXPECT_EQ(numberText(noLimit, unit), "") << label(unit);
    }

    TEST(TransferLimitTests, AFieldAsksForItsNumberInItsUnit)
    {
        using namespace TransferLimitTestDetail;

        EXPECT_EQ(rateFrom("500", Unit::Kilobytes), 500);
        EXPECT_EQ(rateFrom("2", Unit::Megabytes), 2 * megabyte);
        EXPECT_EQ(rateFrom("1.5", Unit::Gigabytes), gigabyte + gigabyte / 2);
        EXPECT_EQ(rateFrom("0.5", Unit::Megabytes), 512);
        EXPECT_EQ(rateFrom(".5", Unit::Megabytes), 512);
    }

    TEST(TransferLimitTests, AFieldTakesACommaAsItsDecimalMark)
    {
        using namespace TransferLimitTestDetail;

        EXPECT_EQ(rateFrom("1,5", Unit::Megabytes), megabyte + megabyte / 2);
        EXPECT_EQ(rateFrom("1,5,0", Unit::Megabytes), std::nullopt);
    }

    TEST(TransferLimitTests, AnEmptyFieldOrAZeroAsksForNoLimit)
    {
        EXPECT_EQ(rateFrom("", Unit::Megabytes), noLimit);
        EXPECT_EQ(rateFrom("0", Unit::Megabytes), noLimit);
        EXPECT_EQ(rateFrom("0.0", Unit::Kilobytes), noLimit);
    }

    TEST(TransferLimitTests, ANumberOutsideTheLimitsAsksForTheNearestLimit)
    {
        EXPECT_EQ(rateFrom("1", Unit::Kilobytes), minimumRate);
        EXPECT_EQ(rateFrom("0.001", Unit::Megabytes), minimumRate);
        EXPECT_EQ(rateFrom("500", Unit::Gigabytes), maximumRate);
        EXPECT_EQ(rateFrom(std::string(400, '9'), Unit::Gigabytes), maximumRate);
    }

    TEST(TransferLimitTests, ATextThatIsNoRateAsksForNothing)
    {
        EXPECT_EQ(rateFrom("fast", Unit::Megabytes), std::nullopt);
        EXPECT_EQ(rateFrom("2 MB", Unit::Megabytes), std::nullopt);
        EXPECT_EQ(rateFrom("-1", Unit::Megabytes), std::nullopt);
        EXPECT_EQ(rateFrom("nan", Unit::Megabytes), std::nullopt);
        EXPECT_EQ(rateFrom("inf", Unit::Megabytes), std::nullopt);
        EXPECT_EQ(rateFrom(" 2", Unit::Megabytes), std::nullopt);
        EXPECT_EQ(rateFrom("+2", Unit::Megabytes), std::nullopt);
        EXPECT_EQ(rateFrom("0x10", Unit::Megabytes), std::nullopt);
        EXPECT_EQ(rateFrom("1e3", Unit::Megabytes), std::nullopt);
        EXPECT_EQ(rateFrom(".", Unit::Megabytes), std::nullopt);
    }

    TEST(TransferLimitTests, AStoredValueThatIsNoRateIsNoLimit)
    {
        EXPECT_EQ(storedRate(std::nullopt), noLimit);
        EXPECT_EQ(storedRate(0), noLimit);
        EXPECT_EQ(storedRate(-5), noLimit);
    }

    TEST(TransferLimitTests, AStoredRateIsTheNearestLimit)
    {
        EXPECT_EQ(storedRate(2048), 2048);
        EXPECT_EQ(storedRate(1), minimumRate);
        EXPECT_EQ(storedRate(maximumRate + 1), maximumRate);
    }

    TEST(TransferLimitTests, ARateReadsInItsNaturalUnit)
    {
        using namespace TransferLimitTestDetail;

        EXPECT_EQ(rateText(500), "500 KB/s");
        EXPECT_EQ(rateText(2 * megabyte), "2 MB/s");
        EXPECT_EQ(rateText(megabyte + megabyte / 2), "1.5 MB/s");
        EXPECT_EQ(rateText(maximumRate), "2 GB/s");
    }

    TEST(TransferLimitTests, TheButtonOfALimitThatIsOffSaysSo)
    {
        using namespace TransferLimitTestDetail;

        EXPECT_EQ(buttonText(Limits{}, texts()), "Limit off");
        EXPECT_EQ(buttonText(Limits{.enabled = false, .download = 2 * megabyte, .upload = 500}, texts()), "Limit off");
    }

    TEST(TransferLimitTests, TheButtonNamesBothLimitedDirections)
    {
        using namespace TransferLimitTestDetail;

        EXPECT_EQ(
            buttonText(Limits{.enabled = true, .download = 2 * megabyte, .upload = 500}, texts()),
            "\xE2\x86\x93 2 MB/s   \xE2\x86\x91 500 KB/s"
        );
    }

    TEST(TransferLimitTests, TheButtonLeavesOutADirectionWithoutALimit)
    {
        using namespace TransferLimitTestDetail;

        EXPECT_EQ(buttonText(Limits{.enabled = true, .download = 2 * megabyte}, texts()), "\xE2\x86\x93 2 MB/s");
        EXPECT_EQ(buttonText(Limits{.enabled = true, .upload = 500}, texts()), "\xE2\x86\x91 500 KB/s");
    }

    TEST(TransferLimitTests, TheButtonOfALimitWithoutRatesSaysSo)
    {
        using namespace TransferLimitTestDetail;

        EXPECT_EQ(buttonText(Limits{.enabled = true}, texts()), "No limit set");
    }
}
