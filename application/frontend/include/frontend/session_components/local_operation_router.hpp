#pragma once

#include <ids/ids.hpp>
#include <shared_data/file_operations/bulk_delete_progress.hpp>
#include <shared_data/file_operations/bulk_progress.hpp>
#include <shared_data/file_operations/operation_added.hpp>
#include <shared_data/file_operations/operation_waits.hpp>
#include <shared_data/file_operations/scan_progress.hpp>

#include <nui/frontend/val.hpp>
#include <nui/rpc.hpp>

#include <optional>
#include <unordered_map>
#include <vector>

class OperationQueue;

/**
 * @brief Shows the operations of the backend's LocalOperationQueue, which belong to no connection, in the operation
 *        queues of the workspaces.
 *
 * An operation belongs to the workspace that started it, whatever session that shows: its events go to the queue
 * attached for the workspace. What ends while that has no queue on the page is reported as a notification.
 */
class LocalOperationRouter
{
  public:
    static LocalOperationRouter& instance();

    LocalOperationRouter(LocalOperationRouter const&) = delete;
    LocalOperationRouter& operator=(LocalOperationRouter const&) = delete;
    LocalOperationRouter(LocalOperationRouter&&) = delete;
    LocalOperationRouter& operator=(LocalOperationRouter&&) = delete;
    ~LocalOperationRouter() = default;

    /**
     * @brief The operations of @p workspace show in @p queue from now on, also those that run already.
     */
    void attach(Ids::WorkspaceId const& workspace, OperationQueue& queue);

    /**
     * @brief @p queue goes away. Another one that took its place for @p workspace stays.
     */
    void detach(Ids::WorkspaceId const& workspace, OperationQueue const& queue);

    /**
     * @brief The events of @p operationId go to the queue of @p workspace. Call before the operation is queued.
     */
    void expect(Ids::OperationId const& operationId, Ids::WorkspaceId const& workspace);

    /**
     * @brief Drops @p operationId, which was not queued.
     */
    void forget(Ids::OperationId const& operationId);

    /**
     * @brief Cancels the local operations among @p operationIds. Their cards stay and hear of the end.
     */
    void cancel(std::vector<Ids::OperationId> const& operationIds);

  private:
    LocalOperationRouter();

    struct Routed
    {
        Ids::WorkspaceId workspace{};
        std::optional<SharedData::OperationAdded> added{};
        std::optional<SharedData::ScanProgress> scanProgress{};
        std::optional<SharedData::BulkDeleteProgress> deleteProgress{};
        std::optional<SharedData::BulkProgress> copyProgress{};
        std::optional<SharedData::OperationWaits> waits{};
    };

    void onOperationAdded(SharedData::OperationAdded const& added);
    void onScanProgress(SharedData::ScanProgress const& progress);
    void onDeleteProgress(SharedData::BulkDeleteProgress const& progress);
    void onCopyProgress(SharedData::BulkProgress const& progress);
    void onOperationWaits(SharedData::OperationWaits const& waits);
    void onOperationCompleted(Nui::val val);

    /**
     * @brief Shows the card of @p routed in @p queue as far as its operation got.
     */
    static void show(Routed const& routed, OperationQueue& queue);

    /**
     * @brief The queue that shows the operations of @p workspace, nullptr without any.
     */
    OperationQueue* queueOf(Ids::WorkspaceId const& workspace) const;

    std::unordered_map<Ids::WorkspaceId, OperationQueue*, Ids::IdHash> queues_{};
    std::unordered_map<Ids::OperationId, Routed, Ids::IdHash> routed_{};
    std::vector<Nui::RpcClient::AutoUnregister> registrations_{};
};
