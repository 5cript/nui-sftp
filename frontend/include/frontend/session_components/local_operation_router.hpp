#pragma once

#include <ids/ids.hpp>
#include <shared_data/file_operations/bulk_delete_progress.hpp>
#include <shared_data/file_operations/bulk_progress.hpp>
#include <shared_data/file_operations/operation_added.hpp>
#include <shared_data/file_operations/scan_progress.hpp>

#include <nui/frontend/val.hpp>
#include <nui/rpc.hpp>

#include <optional>
#include <unordered_map>
#include <vector>

class OperationQueue;

/**
 * @brief Shows the operations of the backend's LocalOperationQueue, which belong to no connection, in the operation
 *        queues of the session tabs.
 *
 * An operation belongs to the tab that started it, whatever session the tab shows: its events go to the queue attached
 * for the tab. What ends while the tab has no queue is reported as a notification.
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
     * @brief The operations of @p tab show in @p queue from now on, also those that run already.
     */
    void attach(Ids::SessionTabId const& tab, OperationQueue& queue);

    /**
     * @brief @p queue goes away. Another one that took its place for @p tab stays.
     */
    void detach(Ids::SessionTabId const& tab, OperationQueue const& queue);

    /**
     * @brief The events of @p operationId go to the queue of @p tab. Call before the operation is queued.
     */
    void expect(Ids::OperationId const& operationId, Ids::SessionTabId const& tab);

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
        Ids::SessionTabId tab{};
        std::optional<SharedData::OperationAdded> added{};
        std::optional<SharedData::ScanProgress> scanProgress{};
        std::optional<SharedData::BulkDeleteProgress> deleteProgress{};
        std::optional<SharedData::BulkProgress> copyProgress{};
    };

    void onOperationAdded(SharedData::OperationAdded const& added);
    void onScanProgress(SharedData::ScanProgress const& progress);
    void onDeleteProgress(SharedData::BulkDeleteProgress const& progress);
    void onCopyProgress(SharedData::BulkProgress const& progress);
    void onOperationCompleted(Nui::val val);

    /**
     * @brief Shows the card of @p routed in @p queue as far as its operation got.
     */
    static void show(Routed const& routed, OperationQueue& queue);

    /**
     * @brief The queue that shows the operations of @p tab, nullptr without any.
     */
    OperationQueue* queueOf(Ids::SessionTabId const& tab) const;

    std::unordered_map<Ids::SessionTabId, OperationQueue*, Ids::IdHash> queues_{};
    std::unordered_map<Ids::OperationId, Routed, Ids::IdHash> routed_{};
    std::vector<Nui::RpcClient::AutoUnregister> registrations_{};
};
