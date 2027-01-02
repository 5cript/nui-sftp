#pragma once

#include <shared_data/file_operations/transfer_progress.hpp>
#include <shared_data/file_operations/bulk_progress.hpp>
#include <shared_data/file_operations/scan_progress.hpp>
#include <shared_data/file_operations/operation_added.hpp>
#include <shared_data/file_operations/operation_type.hpp>
#include <shared_data/file_operations/operation_error_type.hpp>
#include <shared_data/file_operations/operation_error.hpp>
#include <shared_data/file_operations/operation_state.hpp>
#include <shared_data/file_operations/operation_completed.hpp>
#include <shared_data/file_operations/operation_waits.hpp>
#include <shared_data/file_operations/unfinished_operations.hpp>
#include <shared_data/file_operations/operation_error.hpp>
#include <shared_data/is_paused.hpp>
#include <shared_data/error_or_success.hpp>
#include <ids/ids.hpp>

#include <nui/event_system/observed_value.hpp>
#include <nui/frontend/element_renderer.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>

class OperationCardInterface
{
  public:
    virtual ~OperationCardInterface() = default;

    virtual bool warrantsCancelConfirm() const = 0;
    virtual Nui::ElementRenderer body() const = 0;
    virtual void state(SharedData::OperationState newState) = 0;
    virtual SharedData::OperationState state() const = 0;

    /**
     * @brief Scrolls the card into view, for one that just ended. Not part of state(): a Cancel All ends many at once.
     */
    virtual void reveal() const = 0;
    virtual SharedData::OperationType type() const = 0;
    virtual bool isCompletedState() const = 0;
    virtual std::chrono::steady_clock::time_point completionTime() const = 0;
    virtual Nui::ElementRenderer operator()() const = 0;
    /**
     * @brief Why the operation failed, or why a connection could not go on with it. Nothing takes an earlier one back.
     */
    virtual void setError(std::optional<SharedData::OperationError> error) = 0;
    virtual void failedEntries(std::vector<std::pair<std::string, SharedData::OperationError>> entries) = 0;
    virtual Ids::OperationId operationId() const = 0;

    /**
     * @brief What the cancel options of a transfer card call, installed by the queue like setKickToTopHandler.
     */
    struct PartialFileHandlers
    {
        /** @brief Opens the cancel menu next to the element with the given id. */
        std::function<void(std::string const& anchorId)> openCancelMenu{};
        std::function<void()> continueTransfer{};
        std::function<void()> discardPartialFiles{};
        /** @brief Opens the menu of the ways to remove a card that kept its partial files. */
        std::function<void(std::string const& anchorId)> openRemoveMenu{};
        /** @brief Only a connection can continue a transfer. */
        std::shared_ptr<Nui::Observed<bool>> isConnected{};
    };
    virtual void setPartialFileHandlers(PartialFileHandlers handlers) = 0;

    /**
     * @brief Whether a cancel can keep the partial files of the operation: it is a transfer and no archive, which
     *        nothing continues.
     */
    virtual void canKeepPartialFiles(bool canKeep) = 0;

    /**
     * @brief A cancel deletes the partial files of the transfer and can keep them instead, see canKeepPartialFiles.
     */
    virtual bool offersToKeepPartialFiles() const = 0;

    /**
     * @brief Whether a cancel keeps the partial files: it is asked to with @p keepRequested and the operation can.
     */
    virtual bool keepsPartialFilesOnCancel(bool keepRequested) const = 0;

    /**
     * @brief What the backend says is to become of the operation, which did not finish. None while it runs or when
     *        nothing is left of it.
     */
    virtual void unfinished(SharedData::UnfinishedState state) = 0;
    virtual SharedData::UnfinishedState unfinished() const = 0;

    /**
     * @brief The connection is back, but the interrupted operation only goes on when the user continues it.
     */
    virtual void needsConfirmation(bool needsIt) = 0;

    /**
     * @brief What the operation waits for that uses the same files.
     */
    struct Awaited
    {
        /** @brief What it works on, empty when no single path tells it. */
        std::string source{};
        SharedData::AwaitedState state{SharedData::AwaitedState::Running};
    };

    /**
     * @brief The operation waits for @p awaited, nothing once it goes on.
     */
    virtual void waitsFor(std::optional<Awaited> awaited) = 0;
    virtual bool waitsForFile() const = 0;

    /**
     * @brief Install a click handler for the kick-to-top affordance.  The
     *        OperationQueue calls this after the card is constructed so the
     *        button can directly trigger a `moveOperation(id, 0)` RPC
     *        without coupling the card to the queue.  Empty handler =
     *        button is rendered but is a no-op (and is hidden by CSS unless
     *        the queue root has `data-paused`).
     */
    virtual void setKickToTopHandler(std::function<void()> handler) = 0;
};
