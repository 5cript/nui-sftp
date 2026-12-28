#pragma once

#include <ids/ids.hpp>
#include <shared_data/shared_data.hpp>
#include <utility/describe.hpp>

#include <nlohmann/json.hpp>

#include <string>

namespace SharedData
{
    /**
     * @brief An operation waits for another one that uses the same files, or goes on.
     */
    struct OperationWaits
    {
        Ids::OperationId operationId;
        bool waits{false};
        /** @brief What the other one works on, empty when no single path tells it. */
        std::string source{};
    };
    BOOST_DESCRIBE_STRUCT(OperationWaits, (), (operationId, waits, source))
}
