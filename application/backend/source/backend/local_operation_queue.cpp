#include <backend/local_operation_queue.hpp>
#include <backend/local_delete_guard.hpp>
#include <backend/rpc_helper.hpp>
#include <backend/sftp/compared_state_check.hpp>
#include <shared_data/error_or_success.hpp>
#include <shared_data/file_operations/bulk_delete_progress.hpp>
#include <shared_data/file_operations/bulk_progress.hpp>
#include <shared_data/file_operations/operation_added.hpp>
#include <shared_data/file_operations/operation_waits.hpp>
#include <shared_data/file_operations/scan_progress.hpp>
#include <utility/extended_length_path.hpp>
#include <utility/localized_message.hpp>
#include <paths/common_parent.hpp>
#include <log/log.hpp>

#include <boost/asio/post.hpp>
#include <fmt/format.h>
#include <gimo.hpp>
#include <gimo_ext/std-expected.hpp>

#include <algorithm>
#include <chrono>
#include <iterator>
#include <utility>

namespace
{
    /**
     * @brief The copy progress as the bulk transfer cards show it, the file being copied as the one in flight.
     */
    SharedData::BulkProgress bulkProgressOf(
        Ids::OperationId const& operationId,
        LocalCopyOperation::Progress const& progress,
        std::int64_t bytesPerSecond
    )
    {
        auto bulk = SharedData::BulkProgress{
            .operationId = operationId,
            .fileCurrentIndex = progress.entriesDone,
            .fileCount = progress.entriesTotal,
            .bytesCurrent = progress.bytesDone,
            .bytesTotal = progress.bytesTotal,
            .bytesPerSecond = bytesPerSecond,
            .inFlight = {},
            .failedEntryIndices = {},
            .isWhatArrived = progress.isWhatArrived,
        };
        if (progress.currentFile)
        {
            bulk.inFlight.push_back({
                .file = *progress.currentFile,
                .entryIndex = progress.entriesDone,
                .bytes = progress.fileBytesDone,
                .totalBytes = progress.fileBytesTotal,
            });
        }
        return bulk;
    }

    /**
     * @brief What has to be at @p target when its delete gets to it: what is there now, or nothing of the kind when
     *        that is not what the explorer listed. A listed file must not turn into a directory with its content.
     */
    SharedData::ComparedState stateToDelete(Paths::LocalPath const& target, bool wasDirectory)
    {
        using SharedData::FileType;

        auto state = ComparedStateCheck::knownLocalState(Utility::extendedLengthPath(target.native()))
                         .value_or(SharedData::ComparedState{});
        if (wasDirectory && state.type == FileType::Regular)
            state.type = FileType::Directory;
        else if (!wasDirectory && state.type == FileType::Directory)
            state.type = FileType::Regular;
        return state;
    }
}

Operation& LocalOperationQueue::QueuedOperation::base() const
{
    return std::visit(
        [](auto const& operation) -> Operation&
        {
            return *operation;
        },
        operation
    );
}

std::vector<std::pair<std::string, Operation::Error>> const& LocalOperationQueue::QueuedOperation::failed() const
{
    return std::visit(
        [](auto const& operation) -> std::vector<std::pair<std::string, Operation::Error>> const&
        {
            return operation->getFailed();
        },
        operation
    );
}

std::optional<SharedData::EntryCount> LocalOperationQueue::QueuedOperation::entryCount() const
{
    auto const* const copy = std::get_if<std::unique_ptr<LocalCopyOperation>>(&operation);
    return copy ? std::optional{(*copy)->entryCount()} : std::nullopt;
}

LocalOperationQueue::LocalOperationQueue(
    boost::asio::any_io_executor executor,
    std::shared_ptr<boost::asio::strand<boost::asio::any_io_executor>> strand,
    Nui::Window& wnd,
    Nui::RpcHub& hub,
    std::shared_ptr<std::atomic_bool const> localDeletionPrevented
)
    : RpcHelper::StrandRpc{executor, std::move(strand), wnd, hub}
    , localDeletionPrevented_{std::move(localDeletionPrevented)}
{}

void LocalOperationQueue::writtenFiles(std::shared_ptr<WrittenFiles> files)
{
    writtenFiles_ = std::move(files);
}

std::string LocalOperationQueue::rpcName(std::string_view event) const
{
    return fmt::format("LocalOperationQueue::{}", event);
}

