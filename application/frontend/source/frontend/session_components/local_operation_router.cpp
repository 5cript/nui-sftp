#include <frontend/session_components/local_operation_router.hpp>
#include <frontend/session_components/operation_queue.hpp>
#include <frontend/notifications.hpp>
#include <shared_data/error_or_success.hpp>
#include <shared_data/file_operations/operation_completed.hpp>
#include <utility/language.hpp>

#include <log/log.hpp>

#include <nui/frontend/utility/val_conversion.hpp>
#include <fmt/format.h>

#include <algorithm>
#include <cstddef>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

namespace
{
    /**
     * @brief The language key of the notice about a local operation of @p type that ended, @p outcome is "Done",
     *        "PartlyDone" or "Failed".
     */
    std::string noticeKey(SharedData::OperationType type, std::string_view outcome)
    {
        switch (type)
        {
            case SharedData::OperationType::LocalCopy:
                return fmt::format("localCopy{}", outcome);
            case SharedData::OperationType::LocalMove:
                return fmt::format("localMove{}", outcome);
            default:
                return fmt::format("localDelete{}", outcome);
        }
    }

    void cancelInBackend(Ids::WorkspaceId const& workspace, Ids::OperationId const& operationId)
    {
        Nui::RpcClient::callWithBackChannel(
            "LocalOperationQueue::cancel",
            [operationId](SharedData::ErrorOrSuccess<> const& result)
            {
                if (!result)
                    Log::warn(
                        "Failed to cancel the local operation '{}': {}", operationId.value(), result.error.value()
                    );
            },
            workspace,
            operationId
        );
    }

    /**
     * @brief The first of the @p failures with their reasons and how many more there are, a line each.
     */
    std::string listOfFailures(std::vector<std::pair<std::string, SharedData::OperationError>> const& failures)
    {
        constexpr std::size_t maximumNamed = 3u;
        std::string list{};
        for (auto const& [path, error] : failures | std::views::take(maximumNamed))
            list += fmt::format("\n{}: {}", path, error.toString());
        if (failures.size() > maximumNamed)
        {
            list += fmt::format(
                "\n{}",
                fmt::format(fmt::runtime(language->get("confirmDialog", "andMore")), failures.size() - maximumNamed)
            );
        }
        return list;
    }

    std::string reasonOf(SharedData::OperationCompleted const& completed)
    {
        if (!completed.failedEntries.empty())
            return listOfFailures(completed.failedEntries);
        return completed.error ? completed.error->toString() : language->get("operationQueue", "unknownError");
    }

    /**
     * @brief Tells the user how a local operation of @p type ended whose card nobody sees.
     */
    void notifyUnshownCompletion(
        SharedData::OperationCompleted const& completed,
        SharedData::OperationType type,
        std::string const& directory
    )
    {
        using enum SharedData::OperationCompletionReason;
        switch (completed.reason)
        {
            case Completed:
            {
                if (completed.failedEntries.empty())
                    return Notifications::success(
                        fmt::format(fmt::runtime(language->get("operationQueue", noticeKey(type, "Done").c_str())), directory)
                    );
                const auto notice = fmt::format(
                    fmt::runtime(language->get("operationQueue", noticeKey(type, "PartlyDone").c_str())), directory
                );
                return Notifications::warning(fmt::format("{}{}", notice, listOfFailures(completed.failedEntries)));
            }
            case Failed:
            {
                return Notifications::error(
                    fmt::format(
                        fmt::runtime(language->get("operationQueue", noticeKey(type, "Failed").c_str())),
                        directory,
                        reasonOf(completed)
                    )
                );
            }
            case Canceled:
                return;
        }
    }
}

LocalOperationRouter& LocalOperationRouter::instance()
{
    static LocalOperationRouter router;
    return router;
}

LocalOperationRouter::LocalOperationRouter()
{
    registrations_.push_back(
        Nui::RpcClient::autoRegisterFunction(
            "LocalOperationQueue::onOperationAdded",
            [this](SharedData::OperationAdded const& added)
            {
                onOperationAdded(added);
            }
        )
    );
    registrations_.push_back(
        Nui::RpcClient::autoRegisterFunction(
            "LocalOperationQueue::onScanProgress",
            [this](SharedData::ScanProgress const& progress)
            {
                onScanProgress(progress);
            }
        )
    );
    registrations_.push_back(
        Nui::RpcClient::autoRegisterFunction(
            "LocalOperationQueue::onDeleteProgress",
            [this](SharedData::BulkDeleteProgress const& progress)
            {
                onDeleteProgress(progress);
            }
        )
    );
    registrations_.push_back(
        Nui::RpcClient::autoRegisterFunction(
            "LocalOperationQueue::onCopyProgress",
            [this](SharedData::BulkProgress const& progress)
            {
                onCopyProgress(progress);
            }
        )
    );
    registrations_.push_back(
        Nui::RpcClient::autoRegisterFunction(
            "LocalOperationQueue::onOperationWaits",
            [this](SharedData::OperationWaits const& waits)
            {
                onOperationWaits(waits);
            }
        )
    );
    registrations_.push_back(
        Nui::RpcClient::autoRegisterFunction(
            "LocalOperationQueue::onOperationCompleted",
            [this](Nui::val val)
            {
                onOperationCompleted(std::move(val));
            }
        )
    );
}

