#pragma once

#include <frontend/session_components/operation_queue/operation_card_interface.hpp>

#include <ids/ids.hpp>
#include <shared_data/file_operations/operation_added.hpp>

#include <optional>

struct DisplayedOperation
{
  public:
    DisplayedOperation(
        Ids::OperationId operationId,
        SharedData::OperationType type,
        std::unique_ptr<OperationCardInterface> card,
        SharedData::OperationAdded added
    )
        : operationId_{std::move(operationId)}
        , type_{type}
        , card_{std::move(card)}
        , added_{std::move(added)}
    {}

    Nui::ElementRenderer operator()()
    {
        return (*card_)();
    }

    // for the map key
    Ids::OperationId key() const
    {
        return operationId_;
    }

    SharedData::OperationState state() const
    {
        return card_->state();
    }

    void state(SharedData::OperationState newState)
    {
        card_->state(newState);
    }

    bool isCompletedState() const
    {
        return card_->isCompletedState();
    }

    std::chrono::steady_clock::time_point completionTime() const
    {
        return card_->completionTime();
    }

    SharedData::OperationType type() const
    {
        return type_;
    }

    void setError(SharedData::OperationError const& error)
    {
        card_->setError(error);
    }

    template <typename T>
    T* getCardSpecifically()
    {
        return dynamic_cast<T*>(card_.get());
    }

    void failedEntries(std::vector<std::pair<std::string, SharedData::OperationError>> entries)
    {
        card_->failedEntries(std::move(entries));
    }

    /**
     * @brief The backend queued it at the front, behind the others there that queued first: a document's save.
     */
    bool queuedFirst() const
    {
        return added_.queuedFirst;
    }

    std::optional<ResumableOp> resumableDescriptor() const
    {
        return card_->resumableDescriptor();
    }

    bool keptPartialFiles() const
    {
        return card_->keptPartialFiles();
    }

    /**
     * @brief Remembers the last progress for the snapshot of the queue.
     */
    void progress(OperationProgress progress)
    {
        progress_ = std::move(progress);
    }

    void scanProgress(SharedData::ScanProgress progress)
    {
        scanProgress_ = std::move(progress);
    }

    /**
     * @brief Whether the connection the operation ran on was lost: nothing works on it until a new one resumes it.
     */
    bool isInterrupted() const
    {
        return isInterrupted_ && !isCompletedState();
    }

    void isInterrupted(bool interrupted)
    {
        isInterrupted_ = interrupted;
    }

    /**
     * @brief What it takes to show the card again in another queue.
     */
    OperationCardSnapshot snapshot() const
    {
        return OperationCardSnapshot{
            .added = added_,
            .state = card_->state(),
            .scanProgress = scanProgress_,
            .progress = progress_,
            .barPosition = card_->barPosition(),
            .completionTime = card_->completionTime(),
            .error = card_->error(),
            .failedEntries = card_->failedEntries(),
            .keptPartialFiles = card_->keptPartialFiles(),
            .resumable = card_->resumableDescriptor(),
        };
    }

    OperationCardInterface& card()
    {
        return *card_;
    }

  private:
    Ids::OperationId operationId_;
    SharedData::OperationType type_;
    std::unique_ptr<OperationCardInterface> card_;
    /** @brief What the card was made from. */
    SharedData::OperationAdded added_;
    std::optional<SharedData::ScanProgress> scanProgress_{};
    OperationProgress progress_{};
    bool isInterrupted_{false};
};