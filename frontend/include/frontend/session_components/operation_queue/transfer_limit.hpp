#pragma once

#include <shared_data/transfer_rate_limits.hpp>

#include <script-nui-components/slider_scale.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>

/**
 * @brief The transfer rate limit of a session as the operation queue shows and edits it. A rate is in KiB/s, units
 *        count in 1024 and are labelled like the speeds on the cards.
 */
namespace TransferLimit
{
    /** @brief The rate of a direction without a limit. */
    inline constexpr int noLimit = 0;

    /** @brief The lowest limit, in KiB/s. */
    inline constexpr int minimumRate = SharedData::minimumTransferRateLimit;

    /** @brief The highest limit, in KiB/s: 2 GiB/s. */
    inline constexpr int maximumRate = SharedData::maximumTransferRateLimit;

    /** @brief The positions 0..steps of the slider run from the lowest to the highest limit. */
    inline constexpr ScriptNuiComponents::LogarithmicSliderScale sliderScale{
        .minimum = minimumRate,
        .maximum = maximumRate,
        .steps = 100,
    };

    /** @brief The right end of the slider, one position past the scale. */
    inline constexpr int noLimitPosition = sliderScale.steps + 1;

    /**
     * @brief The limit of a session.
     */
    struct Limits
    {
        /** @brief Off keeps the rates, nothing is held back. */
        bool enabled{false};
        /** @brief In KiB/s, or noLimit. */
        int download{noLimit};
        /** @brief In KiB/s, or noLimit. */
        int upload{noLimit};

        bool operator==(Limits const&) const = default;
    };

    /**
     * @brief The units a rate is entered in.
     */
    enum class Unit : std::size_t
    {
        Kilobytes,
        Megabytes,
        Gigabytes,
    };

    inline constexpr std::array<Unit, 3> units{Unit::Kilobytes, Unit::Megabytes, Unit::Gigabytes};
    inline constexpr std::array<std::string_view, 3> unitLabels{"KB/s", "MB/s", "GB/s"};
    inline constexpr std::array<int, 3> unitSizes{1, 1024, 1024 * 1024};

    inline std::string_view label(Unit unit)
    {
        return unitLabels[static_cast<std::size_t>(unit)];
    }

    /**
     * @brief How many KiB/s one of @p unit is.
     */
    inline int size(Unit unit)
    {
        return unitSizes[static_cast<std::size_t>(unit)];
    }

    /**
     * @brief The unit with @p unitLabel, none for a text that labels no unit.
     */
    inline std::optional<Unit> unitOf(std::string_view unitLabel)
    {
        const auto found = std::ranges::find(unitLabels, unitLabel);
        if (found == unitLabels.end())
            return std::nullopt;
        return units[static_cast<std::size_t>(found - unitLabels.begin())];
    }

    /**
     * @brief The largest unit @p rate is at least one of.
     */
    inline Unit naturalUnit(int rate)
    {
        if (rate >= size(Unit::Gigabytes))
            return Unit::Gigabytes;
        if (rate >= size(Unit::Megabytes))
            return Unit::Megabytes;
        return Unit::Kilobytes;
    }

    /**
     * @brief The limit nearest to @p rate KiB/s.
     */
    inline int limitNearest(double rate)
    {
        return static_cast<int>(
            std::lround(std::clamp(rate, static_cast<double>(minimumRate), static_cast<double>(maximumRate)))
        );
    }

    /**
     * @brief The rate of a stored value: no limit for a missing one or one that is no rate, else the nearest limit.
     */
    inline int storedRate(std::optional<int> stored)
    {
        if (!stored || *stored <= noLimit)
            return noLimit;
        return limitNearest(*stored);
    }

    /**
     * @brief A tick of the slider: a round rate with the text under its mark.
     */
    struct Tick
    {
        int rate{noLimit};
        std::string_view label{};
    };

    inline constexpr std::array<Tick, 6> ticks{
        Tick{10, "10K"},
        Tick{100, "100K"},
        Tick{1024, "1M"},
        Tick{10 * 1024, "10M"},
        Tick{100 * 1024, "100M"},
        Tick{1024 * 1024, "1G"},
    };

