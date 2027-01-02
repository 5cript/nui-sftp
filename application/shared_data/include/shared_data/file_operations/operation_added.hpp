#pragma once

#include <ids/ids.hpp>
#include <shared_data/shared_data.hpp>
#include <shared_data/file_operations/operation_type.hpp>
#include <shared_data/file_operations/operation_mode.hpp>
#include <utility/describe.hpp>
#include <paths/paths.hpp>

#include <nlohmann/json.hpp>

namespace SharedData
{
    struct OperationAdded
    {
        Ids::OperationId operationId;
        OperationType type;
        OperationMode mode{OperationMode::Queued};
        bool insertRefresh{false};
        std::optional<std::uint64_t> totalBytes{std::nullopt};
        std::optional<Paths::LocalPath> localPath{};
        std::optional<Paths::RemotePath> remotePath{};
        /**
         * @brief The remote item before a rename, or the directory the items of a copy or move within the server come
         *        from.
         */
        std::optional<Paths::RemotePath> source{};
        /** @brief Where the remote item ends up, or the directory the items go to. */
        std::optional<Paths::RemotePath> destination{};
        /** @brief The operation scans before it starts its own work. */
        std::optional<bool> scanPhase{};
        /** @brief Single transfers: whether the destination may be replaced, a resume asks for the same. */
        std::optional<bool> allowOverwrite{};
        /** @brief Local copies and moves only: the directory the items go to. */
        std::optional<Paths::LocalPath> localDestination{};
        /** @brief A transfer whose cancel can keep the partial files to continue later, no archive. */
        bool canKeepPartialFiles{false};
        /** @brief At the front of the priority queue, behind the others there that queued first: a document's save. */
        bool queuedFirst{false};
    };
    BOOST_DESCRIBE_STRUCT(
        OperationAdded,
        (),
        (operationId,
         type,
         mode,
         totalBytes,
         localPath,
         remotePath,
         source,
         destination,
         insertRefresh,
         scanPhase,
         allowOverwrite,
         localDestination,
         canKeepPartialFiles,
         queuedFirst)
    )
}