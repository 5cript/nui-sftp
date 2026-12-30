#pragma once

#include <backend/sftp/operation.hpp>
#include <ids/ids.hpp>
#include <shared_data/file_operations/bulk_delete_request.hpp>
#include <shared_data/file_operations/bulk_transfer_request.hpp>
#include <shared_data/file_operations/operation_mode.hpp>

#include <cstdint>
#include <string>
#include <utility>
#include <variant>
#include <vector>

/**
 * @brief The request a backup re-issues, its type picks the addBulk* path.
 */
using BulkResumeRequest =
    std::variant<SharedData::BulkDownloadRequest, SharedData::BulkUploadRequest, SharedData::BulkDeleteRequest>;

/**
 * @brief Entries and bytes of a bulk finished on an earlier connection. Its resumed card counts them as done, so it
 *        shows the whole bulk instead of a smaller one.
 */
struct BulkResumeProgress
{
    std::uint64_t entries{0};
    std::uint64_t bytes{0};
    /** @brief How many of @ref entries are at their destination. The others are in @ref leftOut. */
    std::uint64_t arrived{0};
    /**
     * @brief What cannot be transferred at all, by its source path. The resumed bulk does not find it again and lists
     *        it as failed.
     */
    std::vector<std::pair<std::string, Operation::Error>> leftOut{};
    /** @brief See Operation::leftSomethingOut. */
    bool leftSomethingOut{false};
};

/**
 * @brief Carries the state needed to re-enqueue a bulk operation against a
 *        replacement Session after a seamless reconnect.
 *
 *        One entry per frontend card. A transfer entry holds either the files
 *        of one bulk card or a single directory, so adopting it re-issues
 *        exactly that card under its own id.
 */
struct BulkResumeEntry
{
    BulkResumeRequest request;
    /** @brief What the bulk finished before the backup, left out of @ref request. */
    BulkResumeProgress finished{};
};
