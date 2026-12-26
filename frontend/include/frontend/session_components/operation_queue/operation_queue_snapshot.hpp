#pragma once

#include <frontend/resumable_op.hpp>
#include <frontend/session_components/operation_queue/transfer_limit.hpp>

#include <shared_data/file_operations/bulk_delete_progress.hpp>
#include <shared_data/file_operations/bulk_progress.hpp>
#include <shared_data/file_operations/operation_added.hpp>
#include <shared_data/file_operations/operation_error.hpp>
#include <shared_data/file_operations/operation_state.hpp>
#include <shared_data/file_operations/scan_progress.hpp>
#include <shared_data/file_operations/transfer_progress.hpp>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

/**
 * @brief The last progress the backend reported for an operation.
 */
using OperationProgress = std::
    variant<std::monostate, SharedData::TransferProgress, SharedData::BulkProgress, SharedData::BulkDeleteProgress>;

/**
 * @brief A card of an operation queue with what it takes to show it again.
 */
struct OperationCardSnapshot
{
    SharedData::OperationAdded added{};
    SharedData::OperationState state{SharedData::OperationState::NotStarted};
    std::optional<SharedData::ScanProgress> scanProgress{};
    OperationProgress progress{};
    /** @brief Where the bar stopped and its maximum. */
    std::pair<std::int64_t, std::int64_t> barPosition{0, 0};
    std::chrono::steady_clock::time_point completionTime{};
    std::optional<SharedData::OperationError> error{};
    std::vector<std::pair<std::string, SharedData::OperationError>> failedEntries{};
    bool keptPartialFiles{false};
    /** @brief Whether the queue lists it, a failed one stays in the failed list after it left the queue. */
    bool isListed{true};
    bool isInFailedList{false};
    /** @brief How a new connection starts the operation again, nothing for one that ended or cannot be repeated. */
    std::optional<ResumableOp> resumable{};
};

/**
 * @brief The state of the operation queue of a session that is replaced by another one of the same tab.
 */
struct OperationQueueSnapshot
{
    /** @brief In the order they are listed in. */
    std::vector<OperationCardSnapshot> cards{};
    bool paused{false};
    bool autoClean{false};
    TransferLimit::Limits transferLimit{};
    int activeTab{0};
};
