#pragma once

namespace SharedData
{
    /** @brief The lowest transfer rate limit, in KiB/s. */
    inline constexpr int minimumTransferRateLimit = 10;

    /** @brief The highest transfer rate limit, in KiB/s: 2 GiB/s. */
    inline constexpr int maximumTransferRateLimit = 2 * 1024 * 1024;

    /**
     * @brief The transfer rate limit of a connection, shared by all of its transfers.
     */
    struct TransferRateLimits
    {
        /** @brief Off keeps the rates, nothing is held back. */
        bool enabled{false};
        /** @brief Highest download rate in KiB/s, 0 for no limit. */
        int downloadKibibytesPerSecond{0};
        /** @brief Highest upload rate in KiB/s, 0 for no limit. */
        int uploadKibibytesPerSecond{0};
    };
}
