#pragma once

#include <persistence/state_holder.hpp>
#include <frontend/dialog/confirm_dialog.hpp>
#include <frontend/events/frontend_events.hpp>
#include <frontend/file_explorer/side_origin.hpp>
#include <frontend/session_components/operation_queue/cancel_all.hpp>
#include <frontend/session_components/operation_queue/server_operations.hpp>
#include <frontend/session_components/operation_queue/transfer_limit.hpp>

#include <shared_data/file_operations/partial_files_on_cancel.hpp>
#include <shared_data/file_operations/resumed_operations.hpp>
#include <shared_data/file_operations/unfinished_operations.hpp>
#include <shared_data/file_operations/transfer_progress.hpp>
#include <shared_data/file_operations/bulk_progress.hpp>
#include <shared_data/file_operations/bulk_delete_progress.hpp>
#include <shared_data/file_operations/scan_progress.hpp>
#include <shared_data/file_operations/operation_added.hpp>
#include <shared_data/file_operations/operation_type.hpp>
#include <shared_data/file_operations/operation_error_type.hpp>
#include <shared_data/file_operations/operation_waits.hpp>
#include <shared_data/file_operations/operation_error.hpp>
#include <shared_data/file_operations/operation_state.hpp>
#include <shared_data/file_operations/operation_completed.hpp>
#include <shared_data/file_operations/operations_reordered.hpp>
#include <shared_data/file_operations/bulk_transfer_request.hpp>
#include <shared_data/file_operations/local_copy_request.hpp>
#include <shared_data/file_operations/local_delete_request.hpp>
#include <shared_data/file_operations/archive_download_root.hpp>
#include <shared_data/is_paused.hpp>
#include <shared_data/unsafe_fast_mode_state.hpp>
#include <shared_data/error_or_success.hpp>
#include <shared_data/sync/diff_snapshot.hpp>

#include <frontend/components/svg/play.hpp>
#include <frontend/components/svg/pause.hpp>
#include <frontend/components/svg/download.hpp>
#include <frontend/components/svg/upload.hpp>
#include <frontend/components/svg/scan.hpp>
#include <frontend/components/svg/scan_animated.hpp>

#include <nui/event_system/observed_value.hpp>
#include <nui/frontend/element_renderer.hpp>
#include <utility/lifetime_token.hpp>
#include <roar/detail/pimpl_special_functions.hpp>

#include <chrono>
#include <functional>
#include <unordered_set>

/**
 * @brief The cards of the operations of a workspace, and its local operations, which need no connection. What runs on
 *        the server is up to the ServerOperations a connected session plugs in, see RemoteOperationQueue.
 */
class OperationQueue
{
  public:
    constexpr static std::chrono::seconds autoRemoveTime{5};

    struct Params
    {
        Persistence::StateHolder* stateHolder = nullptr;
        FrontendEvents* events = nullptr;
        /** @brief The workspace whose operations it shows, whatever connection that has. */
        Ids::WorkspaceId workspaceId{};
        /**
         * @brief The name of the session in the settings, which keeps queue options changed in the queue. Nothing for
         *        direct connects, which are not in the settings.
         */
        std::optional<std::string> persistenceSessionName{};
        /** @brief The resolved queue options of the session. */
        Persistence::QueueOptions queueOptions{};
        /** @brief Whether the queue of a new tab waits for the user to let it run. */
        bool startsPaused{false};
        ConfirmDialog* confirmDialog = nullptr;
        /** @brief Lists the sides of the file explorer again that show files an operation may have changed. */
        std::function<void(SideOrigin)> refreshSides{};
    };

    explicit OperationQueue(Params const& params);

    ROAR_PIMPL_SPECIAL_FUNCTIONS_NO_MOVE(OperationQueue);

    /**
     * @brief Takes the page size of @p options, which the settings may have changed since the queue was made.
     */
    void livePageSize(Persistence::QueueOptions const& options);

    /**
     * @brief @p server takes what the cards and buttons ask of the operations on the server, until disconnect().
     */
    void connect(ServerOperations& server);

    /**
     * @brief @p server ended with its connection. Its operations that did not end are interrupted, they wait for the
     *        next connection. Does nothing when another one is connected already.
     */
    void disconnect(ServerOperations const& server);

    /**
     * @brief What a new connection is asked about: the operations that ended with the last one and none resumed yet, in
     *        the order they run, and those whose partial files wait for their delete.
     */
    std::vector<Ids::OperationId> operationsToResume() const;

    /**
     * @brief What became of the operationsToResume() a connection was asked to go on with. A refused one stays
     *        interrupted: its card says why and can be continued, and the next connection tries again.
     */
    void onResumed(SharedData::ResumedOperations const& resumed);