    /** @brief The text under the right end of the slider. */
    inline constexpr std::string_view noLimitTickLabel = "\xE2\x88\x9E";

    /**
     * @brief The slider position of @p rate, the right end for no limit.
     */
    inline int positionOf(int rate)
    {
        if (rate == noLimit)
            return noLimitPosition;
        return sliderScale.positionOf(rate);
    }

    /**
     * @brief @p value with two significant digits.
     */
    inline double roundedToTwoDigits(double value)
    {
        const double magnitude = std::pow(10.0, std::floor(std::log10(value)) - 1.0);
        return std::round(value / magnitude) * magnitude;
    }

    /**
     * @brief The rate at a slider position: the rate of a tick on its mark, between the marks a rate of two
     *        digits in its unit, so the slider gives 1.2 MB/s and not 1234 KB/s.
     */
    inline int rateAt(int position)
    {
        if (position > sliderScale.steps)
            return noLimit;
        const auto tick = std::ranges::find_if(ticks, [position](Tick const& each) {
            return positionOf(each.rate) == position;
        });
        if (tick != ticks.end())
            return tick->rate;
        const double exact = sliderScale.valueAt(position);
        const int unitSize = size(naturalUnit(limitNearest(exact)));
        return limitNearest(roundedToTwoDigits(exact / unitSize) * unitSize);
    }

    /**
     * @brief @p rate as the number of a field next to @p unit, with three significant digits at most. Empty for no
     *        limit.
     */
    inline std::string numberText(int rate, Unit unit)
    {
        if (rate == noLimit)
            return {};
        const double value = static_cast<double>(rate) / size(unit);
        const int decimals = std::clamp(2 - static_cast<int>(std::floor(std::log10(value))), 0, 6);
        std::string text = fmt::format("{:.{}f}", value, decimals);
        if (text.find('.') == std::string::npos)
            return text;
        text.erase(text.find_last_not_of('0') + 1);
        if (text.back() == '.')
            text.pop_back();
        return text;
    }

    /**
     * @brief The rate a field with @p text next to @p unit asks for: no limit for an empty field or a zero, the
     *        nearest limit for a number, none for any other text. A number is digits with at most one decimal
     *        mark, a point or a comma.
     */
    inline std::optional<int> rateFrom(std::string const& text, Unit unit)
    {
        if (text.empty())
            return noLimit;
        std::string number = text;
        std::ranges::replace(number, ',', '.');
        const bool digitsAndMarks = std::ranges::all_of(number, [](char character) {
            return std::isdigit(static_cast<unsigned char>(character)) != 0 || character == '.';
        });
        if (!digitsAndMarks || std::ranges::count(number, '.') > 1 || number == ".")
            return std::nullopt;
        const double value = std::strtod(number.c_str(), nullptr);
        if (value == 0.0)
            return noLimit;
        return limitNearest(value * size(unit));
    }

    /**
     * @brief A limit as a text in its natural unit, like "2 MB/s". Not for noLimit.
     */
    inline std::string rateText(int rate)
    {
        const Unit unit = naturalUnit(rate);
        return fmt::format("{} {}", numberText(rate, unit), label(unit));
    }

    /**
     * @brief The translated texts of the button.
     */
    struct ButtonTexts
    {
        /** @brief The limit is switched off. */
        std::string off{};
        /** @brief Switched on without a rate in either direction. */
        std::string noneSet{};
    };

    /**
     * @brief What the button of the queue says: the limited directions, a direction without a limit is left out.
     */
    inline std::string buttonText(Limits const& limits, ButtonTexts const& texts)
    {
        if (!limits.enabled)
            return texts.off;
        if (limits.download == noLimit && limits.upload == noLimit)
            return texts.noneSet;
        if (limits.upload == noLimit)
            return fmt::format("\xE2\x86\x93 {}", rateText(limits.download));
        if (limits.download == noLimit)
            return fmt::format("\xE2\x86\x91 {}", rateText(limits.upload));
        return fmt::format("\xE2\x86\x93 {}   \xE2\x86\x91 {}", rateText(limits.download), rateText(limits.upload));
    }
}
