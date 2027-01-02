#pragma once

#include <ids/ids.hpp>
#include <shared_data/shared_data.hpp>
#include <utility/describe.hpp>

#include <nlohmann/json.hpp>

#include <string>

namespace SharedData
{
    /**
     * @brief What became of an operation that another one waits for:
     *        Running or queued, the other one goes on by itself,
     *        Interrupted lost its connection, it ends once it was continued or canceled,
     *        Failed, also in part. The other one would delete what it did not get done, so the user has to decide.
     */
    BOOST_DEFINE_ENUM_CLASS(AwaitedState, Running, Interrupted, Failed)

    /**
     * @brief An operation waits for another one that uses the same files, or goes on.
     */
    struct OperationWaits
    {
        Ids::OperationId operationId;
        bool waits{false};
        /** @brief What the other one works on, empty when no single path tells it. */
        std::string source{};
        AwaitedState state{AwaitedState::Running};
    };
    BOOST_DESCRIBE_STRUCT(OperationWaits, (), (operationId, waits, source, state))
}