    /**
     * @brief The cards of unfinished operations show what @p operations says is to become of them now. The card of a
     *        canceled transfer goes when nothing is left of it.
     */
    void onUnfinishedOperations(std::vector<SharedData::UnfinishedOperationState> const& operations);

    /**
     * @brief The card of a transfer shows that it waits for another one to its destination, or that it goes on.
     */
    void onOperationWaits(SharedData::OperationWaits const& waits);

    void closeMenus();

    bool shows(Ids::OperationId const& operationId) const;

    /**
     * @brief Whether the panel is on the page, without it nobody sees the cards.
     */
    bool isOnPage() const;
    void isOnPage(bool value);
    TransferLimit::Limits transferLimit() const;

    /**
     * @brief Queues the delete of local items with their content in the backend's local operation queue, as one
     *        operation whose card shows here and refreshes the local listing when it ends. With a directory among them
     *        it waits while this queue is paused.
     * @param onAck Gets the error when the backend refused it, nothing when it was queued.
     */
    void enqueueLocalDelete(
        SharedData::LocalDeleteRequest const& request,
        std::function<void(std::optional<std::string> const& error)> onAck
    );

    /**
     * @brief Queues the copy or move of local items in the backend's local operation queue, as one operation whose
     *        card shows here and refreshes the local listing when it ends. It waits while this queue is paused.
     *        @p onAck gets the error when the backend refused it, nothing when it was queued.
     */
    void enqueueLocalCopy(
        SharedData::LocalCopyRequest request,
        std::function<void(std::optional<std::string> const& error)> onAck
    );

    void addCompletionCallback(Ids::OperationId const& opId, std::function<void(bool success)> callback);

    /**
     * @brief Receives the entries a bulk operation could not transfer or delete with why: by source path and, for a
     *        prescanned bulk transfer, by entry index.
     */
    using FailedEntriesCallback = std::function<void(
        std::vector<std::pair<std::string, SharedData::OperationError>> const& failedEntries,
        std::vector<SharedData::IndexedFailure> const& indexedFailures
    )>;

    /** @brief Register a callback that receives the entries a bulk operation could not transfer or
     *         delete. Runs on completion, before the completion callback, because the final BulkProgress
     *         can arrive after the completion and is dropped then.
     */
    void addFailedEntriesCallback(Ids::OperationId const& opId, FailedEntriesCallback callback);
    /** @brief Register a callback that receives progress as a 0.0–1.0 fraction for an upload/download.
     *         Automatically removed when the operation completes.
     */
    void addTransferProgressCallback(Ids::OperationId const& opId, std::function<void(double fraction)> callback);
    /** @brief Register a callback that receives BulkProgress events for a bulk
     *         up/download or delete.  Keyed by the aggregate operation id: for
     *         bulk up/download this is entries[0]'s id (as surfaced via
     *         onEnqueued), for bulk delete it is the single aggregate id.
     *         Auto-erased when the bulk operation completes.
     */
    void addBulkProgressCallback(
        Ids::OperationId const& aggregateOpId,
        std::function<void(SharedData::BulkProgress const&)> callback
    );
    void unpause();
    /** @brief Observable pause state — observe() it to react to pause/unpause changes. */
    Nui::Observed<bool>& pausedState();

    /** @brief Drops every callback registered for @p opId, for an operation that was never queued. */
    void removeCallbacks(Ids::OperationId const& opId);

    /** @brief Shows a restore button in the queue header for a minimized SyncDialog.
     *         The button pulses once on call (and on subsequent calls) to catch the user's eye.
     *
     * @param onRestore Callback invoked when the user clicks the restore button.
     */
    void showMinimizedSync(std::function<void()> onRestore);

    /** @brief Hides the minimized-sync restore button (e.g. when the dialog is closed or reopened). */
    void hideMinimizedSync();

    // Events of the queues in the backend.
    void onOperationAdded(SharedData::OperationAdded const& added);
    void onTransferProgress(SharedData::TransferProgress const& progress);
    void onBulkProgress(SharedData::BulkProgress const& progress);
    void onDeleteProgress(SharedData::BulkDeleteProgress const& progress);
    void onScanProgress(SharedData::ScanProgress const& progress);
    void onOperationCompleted(SharedData::OperationCompleted completed);
    void onOperationsReordered(SharedData::OperationsReordered const& evt);

    Nui::ElementRenderer operator()();

  private:
    /**
     * @brief Cancels the transfer of @p operation, or removes its card once it ended. A transfer keeps its partial
     *        files when @p keepPartialFiles is set and it can, otherwise they are deleted.
     */
    template <typename OperationCard>
    void cancelOperation(OperationCard const& operation, bool keepPartialFiles = false);
    void setPaused(bool doPause);

