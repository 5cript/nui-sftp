#include <frontend/opening/ride_schedule.hpp>

#include <frontend/tube/vector_math.hpp>

#include <algorithm>

namespace NuiSftpPage::Opening
{
    namespace
    {
        // The same number is in hero.css, which makes the section that long.
        constexpr float pixelsPerExcerpt = 560.0f;

        // The part of the flight in which the excerpts pass by.
        constexpr float cameraAtFirst = 0.19f;
        constexpr float cameraAfterLast = 0.72f;
    }

    RideSchedule::RideSchedule(std::size_t excerptCount)
        : excerptCount_{static_cast<float>(excerptCount)}
    {}

    void RideSchedule::setWay(float way)
    {
        constexpr float longest = 0.9f;
        way_ = std::max(way, 1.0f);
        length_ = std::min(longest, excerptCount_ * pixelsPerExcerpt / way_);
        start_ = (1.0f - length_) * cameraAtFirst / (1.0f - cameraAfterLast + cameraAtFirst);
    }

    float RideSchedule::cameraAt(float share) const
    {
        // Also without a ride, when there is no way to divide.
        if (share <= 0.0f)
            return 0.0f;
        auto const end = start_ + length_;
        if (share < start_)
            return cameraAtFirst * share / start_;
        if (share < end)
            return Tube::mix(cameraAtFirst, cameraAfterLast, (share - start_) / length_);
        return Tube::mix(cameraAfterLast, 1.0f, Tube::span(end, 1.0f, share));
    }

    float RideSchedule::passedAt(float share) const
    {
        return (share - start_) / length_ * excerptCount_;
    }

    float RideSchedule::shareOf(float pixels) const
    {
        return pixels / way_;
    }
}
