#pragma once

#include <persistence/state_core.hpp>

#include <optional>

namespace Persistence
{
    struct QueueOptions : public DefaultMissingMember
    {
        std::optional<bool> autoRemoveCompletedOperations{std::nullopt};
        std::optional<bool> startInPausedState{std::nullopt};
        std::optional<int> liveQueuePageSize{std::nullopt};
        /** @brief Whether the transfer rate limit is on. The rates below stay while it is off. */
        std::optional<bool> transferLimitEnabled{std::nullopt};
        /** @brief Highest download rate of a session in KiB/s, absent or 0 for no limit. */
        std::optional<int> downloadLimitKibibytesPerSecond{std::nullopt};
        /** @brief Highest upload rate of a session in KiB/s, absent or 0 for no limit. */
        std::optional<int> uploadLimitKibibytesPerSecond{std::nullopt};
    };

    BOOST_DESCRIBE_STRUCT(
        QueueOptions,
        (),
        (autoRemoveCompletedOperations,
         startInPausedState,
         liveQueuePageSize,
         transferLimitEnabled,
         downloadLimitKibibytesPerSecond,
         uploadLimitKibibytesPerSecond)
    )
}