#pragma once

#include <ids/ids.hpp>
#include <shared_data/shared_data.hpp>
#include <utility/describe.hpp>

#include <nlohmann/json.hpp>

#include <string>

namespace SharedData
{
    /**
     * @brief A transfer waits for another one to its destination, or goes on.
     */
    struct OperationWaits
    {
        Ids::OperationId operationId;
        bool waits{false};
        /** @brief What the other one transfers, empty when no single path tells it. */
        std::string source{};
    };
    BOOST_DESCRIBE_STRUCT(OperationWaits, (), (operationId, waits, source))
}