void LocalOperationRouter::attach(Ids::WorkspaceId const& workspace, OperationQueue& queue)
{
    queues_[workspace] = &queue;
    for (auto const& [operationId, routed] : routed_)
    {
        if (routed.workspace == workspace && !queue.shows(operationId))
            show(routed, queue);
    }
}

void LocalOperationRouter::detach(Ids::WorkspaceId const& workspace, OperationQueue const& queue)
{
    if (queueOf(workspace) == &queue)
        queues_.erase(workspace);
}

void LocalOperationRouter::expect(Ids::OperationId const& operationId, Ids::WorkspaceId const& workspace)
{
    routed_[operationId].workspace = workspace;
}

void LocalOperationRouter::forget(Ids::OperationId const& operationId)
{
    routed_.erase(operationId);
}

void LocalOperationRouter::cancel(std::vector<Ids::OperationId> const& operationIds)
{
    for (auto const& operationId : operationIds)
    {
        if (const auto found = routed_.find(operationId); found != routed_.end())
            cancelInBackend(found->second.workspace, operationId);
    }
}

void LocalOperationRouter::onOperationAdded(SharedData::OperationAdded const& added)
{
    auto& routed = routed_[added.operationId];
    routed.added = added;
    if (auto* const queue = queueOf(routed.workspace); queue)
        queue->onOperationAdded(added);
}

void LocalOperationRouter::onScanProgress(SharedData::ScanProgress const& progress)
{
    const auto found = routed_.find(progress.operationId);
    if (found == routed_.end())
        return;
    found->second.scanProgress = progress;
    if (auto* const queue = queueOf(found->second.workspace); queue)
        queue->onScanProgress(progress);
}

void LocalOperationRouter::onDeleteProgress(SharedData::BulkDeleteProgress const& progress)
{
    const auto found = routed_.find(progress.operationId);
    if (found == routed_.end())
        return;
    found->second.deleteProgress = progress;
    if (auto* const queue = queueOf(found->second.workspace); queue)
        queue->onDeleteProgress(progress);
}

void LocalOperationRouter::onCopyProgress(SharedData::BulkProgress const& progress)
{
    const auto found = routed_.find(progress.operationId);
    if (found == routed_.end())
        return;
    found->second.copyProgress = progress;
    if (auto* const queue = queueOf(found->second.workspace); queue)
        queue->onBulkProgress(progress);
}

void LocalOperationRouter::onOperationWaits(SharedData::OperationWaits const& waits)
{
    const auto found = routed_.find(waits.operationId);
    if (found == routed_.end())
        return;
    found->second.waits = waits;
    if (auto* const queue = queueOf(found->second.workspace); queue)
        queue->onOperationWaits(waits);
}

void LocalOperationRouter::onOperationCompleted(Nui::val val)
{
    SharedData::OperationCompleted completed{};
    try
    {
        Nui::convertFromVal(val, completed);
    }
    catch (std::exception const& exception)
    {
        Log::error("Failed to read the completion of a local operation: {}", exception.what());
        return;
    }

    auto routed = routed_.extract(completed.operationId);
    if (routed.empty())
    {
        Log::info("Local operation '{}' ended without a card.", completed.operationId.value());
        return;
    }
    auto* const queue = queueOf(routed.mapped().workspace);
    if (queue)
        queue->onOperationCompleted(completed);
    if (queue && queue->isOnPage())
        return;

    auto const& added = routed.mapped().added;
    notifyUnshownCompletion(
        completed,
        added ? added->type : SharedData::OperationType::LocalDelete,
        added && added->localPath ? added->localPath->toUtf8() : std::string{}
    );
}

void LocalOperationRouter::show(Routed const& routed, OperationQueue& queue)
{
    if (!routed.added)
        return;
    queue.onOperationAdded(*routed.added);
    if (routed.scanProgress)
        queue.onScanProgress(*routed.scanProgress);
    if (routed.deleteProgress)
        queue.onDeleteProgress(*routed.deleteProgress);
    if (routed.copyProgress)
        queue.onBulkProgress(*routed.copyProgress);
    if (routed.waits)
        queue.onOperationWaits(*routed.waits);
}

OperationQueue* LocalOperationRouter::queueOf(Ids::WorkspaceId const& workspace) const
{
    const auto found = queues_.find(workspace);
    return found == queues_.end() ? nullptr : found->second;
}