std::expected<void, Operation::Error> LocalOperationQueue::addDelete(DeleteRequest request)
{
    if (request.targets.empty())
        return std::unexpected(Operation::Error{.type = Operation::ErrorType::InvalidPath, .extraInfo = "no targets"});
    const auto homes = localHomeDirectories();
    for (auto const& target : request.targets)
    {
        if (auto allowed = refuseProtectedLocalDelete(target, homes); !allowed)
        {
            Log::error("Refusing to delete locally: {}", allowed.error());
            return std::unexpected(
                Operation::Error{.type = Operation::ErrorType::InvalidPath, .extraInfo = target.toUtf8()}
            );
        }
    }

    auto parent = LocalDeleteOperation::commonParentOf(request.targets);
    const auto priority = request.runsAtOnce || request.mode == SharedData::OperationMode::PriorityQueued;
    auto operation = std::make_unique<LocalDeleteOperation>(LocalDeleteOperation::LocalDeleteOperationOptions{
        .itemsRemovedProgress =
            [weak = weak_from_this(), operationId = request.operationId](
                std::string const& path, std::uint64_t itemsDeleted, std::uint64_t totalItems
            )
        {
            if (auto self = weak.lock(); self)
            {
                RpcHelper::callRemoteSafely(
                    *self->hub_,
                    self->rpcName("onDeleteProgress"),
                    SharedData::BulkDeleteProgress{
                        .operationId = operationId,
                        .currentFile = path,
                        .filesDeleted = itemsDeleted,
                        .totalFiles = totalItems,
                    }
                );
            }
        },
        .scanProgress =
            [weak = weak_from_this(), operationId = request.operationId](std::uint64_t bytes, std::uint64_t entries)
        {
            if (auto self = weak.lock(); self)
            {
                RpcHelper::callRemoteSafely(
                    *self->hub_,
                    self->rpcName("onScanProgress"),
                    SharedData::ScanProgress{
                        .operationId = operationId,
                        .totalBytes = bytes,
                        .currentIndex = entries,
                        .totalScanned = entries,
                    }
                );
            }
        },
        .targets = std::move(request.targets),
        .recursive = request.recursive,
        .comparedStates = std::move(request.comparedStates),
    });

    SharedData::OperationAdded added{
        .operationId = request.operationId,
        .type = SharedData::OperationType::LocalDelete,
        .mode = request.mode,
        .insertRefresh = request.insertRefresh,
        .localPath = std::move(parent),
        .scanPhase = request.recursive,
    };
    within_strand_do(
        [weak = weak_from_this(), added = std::move(added), operation = std::move(operation), priority]() mutable
        {
            auto self = weak.lock();
            if (!self)
                return;
            RpcHelper::callRemoteSafely(*self->hub_, self->rpcName("onOperationAdded"), added);
            self->enqueue(
                QueuedOperation{
                    .operationId = added.operationId,
                    .operation = std::move(operation),
                    .priority = priority,
                }
            );
        }
    );
    return {};
}

