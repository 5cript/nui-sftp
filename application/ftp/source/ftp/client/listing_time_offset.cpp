#include <ftp/client/listing_time_offset.hpp>

namespace FileTransferProtocol
{
    std::optional<std::chrono::minutes> ListingTimeOffset::known() const
    {
        std::scoped_lock lock{mutex_};
        return offset_;
    }

    void ListingTimeOffset::remember(std::chrono::minutes offset)
    {
        std::scoped_lock lock{mutex_};
        offset_ = offset;
    }

    void ListingTimeOffset::countFailure()
    {
        std::scoped_lock lock{mutex_};
        ++failures_;
        if (!offset_ && failures_ >= failuresUntilUtc)
            offset_ = std::chrono::minutes{0};
    }

    void ListingTimeOffset::forget()
    {
        std::scoped_lock lock{mutex_};
        offset_.reset();
        failures_ = 0u;
    }

    std::optional<std::chrono::minutes>
    listingTimeOffsetBetween(std::chrono::local_seconds listed, std::chrono::sys_seconds modified)
    {
        using namespace std::chrono_literals;
        using QuarterHours = std::chrono::duration<std::chrono::minutes::rep, std::ratio<900>>;
        constexpr std::chrono::minutes furthestWest = -12h;
        constexpr std::chrono::minutes furthestEast = 14h;
        // A listing may round the seconds it leaves out.
        constexpr auto rounding = 1min;

        const auto difference = std::chrono::floor<std::chrono::minutes>(listed.time_since_epoch()) -
            std::chrono::floor<std::chrono::minutes>(modified.time_since_epoch());
        const std::chrono::minutes offset = std::chrono::round<QuarterHours>(difference);
        if (std::chrono::abs(difference - offset) > rounding || offset < furthestWest || offset > furthestEast)
            return std::nullopt;
        return offset;
    }
}
