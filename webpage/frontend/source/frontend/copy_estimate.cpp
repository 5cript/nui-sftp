#include <frontend/copy_estimate.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <cmath>

namespace NuiSftpPage
{
    namespace
    {
        constexpr double megabitsPerGigabyte = 8000.0;
        constexpr double megabytesPerGigabyte = 1000.0;
        constexpr long long secondsPerMinute = 60;
        constexpr long long minutesPerHour = 60;
        constexpr long long hoursPerDay = 24;
        /**
         * @brief Up to here seconds say more than minutes.
         */
        constexpr double longestInSeconds = 90.0;

        std::string twoUnits(long long value, long long perUnit, char const* large, char const* small)
        {
            auto const rest = value % perUnit;
            if (rest == 0)
                return fmt::format("{} {}", value / perUnit, large);
            return fmt::format("{} {} {} {}", value / perUnit, large, rest, small);
        }
    }

    CopyEstimate estimateCopy(CopyConditions const& conditions)
    {
        return {
            .download = conditions.gigabytes * megabitsPerGigabyte / conditions.downloadMegabits,
            .upload = conditions.gigabytes * megabitsPerGigabyte / conditions.uploadMegabits,
            .onServer = conditions.gigabytes * megabytesPerGigabyte / conditions.diskMegabytes,
        };
    }

    std::string describeDuration(double seconds)
    {
        if (seconds < 1.0)
            return "under 1 s";
        if (seconds < longestInSeconds)
            return fmt::format("{} s", std::llround(seconds));
        auto const minutes = std::llround(seconds / static_cast<double>(secondsPerMinute));
        if (minutes < minutesPerHour)
            return fmt::format("{} min", minutes);
        if (minutes < minutesPerHour * hoursPerDay)
            return twoUnits(minutes, minutesPerHour, "h", "min");
        return twoUnits(std::llround(static_cast<double>(minutes) / minutesPerHour), hoursPerDay, "d", "h");
    }

    double roundToTwoDigits(double value)
    {
        auto const unit = std::pow(10.0, std::max(0.0, std::floor(std::log10(value)) - 1.0));
        return std::round(value / unit) * unit;
    }
}
