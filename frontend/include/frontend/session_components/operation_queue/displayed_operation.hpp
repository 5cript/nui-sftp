#pragma once

#include <frontend/session_components/operation_queue/operation_card_interface.hpp>

#include <ids/ids.hpp>
#include <shared_data/file_operations/operation_added.hpp>

#include <memory>
#include <optional>
#include <utility>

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

    void setError(std::optional<SharedData::OperationError> error)
    {
        card_->setError(std::move(error));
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

    /**
     * @brief Whether the canceled transfer still has partial files, to continue or to delete.
     */
    bool hasPartialFiles() const
    {
        return isCompletedState() && card_->unfinished() != SharedData::UnfinishedState::None;
    }

    /**
     * @brief Whether the connection the operation ran on was lost: nothing works on it until a new one resumes it.
     */
    bool isInterrupted() const
    {
        return card_->unfinished() == SharedData::UnfinishedState::Interrupted;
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
};