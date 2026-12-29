#pragma once

#include <frontend/session_components/operation_queue/cancel_all.hpp>
#include <frontend/session_components/operation_queue/transfer_limit.hpp>

#include <ids/ids.hpp>

#include <cstddef>
#include <functional>
#include <vector>

/**
 * @brief What the cards and buttons of an OperationQueue ask of the operations that run on the server. Only a connected
 *        session has an implementation, see RemoteOperationQueue.
 */
class ServerOperations
{
  public:
    ServerOperations() = default;
    ServerOperations(ServerOperations const&) = delete;
    ServerOperations(ServerOperations&&) = delete;
    ServerOperations& operator=(ServerOperations const&) = delete;
    ServerOperations& operator=(ServerOperations&&) = delete;
    virtual ~ServerOperations() = default;

    /**
     * @brief Cancels the operation, a transfer keeps its partial files with @p keepPartialFiles.
     *
     * @param onLost Runs instead of @p onCanceled when the connection ended before the backend confirmed the cancel,
     *        after the cards show the loss. The operation may be waiting for the next connection then.
     */
    virtual void cancel(
        Ids::OperationId const& operationId,
        bool keepPartialFiles,
        std::function<void()> onCanceled,
        std::function<void()> onLost
    ) = 0;

    /**
     * @brief Cancels every operation, @p onLost is that of cancel().
     */
    virtual void
    cancelAll(CancelAll::Variant variant, std::function<void()> onCanceled, std::function<void()> onLost) = 0;

    virtual void pause(bool doPause) = 0;
    virtual void move(Ids::OperationId const& operationId, std::size_t newIndex) = 0;
    virtual void limitTransfers(TransferLimit::Limits const& limits) = 0;

    /**
     * @brief Turns the unsafe fast mode on or off. @p onChanged runs unless the backend refused.
     */
    virtual void unsafeFast(bool enable, std::function<void()> onChanged) = 0;

    /**
     * @brief Tries again to go on with the interrupted operation @p operationId, which was refused before.
     */
    virtual void resume(Ids::OperationId const& operationId) = 0;

    /**
     * @brief Lets the operation @p operationId go on that waits for one that failed.
     */
    virtual void goOnAfterFailure(Ids::OperationId const& operationId) = 0;

    /**
     * @brief Goes on with a transfer that was canceled keeping its partial files.
     */
    virtual void continueKept(Ids::OperationId const& operationId) = 0;

    /**
     * @brief Forgets transfers that were canceled keeping their partial files. The files stay.
     */
    virtual void forgetKept(std::vector<Ids::OperationId> operationIds) = 0;

    /**
     * @brief Deletes the partial files of canceled transfers. OperationQueue::onUnfinishedOperations() hears what
     *        became of each.
     */
    virtual void discardKept(std::vector<Ids::OperationId> operationIds) = 0;
};