std::expected<void, std::string> LocalOperationQueue::addCopy(CopyRequest request)
{
    auto& entries = request.request.entries;
    if (entries.empty())
        return std::unexpected(std::string{"backend.localCopy.nothingToCopy"});
    // A move removes its sources and a replacing copy its destinations, both delete.
    const auto deletes =
        request.request.move || std::ranges::any_of(entries, &SharedData::LocalCopyEntry::mayOverwrite);
    if (deletes && (!localDeletionPrevented_ || localDeletionPrevented_->load()))
    {
        Log::warn("A local move or replacing copy was asked for, but deletion is prevented by configuration.");
        return std::unexpected(std::string{"backend.rpcFilesystem.deletionPrevented"});
    }
    std::vector<Paths::LocalPath> sources;
    sources.reserve(entries.size());
    std::ranges::transform(entries, std::back_inserter(sources), &SharedData::LocalCopyEntry::source);
    const auto move = request.request.move;
    if (move)
    {
        const auto homes = localHomeDirectories();
        for (auto const& source : sources)
        {
            if (auto allowed = refuseProtectedLocalDelete(source, homes); !allowed)
            {
                Log::error("Refusing to move locally: {}", allowed.error());
                return std::unexpected(Utility::localizedMessage("backend.localCopy.moveRefused", source.toUtf8()));
            }
        }
    }

    std::vector<Paths::LocalPath> destinations;
    destinations.reserve(entries.size());
    std::ranges::transform(entries, std::back_inserter(destinations), &SharedData::LocalCopyEntry::destination);
    auto sourceParent = Paths::commonParentOf(std::span<Paths::LocalPath const>{sources});
    auto destinationParent = Paths::commonParentOf(std::span<Paths::LocalPath const>{destinations});

    auto rate = std::make_shared<TransferRate>();
    auto operation = std::make_unique<LocalCopyOperation>(LocalCopyOperation::LocalCopyOperationOptions{
        .progress =
            [weak = weak_from_this(),
                operationId = request.operationId,
                rate](LocalCopyOperation::Progress const& progress)
        {
            if (auto self = weak.lock(); self)
            {
                RpcHelper::callRemoteSafely(
                    *self->hub_,
                    self->rpcName("onCopyProgress"),
                    bulkProgressOf(
                        operationId, progress, rate->sample(progress.bytesDone, std::chrono::steady_clock::now())
                    )
                );
            }
        },
        .scanProgress =
            [weak = weak_from_this(), operationId = request.operationId](std::uint64_t bytes, std::uint64_t entries)
        {
            if (auto self = weak.lock(); self)
            {
                RpcHelper::callRemoteSafely(
                    *self->hub_,
                    self->rpcName("onScanProgress"),
                    SharedData::ScanProgress{
                        .operationId = operationId,
                        .totalBytes = bytes,
                        .currentIndex = entries,
                        .totalScanned = entries,
                    }
                );
            }
        },
        .entries = std::move(entries),
        .move = move,
    });

    enqueue(QueuedOperation{
        .operationId = request.operationId,
        .operation = std::move(operation),
        .priority = false,
        .rate = std::move(rate),
    });

    RpcHelper::callRemoteSafely(
        *hub_,
        rpcName("onOperationAdded"),
        SharedData::OperationAdded{
            .operationId = request.operationId,
            .type = move ? SharedData::OperationType::LocalMove : SharedData::OperationType::LocalCopy,
            .mode = SharedData::OperationMode::Queued,
            .insertRefresh = true,
            .localPath = std::move(sourceParent),
            .scanPhase = true,
            .localDestination = std::move(destinationParent),
        }
    );
    return {};
}

void LocalOperationQueue::enqueue(QueuedOperation queued)
{
    if (closed_)
    {
        std::ignore = queued.base().cancel(true);
        return complete(queued, SharedData::OperationCompletionReason::Canceled, std::nullopt);
    }
    queued.base().fileLine({.files = writtenFiles_});
    const auto wake = [weak = weak_from_this(), strand = strand_]()
    {
        boost::asio::post(
            *strand,
            [weak]()
            {
                if (const auto self = weak.lock())
                    self->schedule();
            }
        );
    };
    queued.base().setWake(wake);
    queued.base().claimUses(wake);
    const auto position = queued.priority ? std::ranges::find_if(
                                                operations_,
                                                [](QueuedOperation const& other)
                                                {
                                                    return !other.priority;
                                                }
                                            )
                                          : operations_.end();
    operations_.insert(position, std::move(queued));
    schedule();
}

std::expected<void, std::string>
LocalOperationQueue::addExplorerDelete(Ids::OperationId operationId, SharedData::LocalDeleteRequest const& request)
{
    if (!localDeletionPrevented_ || localDeletionPrevented_->load())
    {
        Log::warn("A local delete was asked for, but deletion is prevented by configuration.");
        return std::unexpected(std::string{"backend.rpcFilesystem.deletionPrevented"});
    }

    std::vector<Paths::LocalPath> targets;
    targets.reserve(request.items.size());
    std::vector<SharedData::ComparedState> states;
    states.reserve(request.items.size());
    const auto homes = localHomeDirectories();
    for (auto const& item : request.items)
    {
        auto target = localDeleteTarget(item.path, homes);
        if (!target)
        {
            Log::error("Refusing to delete locally: {}", target.error());
            return std::unexpected(Utility::localizedMessage("backend.rpcFilesystem.removeRefused", item.path));
        }
        states.push_back(stateToDelete(*target, item.isDirectory));
        targets.push_back(*std::move(target));
    }
    const bool anyDirectory = std::ranges::any_of(request.items, &SharedData::LocalDeleteItem::isDirectory);

    return addDelete({
               .operationId = std::move(operationId),
               .targets = std::move(targets),
               .recursive = anyDirectory,
               .insertRefresh = true,
               .runsAtOnce = !anyDirectory,
               .comparedStates = std::move(states),
           }) >>=
        gimo::or_map_error(
            [](Operation::Error const& error)
            {
                return error.toString();
            }
        );
}

