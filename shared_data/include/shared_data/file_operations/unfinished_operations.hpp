#pragma once

#include <ids/ids.hpp>
#include <shared_data/shared_data.hpp>
#include <utility/describe.hpp>

#include <vector>

namespace SharedData
{
    /**
     * @brief What is to become of an operation that did not finish, None when nothing is left of it. The backend
     *        decides it, a card shows it:
     *        Interrupted lost its connection and waits for one that goes on with it,
     *        Resuming is being queued again on a new one,
     *        Kept is a transfer the user canceled that can continue its partial files,
     *        Stopped is one that can continue too but left no partial files,
     *        ToDelete has partial files on a server that go once a connection can delete them.
     */
    BOOST_DEFINE_ENUM_CLASS(
        UnfinishedState,
        None,
        Interrupted,
        Resuming,
        Kept,
        Stopped,
        ToDelete
    )

    struct UnfinishedOperationState
    {
        Ids::OperationId operationId{};
        UnfinishedState state{UnfinishedState::None};
    };
    BOOST_DESCRIBE_STRUCT(UnfinishedOperationState, (), (operationId, state))

    struct UnfinishedOperationStates
    {
        std::vector<UnfinishedOperationState> operations{};
    };
    BOOST_DESCRIBE_STRUCT(UnfinishedOperationStates, (), (operations))
}