    /**
     * @brief Cancels @p operationId in the workspace, once its connection is gone.
     */
    std::function<void()> cancelAfterLoss(Ids::OperationId const& operationId, bool keepPartialFiles);

    /**
     * @brief Nothing is left of the unfinished operation @p operationId. An interrupted archive transfer failed with
     *        that, the card of another one goes.
     */
    void endUnfinished(Ids::OperationId const& operationId);

    /**
     * @brief Cancels the unfinished operations @p operationIds in the workspace of the backend, which needs no
     *        connection. Partial files on the server that are to be deleted wait for one, the card says so.
     */
    void cancelUnfinished(std::vector<Ids::OperationId> operationIds, SharedData::PartialFilesOnCancel partialFiles);

    void showUnfinished(SharedData::UnfinishedOperationState const& operation);

    /**
     * @brief Cancels every operation and removes the cards that ended before, see showCancelAll. What becomes of the
     *        partial files is up to @p variant.
     */
    void askBackendToCancelAll(CancelAll::Variant variant = CancelAll::Variant::Plain);

    /**
     * @brief Shows what a Cancel All did, see CancelAll::outcome: the operations it canceled stay as canceled cards,
     *        the cards it removes go. Those whose kept partial files it deletes go once the files are gone.
     */
    void showCancelAll(CancelAll::Variant variant, CancelAll::Outcome const& outcome);

    /**
     * @brief Makes the backend forget the kept transfers @p operationIds, their partial files stay. The queue of the
     *        session is asked while connected, it orders this behind a cancel that is still on its way. Without a
     *        session the workspace is asked.
     */
    void forgetKeptInBackend(std::vector<Ids::OperationId> operationIds);

    /**
     * @brief Opens the cancel menu next to the element @p anchorId: cancel deleting the partial files or keeping them,
     *        of one card or of all of them when @p forAll is set. @p onChoice hears whether to keep them.
     */
    void openCancelMenu(std::string const& anchorId, bool forAll, std::function<void(bool keepPartialFiles)> onChoice);

    /**
     * @brief Goes on with the operation of the card @p operationId: a transfer that a cancel stopped keeping its
     *        partial files, or an interrupted one that was refused before. The backend queues it again under its id,
     *        which replaces the card.
     */
    void continueUnfinished(Ids::OperationId const& operationId);

    /**
     * @brief Deletes the partial files the card @p operationId kept, and the card.
     */
    void discardKept(Ids::OperationId const& operationId);

    /**
     * @brief Deletes the partial files the cards @p operationIds kept, then the cards. A card whose files could not
     *        be deleted stays. Without a session only local partial files can go, a card with partial files on the
     *        server waits for the next session.
     */
    void discardKept(std::vector<Ids::OperationId> operationIds);

    /**
     * @brief Removes the card @p operationId that kept its partial files, the files stay.
     */
    void removeKept(Ids::OperationId const& operationId);

    /**
     * @brief Opens the menu next to the element @p anchorId that removes the card @p operationId with the partial
     *        files it kept, or the card alone.
     */
    void openRemoveKeptMenu(std::string const& anchorId, Ids::OperationId const& operationId);
    void changeAutoClean(bool doClean);

    /**
     * @brief Saves a change of the queue options as those of the session's server. A queue without a saved
     *        session saves nothing.
     *
     * @param change Runs once the stored state is loaded, the queue may be gone by then.
     */
    void saveQueueOptions(std::function<void(Persistence::QueueOptions&)> change);

    /**
     * @brief The user changed the transfer rate limit.
     */
    void changeTransferLimit(TransferLimit::Limits const& limits);

    /**
     * @brief Turns the unsafe fast mode of the connection's queue on after the user accepted its warning, or off.
     */
    void changeUnsafeFast(bool enable);
    void setUnsafeFast(bool enable);

    void requestMoveOperation(Ids::OperationId const& opId, std::size_t newIndex);

    /**
     * @brief Build the live regular-queue list element, attaching delegated
     *        drag handlers (one set of dragstart/dragover/dragleave/drop on
     *        the list container) so per-card cost stays O(1).  Modeled on
     *        icon_flavor.cpp / flavor_implementation.cpp's drag delegation.
     */
    Nui::ElementRenderer makeRegularLiveList();

  private:
    struct Implementation;
    std::unique_ptr<Implementation> impl_;
    /** @brief Drops RPC replies and dialog answers that arrive after the queue is gone. */
    Utility::LifetimeToken lifetime_{};
};