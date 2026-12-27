#pragma once

#include <ids/ids.hpp>
#include <shared_data/file_operations/bulk_delete_request.hpp>
#include <shared_data/file_operations/bulk_transfer_request.hpp>
#include <shared_data/file_operations/operation_mode.hpp>

#include <cstdint>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <variant>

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

/**
 * @brief The bulk operations that the connections of a Workspace did not finish, keyed by the id of their card. The next
 *        connection takes them out and queues them again, a card that goes discards its own. Thread-safe.
 */
class BulkResumeRegistry
{
  public:
    BulkResumeRegistry() = default;

    BulkResumeRegistry(BulkResumeRegistry const&) = delete;
    BulkResumeRegistry& operator=(BulkResumeRegistry const&) = delete;
    BulkResumeRegistry(BulkResumeRegistry&&) = delete;
    BulkResumeRegistry& operator=(BulkResumeRegistry&&) = delete;

    /** @brief Stores or replaces a backup keyed by @p operationId. */
    void store(Ids::OperationId const& operationId, BulkResumeEntry entry);

    /** @brief Pops the backup for @p operationId, if any.  Used by the
     *         adopt path when re-enqueueing into a new Session. */
    std::optional<BulkResumeEntry> take(Ids::OperationId const& operationId);

    /** @brief Drops the backup for @p operationId without consuming it.
     *         Used by the cleanup signal fired from the abandoned-session
     *         destructor. */
    void discard(Ids::OperationId const& operationId);

    /** @brief Test-/debug-only inspection of the current size. */
    std::size_t size() const;

  private:
    mutable std::mutex mutex_;
    std::unordered_map<Ids::OperationId, BulkResumeEntry, Ids::IdHash> entries_;
};
