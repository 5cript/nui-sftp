#pragma once

#include <ids/ids.hpp>
#include <shared_data/shared_data.hpp>
#include <utility/describe.hpp>

#include <cstdint>
#include <vector>

namespace SharedData
{
    /**
     * @brief How many operations the queue of a session holds when the app closes, the document saves left out.
     */
    struct SessionOperations
    {
        Ids::SessionId sessionId{};
        std::uint32_t operations{0};
    };
    BOOST_DESCRIBE_STRUCT(SessionOperations, (), (sessionId, operations))

    /**
     * @brief The operations the app's close asks about: those of each session's queue, sessions without any left out,
     *        and those of the local operation queue.
     */
    struct OperationsAtClose
    {
        std::vector<SessionOperations> sessions{};
        std::uint32_t local{0};
    };
    BOOST_DESCRIBE_STRUCT(OperationsAtClose, (), (sessions, local))
}
