#pragma once

#include <backend/rpc_helper.hpp>
#include <backend/sftp/local_copy_operation.hpp>
#include <backend/sftp/local_delete_operation.hpp>
#include <backend/sftp/transfer_rate.hpp>
#include <backend/sftp/written_files.hpp>
#include <ids/ids.hpp>
#include <paths/local_path.hpp>
#include <shared_data/file_operations/compared_state.hpp>
#include <shared_data/file_operations/local_copy_request.hpp>
#include <shared_data/file_operations/local_delete_request.hpp>
#include <shared_data/file_operations/operation_completed.hpp>
#include <shared_data/file_operations/operation_mode.hpp>

#include <nui/rpc.hpp>
#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/strand.hpp>

#include <atomic>
#include <cstddef>
#include <deque>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

/**
 * @brief Runs the local deletes, copies and moves of a Workspace apart from its connection, so losing or getting back
 *        a connection never stops or starts one.
 *
 * The operations run one after another, a work step at a time, on the strand of the workspaces, whose queues take
 * turns. They report to the frontend under "LocalOperationQueue::...".
 */
class LocalOperationQueue
    : public RpcHelper::StrandRpc
    , public std::enable_shared_from_this<LocalOperationQueue>
{
  public:
    using OperationCompleted = SharedData::OperationCompleted;

    struct DeleteRequest
    {
        Ids::OperationId operationId{};
        std::vector<Paths::LocalPath> targets{};
        /** @brief See LocalDeleteOperation::LocalDeleteOperationOptions::recursive. */
        bool recursive{false};
        /** @brief The card refreshes the local listing when the delete ends. */
        bool insertRefresh{false};
        /** @brief A priority delete runs before the others and is never held. */
        SharedData::OperationMode mode{SharedData::OperationMode::Queued};
        /** @brief Runs like a priority delete, but its card shows among the others, where it is seen to wait or fail.
         */
        bool runsAtOnce{false};
        /** @brief See LocalDeleteOperation::LocalDeleteOperationOptions::comparedStates. */
        std::vector<SharedData::ComparedState> comparedStates{};
    };

    struct CopyRequest
    {
        Ids::OperationId operationId{};
        SharedData::LocalCopyRequest request{};
    };

    LocalOperationQueue(
        boost::asio::any_io_executor executor,
        std::shared_ptr<boost::asio::strand<boost::asio::any_io_executor>> strand,
        Nui::Window& wnd,
        Nui::RpcHub& hub,
        std::shared_ptr<std::atomic_bool const> localDeletionPrevented
    );
    ~LocalOperationQueue() override = default;

    /**
     * @brief Sets the list shared by all queues, so a delete waits for the upload that still reads its files. Without
     *        it nothing waits. Before the first operation.
     */
    void writtenFiles(std::shared_ptr<WrittenFiles> files);
    LocalOperationQueue(LocalOperationQueue const&) = delete;
    LocalOperationQueue& operator=(LocalOperationQueue const&) = delete;
    LocalOperationQueue(LocalOperationQueue&&) = delete;
    LocalOperationQueue& operator=(LocalOperationQueue&&) = delete;

    /**
     * @brief Queues a delete with one card, labelled with the directory its targets lie in. Refused as a whole when
     *        one target is a root directory or contains a home directory. From any thread. A closed queue ends it as
     *        canceled.
     */
    std::expected<void, Operation::Error> addDelete(DeleteRequest request);

    /**
     * @brief Queues the delete of explorer items, as @ref addDelete with a card that refreshes the local listing.
     *        Without a directory among them it is not held and runs before the others. What changes until the delete
     *        gets to it stays. Refused when deletion is prevented in the settings or a path is not an item that may
     *        be deleted. Assumed in strand.
     *
     * @return A message for Utility::localizedMessage or the language file saying why nothing was queued.
     */
    std::expected<void, std::string>
    addExplorerDelete(Ids::OperationId operationId, SharedData::LocalDeleteRequest const& request);

    /**
     * @brief Queues a copy or move of explorer items with one card that refreshes the local listing. A move is
     *        refused as a whole when one source is a root directory or contains a home directory, it removes them.
     *        A move or a copy that replaces something is refused while local deletion is prevented. Assumed in
     *        strand.
     *
     * @return A message for Utility::localizedMessage or the language file saying why nothing was queued.
     */
    std::expected<void, std::string> addCopy(CopyRequest request);

    /**
     * @brief Holds the operations but those with priority, also later ones, or lets them run again. Assumed in strand.
     */
    void pause(bool doPause);

    /**
     * @brief Ends every operation as canceled and also later ones, for a workspace that closes. Assumed in strand.
     */
    void close();

    /**
     * @brief Ends the operation @p operationId as canceled and tells the frontend. Assumed in strand.
     */
    void cancel(Ids::OperationId const& operationId);

    /**
     * @brief Ends every operation as canceled, see cancel(). Assumed in strand.
     */
    void cancelAll();

    /**
     * @brief How many operations are queued, held ones included. Assumed in strand.
     */
    std::size_t operationCount() const;

    /**
     * @brief Works the first operation that is not held and waits for no other for one step, and tells the frontend
     *        when it ends. Assumed in strand; the queue drives itself, this is public for tests.
     *
     * @return True while such an operation is left.
     */
    bool work();

    /**
     * @brief Test hook: @p observer sees every completion right before it is sent to the frontend.
     */
    void setCompletionObserver(std::function<void(OperationCompleted const&)> observer);

  private:
    struct QueuedOperation
    {
        Ids::OperationId operationId;
        std::variant<std::unique_ptr<LocalDeleteOperation>, std::unique_ptr<LocalCopyOperation>> operation;
        bool priority;
        /** @brief The rate of a copy, none for a delete. */
        std::shared_ptr<TransferRate> rate{};
        /** @brief What the frontend shows that it waits for. */
        std::optional<PathClaims::Awaited> shownWaitingFor{};

        Operation& base() const;
        std::vector<std::pair<std::string, Operation::Error>> const& failed() const;
        std::optional<SharedData::EntryCount> entryCount() const;
    };

    /**
     * @brief Inserts @p queued, a priority operation before every other one, and starts working.
     */
    void enqueue(QueuedOperation queued);

    /**
     * @brief Whether @p queued waits because the queue is paused.
     */
    bool isHeld(QueuedOperation const& queued) const;

    /**
     * @brief The first operation that can be worked on.
     */
    std::deque<QueuedOperation>::iterator nextToWork();

    /**
     * @brief Tells the frontend when @p queued began or ended to wait for another operation.
     */
    void reportWaiting(QueuedOperation& queued);

    /**
     * @brief Posts the next work step unless one is posted already.
     */
    void schedule();

    void complete(
        QueuedOperation const& queued,
        SharedData::OperationCompletionReason reason,
        std::optional<Operation::Error> error
    );
    std::string rpcName(std::string_view event) const;

    std::shared_ptr<std::atomic_bool const> localDeletionPrevented_;
    std::shared_ptr<WrittenFiles> writtenFiles_{};
    std::deque<QueuedOperation> operations_{};
    bool paused_{false};
    bool closed_{false};
    bool scheduled_{false};
    std::function<void(OperationCompleted const&)> completionObserver_{};
};
