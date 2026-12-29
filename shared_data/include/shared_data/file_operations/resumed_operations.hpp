#pragma once

#include <ids/ids.hpp>
#include <shared_data/file_operations/operation_error.hpp>
#include <shared_data/file_operations/unfinished_operations.hpp>
#include <shared_data/shared_data.hpp>
#include <utility/describe.hpp>

#include <vector>

namespace SharedData
{
    /**
     * @brief An interrupted operation that a connection could not go on with.
     */
    struct RefusedResume
    {
        Ids::OperationId operationId{};
        OperationError error{};
    };
    BOOST_DESCRIBE_STRUCT(RefusedResume, (), (operationId, error))

    /**
     * @brief What became of the interrupted operations that a new connection was to go on with. Those in no list are
     *        queued again, or still wait for a connection when this one could take none.
     */
    struct ResumedOperations
    {
        /** @brief They stay interrupted, and can be tried again. */
        std::vector<RefusedResume> refused{};
        /**
         * @brief Nothing can go on with them: a scan, an archive transfer, a copy or move within the server, the save
         *        of a document.
         */
        std::vector<Ids::OperationId> ended{};
        /** @brief The user canceled them before they could be queued. */
        std::vector<UnfinishedOperationState> canceled{};
        /** @brief Deletes, which stay interrupted until the user continues them. */
        std::vector<Ids::OperationId> toConfirm{};
    };
    BOOST_DESCRIBE_STRUCT(ResumedOperations, (), (refused, ended, canceled, toConfirm))
}