void LocalOperationQueue::pause(bool doPause)
{
    if (std::exchange(paused_, doPause) == doPause || doPause)
        return;
    // A held copy was not worked on, its rate starts anew.
    for (auto& queued : operations_)
    {
        if (queued.rate)
            queued.rate->restart();
    }
    schedule();
}

bool LocalOperationQueue::isHeld(QueuedOperation const& queued) const
{
    return paused_ && !queued.priority;
}

void LocalOperationQueue::cancel(Ids::OperationId const& operationId)
{
    const auto found = std::ranges::find(operations_, operationId, &QueuedOperation::operationId);
    if (found == operations_.end())
    {
        Log::info("LocalOperationQueue: '{}' is not queued, nothing to cancel.", operationId.value());
        return;
    }
    std::ignore = found->base().cancel(true);
    complete(*found, SharedData::OperationCompletionReason::Canceled, std::nullopt);
    operations_.erase(found);
}

void LocalOperationQueue::cancelAll()
{
    // Taken out first: who hears of the cancel may queue anew.
    for (auto const& queued : std::exchange(operations_, {}))
    {
        std::ignore = queued.base().cancel(true);
        complete(queued, SharedData::OperationCompletionReason::Canceled, std::nullopt);
    }
}

void LocalOperationQueue::close()
{
    closed_ = true;
    cancelAll();
}

std::size_t LocalOperationQueue::operationCount() const
{
    return operations_.size();
}

auto LocalOperationQueue::nextToWork() -> std::deque<QueuedOperation>::iterator
{
    for (auto& queued : operations_)
        reportWaiting(queued);
    return std::ranges::find_if(
        operations_,
        [this](QueuedOperation const& queued)
        {
            return !isHeld(queued) && !queued.base().isHeldUp();
        }
    );
}

void LocalOperationQueue::reportWaiting(QueuedOperation& queued)
{
    auto const& operation = queued.base();
    auto waitsFor = operation.waitsForOthers() ? std::optional{operation.awaited()} : std::nullopt;
    if (waitsFor == queued.shownWaitingFor)
        return;
    queued.shownWaitingFor = std::move(waitsFor);
    const auto shown = queued.shownWaitingFor.value_or(PathClaims::Awaited{});
    RpcHelper::callRemoteSafely(
        *hub_,
        rpcName("onOperationWaits"),
        SharedData::OperationWaits{
            .operationId = queued.operationId,
            .waits = queued.shownWaitingFor.has_value(),
            .source = shown.path,
            .state = shown.state,
        }
    );
}

bool LocalOperationQueue::work()
{
    const auto next = nextToWork();
    if (next == operations_.end())
        return false;

    const auto result = next->base().work();
    if (!result)
    {
        complete(*next, SharedData::OperationCompletionReason::Failed, result.error());
        operations_.erase(next);
    }
    else if (*result == Operation::WorkStatus::Complete)
    {
        if (next->failed().empty() && !next->base().leftSomethingOut())
            next->base().completeClaim();
        complete(*next, SharedData::OperationCompletionReason::Completed, std::nullopt);
        operations_.erase(next);
    }
    return nextToWork() != operations_.end();
}

void LocalOperationQueue::schedule()
{
    if (scheduled_)
        return;
    scheduled_ = true;
    boost::asio::post(
        *strand_,
        [weak = weak_from_this()]()
        {
            auto self = weak.lock();
            if (!self)
                return;
            self->scheduled_ = false;
            if (self->work())
                self->schedule();
        }
    );
}

void LocalOperationQueue::complete(
    QueuedOperation const& queued,
    SharedData::OperationCompletionReason reason,
    std::optional<Operation::Error> error
)
{
    if (error)
        Log::error(Log::Toast::Skip, "Local operation failed: {}", error->toString());
    OperationCompleted completed{
        .reason = reason,
        .operationId = queued.operationId,
        .completionTime = std::chrono::system_clock::now(),
        .error = std::move(error),
        .failedEntries = queued.failed(),
    };
    if (reason == SharedData::OperationCompletionReason::Completed)
        completed.entryCount = queued.entryCount();
    if (completionObserver_)
        completionObserver_(completed);
    RpcHelper::callRemoteSafely(*hub_, rpcName("onOperationCompleted"), completed);
}

void LocalOperationQueue::setCompletionObserver(std::function<void(OperationCompleted const&)> observer)
{
    completionObserver_ = std::move(observer);
}
