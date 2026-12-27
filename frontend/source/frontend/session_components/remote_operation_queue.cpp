#include <frontend/session_components/remote_operation_queue.hpp>
#include <frontend/session_components/local_operation_router.hpp>
#include <frontend/session_components/operation_queue.hpp>
#include <frontend/terminal/file_engine.hpp>

#include <constants/sftp.hpp>
#include <log/log.hpp>
#include <shared_data/error_or_success.hpp>
#include <shared_data/file_operations/bulk_delete_progress.hpp>
#include <shared_data/file_operations/bulk_progress.hpp>
#include <shared_data/file_operations/operation_added.hpp>
#include <shared_data/file_operations/operation_completed.hpp>
#include <shared_data/file_operations/transfer_progress.hpp>
#include <utility/enum_string_convert.hpp>
#include <utility/lifetime_token.hpp>
#include <utility/overloaded.hpp>

#include <nui/frontend/utility/val_conversion.hpp>
#include <nui/frontend/val.hpp>
#include <nui/rpc.hpp>
#include <fmt/format.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <exception>
#include <iterator>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <variant>

namespace
{
    // Resumes take the big-file path, the small-file path does not honour tryContinue.
    constexpr auto resumeSize = static_cast<std::uint64_t>(Constants::bigFileCutOff) + 1;

    /**
     * @brief An id for each of @p entryCount entries and one more at the back for the card of the whole bulk.
     */
    std::vector<Ids::OperationId> generateBulkIds(std::size_t entryCount)
    {
        std::vector<Ids::OperationId> operationIds(entryCount + 1);
        std::ranges::generate(operationIds, &Ids::generateOperationId);
        return operationIds;
    }
}

struct RemoteOperationQueue::Implementation
{
    OperationQueue* cards;
    std::shared_ptr<FileEngine> fileEngine;
    Ids::SessionId sessionId;
    Ids::WorkspaceId workspaceId;

    /**
     * @brief Where the events of a sync session go.
     */
    struct SyncSessionRouting
    {
        /** @brief The remote scan, then the local one. */
        std::array<Ids::OperationId, 2> scanIds{};
        std::function<void(bool isLocal)> onScanPhaseDone{};
        std::function<void(std::string const& reason)> onScanFailed{};
        std::function<void(std::uint64_t)> onDiffProgress{};
    };
    std::unordered_map<Ids::SyncSessionId, SyncSessionRouting, Ids::IdHash> syncSessionRouting{};
    std::unordered_map<Ids::OperationId, std::function<void(SharedData::ScanProgress const&)>, Ids::IdHash>
        syncScanProgressCallbacks{};

    std::vector<Nui::RpcClient::AutoUnregister> registrations{};
    Utility::LifetimeToken lifetime{};

    std::string channel(std::string_view name) const
    {
        return fmt::format("OperationQueue::{}::{}", sessionId.value(), name);
    }

    template <typename CallbackT>
    void listen(std::string_view name, CallbackT&& callback)
    {
        registrations.push_back(Nui::RpcClient::autoRegisterFunction(channel(name), std::forward<CallbackT>(callback)));
    }

    /**
     * @brief Calls the queue in the backend, @p onDone runs unless it refused.
     */
    template <typename... ArgumentsT>
    void call(std::string const& name, std::function<void()> onDone, ArgumentsT&&... arguments)
    {
        Nui::RpcClient::callWithBackChannel(
            channel(name),
            [name, alive = lifetime.watch(), onDone = std::move(onDone)](SharedData::ErrorOrSuccess<> const& result)
            {
                if (!result)
                    return Log::error("The operation queue refused '{}': {}", name, result.error.value_or("unknown"));
                if (onDone && !alive.expired())
                    onDone();
            },
            std::forward<ArgumentsT>(arguments)...
        );
    }

    /**
     * @brief Reports the end of each of the entries of a bulk by its id. Registered before the request goes out, the
     *        first entries may end before its reply.
     */
    void watchEntries(
        std::vector<Ids::OperationId> const& operationIds,
        std::function<void(Ids::OperationId const& operationId, bool success)> const& onEachComplete
    )
    {
        if (!onEachComplete)
            return;
        // The last one is that of the whole bulk.
        for (std::size_t index = 0; index + 1 < operationIds.size(); ++index)
        {
            cards->addCompletionCallback(
                operationIds[index],
                [onEachComplete, operationId = operationIds[index]](bool success)
                {
                    onEachComplete(operationId, success);
                }
            );
        }
    }

    /**
     * @brief Drops what the backend keeps to resume the bulks @p operationIds, and their cards.
     */
    void giveUp(std::vector<Ids::OperationId> const& operationIds)
    {
        if (operationIds.empty())
            return;
        Log::error("Cannot resume {} bulk operation(s)", operationIds.size());
        cards->discardResumes(operationIds);
        for (auto const& operationId : operationIds)
            cards->removeInterrupted(operationId);
    }
};

RemoteOperationQueue::RemoteOperationQueue(Params params)
    : impl_{std::make_unique<Implementation>(Implementation{
          .cards = params.cards,
          .fileEngine = std::move(params.fileEngine),
          .sessionId = std::move(params.sessionId),
          .workspaceId = std::move(params.workspaceId),
      })}
{
    listenToQueue();
    listenToSyncSessions();
    impl_->cards->connect(*this);
    // The backend queue starts paused, and the connect request carries no queue options.
    pause(impl_->cards->pausedState().value());
    limitTransfers(impl_->cards->transferLimit());
}

RemoteOperationQueue::~RemoteOperationQueue()
{
    disconnect();
}

void RemoteOperationQueue::disconnect()
{
    impl_->registrations.clear();
    impl_->lifetime.renew();
    impl_->cards->disconnect(*this);
}

std::shared_ptr<FileEngine> RemoteOperationQueue::fileEngine() const
{
    return impl_->fileEngine;
}

void RemoteOperationQueue::listenToQueue()
{
    auto* const cards = impl_->cards;
    impl_->listen(
        "onOperationAdded",
        [cards](SharedData::OperationAdded const& added)
        {
            cards->onOperationAdded(added);
        }
    );
    for (
        auto const* name :
        {"onDownloadProgress", "onUploadProgress", "onArchiveDownloadProgress", "onArchiveUploadProgress"}
    )
    {
        impl_->listen(
            name,
            [cards](SharedData::TransferProgress const& progress)
            {
                cards->onTransferProgress(progress);
            }
        );
    }
    for (auto const* name : {"onBulkDownloadProgress", "onBulkUploadProgress"})
    {
        impl_->listen(
            name,
            [cards](SharedData::BulkProgress const& progress)
            {
                cards->onBulkProgress(progress);
            }
        );
    }
    for (auto const* name : {"onScanProgress", "onLocalScanProgress"})
    {
        impl_->listen(
            name,
            [this, cards](SharedData::ScanProgress const& progress)
            {
                // The scans of a sync session have no card.
                if (const auto found = impl_->syncScanProgressCallbacks.find(progress.operationId);
                    found != impl_->syncScanProgressCallbacks.end())
                    found->second(progress);
                cards->onScanProgress(progress);
            }
        );
    }
    impl_->listen(
        "onDeleteProgress",
        [cards](SharedData::BulkDeleteProgress const& progress)
        {
            cards->onDeleteProgress(progress);
        }
    );
    impl_->listen(
        "onOperationCompleted",
        [cards](Nui::val val)
        {
            SharedData::OperationCompleted completed{};
            try
            {
                Nui::convertFromVal(val, completed);
            }
            catch (std::exception const& exception)
            {
                return Log::error("Failed to read the completion of an operation: {}", exception.what());
            }
            cards->onOperationCompleted(std::move(completed));
        }
    );
    impl_->listen(
        "onOperationsReordered",
        [cards](SharedData::OperationsReordered const& reordered)
        {
            cards->onOperationsReordered(reordered);
        }
    );
}

void RemoteOperationQueue::listenToSyncSessions()
{
    impl_->listen(
        "onSyncScanPhaseDone",
        [this](std::string const& syncSessionId, bool isLocal)
        {
            const auto found = impl_->syncSessionRouting.find(Ids::makeSyncSessionId(syncSessionId));
            if (found == impl_->syncSessionRouting.end())
                return;
            impl_->syncScanProgressCallbacks.erase(found->second.scanIds[isLocal ? 1 : 0]);
            if (found->second.onScanPhaseDone)
                found->second.onScanPhaseDone(isLocal);
        }
    );
    impl_->listen(
        "onSyncScanFailed",
        [this](std::string const& syncSessionId, bool isLocal, std::string const& reason)
        {
            const auto found = impl_->syncSessionRouting.find(Ids::makeSyncSessionId(syncSessionId));
            if (found == impl_->syncSessionRouting.end())
                return;
            Log::error("Sync scan of the {} side failed: {}", isLocal ? "local" : "remote", reason);
            for (auto const& scanId : found->second.scanIds)
                impl_->syncScanProgressCallbacks.erase(scanId);
            if (found->second.onScanFailed)
                found->second.onScanFailed(reason);
        }
    );
    impl_->listen(
        "onSyncDiffProgress",
        [this](std::string const& syncSessionId, std::string const& comparedText)
        {
            const auto found = impl_->syncSessionRouting.find(Ids::makeSyncSessionId(syncSessionId));
            if (found == impl_->syncSessionRouting.end() || !found->second.onDiffProgress)
                return;
            std::uint64_t compared = 0;
            const auto parsed =
                std::from_chars(comparedText.data(), comparedText.data() + comparedText.size(), compared);
            if (parsed.ec == std::errc{})
                found->second.onDiffProgress(compared);
        }
    );
}

void RemoteOperationQueue::enqueueDownload(
    Paths::RemotePath const& source,
    Paths::LocalPath const& destination,
    std::uint64_t sizeBytes,
    std::function<void(std::optional<Ids::OperationId> const&, std::string const& info)> onComplete,
    bool allowOverwrite,
    bool insertRefresh,
    bool createMissingDirectories,
    SharedData::OperationMode mode
)
{
    Log::info("Frontend Operation Queue download: {} -> {}", source.value(), destination.toUtf8());
    impl_->fileEngine->addDownload(
        source,
        destination,
        sizeBytes,
        std::move(onComplete),
        allowOverwrite,
        insertRefresh,
        createMissingDirectories,
        mode
    );
}

void RemoteOperationQueue::enqueueUpload(
    Paths::LocalPath const& source,
    Paths::RemotePath const& destination,
    std::uint64_t sizeBytes,
    std::function<void(std::optional<Ids::OperationId> const&, std::string const& info)> onComplete,
    bool allowOverwrite,
    bool insertRefresh,
    bool createMissingDirectories,
    SharedData::OperationMode mode
)
{
    Log::info("Frontend Operation Queue upload: {} -> {}", source.toUtf8(), destination.value());
    impl_->fileEngine->addUpload(
        source,
        destination,
        sizeBytes,
        std::move(onComplete),
        allowOverwrite,
        insertRefresh,
        createMissingDirectories,
        mode
    );
}

void RemoteOperationQueue::enqueueRename(
    Paths::RemotePath const& oldPath,
    Paths::RemotePath const& newPath,
    std::function<void(std::optional<Ids::OperationId> const&, std::string const& info)> onComplete,
    SharedData::OperationMode mode
)
{
    Log::info("Frontend Operation Queue rename: {} -> {}", oldPath.value(), newPath.value());
    impl_->fileEngine->addRename(oldPath, newPath, std::move(onComplete), mode);
}

void RemoteOperationQueue::enqueueDelete(
    std::vector<Paths::RemotePath> const& paths,
    bool recursive,
    std::function<void(std::optional<std::vector<Ids::OperationId>> const&, std::string const& info)> onComplete,
    SharedData::OperationMode mode
)
{
    impl_->fileEngine->removeOnQueueUnchecked(paths, recursive, std::move(onComplete), mode);
}

void RemoteOperationQueue::enqueueArchiveDownload(
    std::vector<SharedData::ArchiveDownloadRoot> roots,
    Paths::LocalPath const& localArchivePath,
    int compressionCodec,
    int compressionLevel,
    bool xzExtreme,
    bool mayOverwrite,
    SharedData::OperationMode mode,
    std::function<void(std::optional<Ids::OperationId> const&, std::string const& info)> onOperationCreated
)
{
    Log::info(
        "Frontend Operation Queue archive download: {} roots -> {} (codec={}, level={}, extreme={})",
        roots.size(),
        localArchivePath.toUtf8(),
        compressionCodec,
        compressionLevel,
        xzExtreme
    );
    impl_->fileEngine->addArchiveDownload(
        std::move(roots),
        localArchivePath,
        compressionCodec,
        compressionLevel,
        xzExtreme,
        mayOverwrite,
        mode,
        [onOperationCreated =
                std::move(onOperationCreated)](std::optional<Ids::OperationId> opId, std::string const& info)
        {
            onOperationCreated(opId, info);
        }
    );
}

void RemoteOperationQueue::enqueueArchiveUpload(
    std::vector<Paths::LocalPath> localPaths,
    Paths::RemotePath const& remoteArchivePath,
    int compressionCodec,
    int compressionLevel,
    bool xzExtreme,
    bool mayOverwrite,
    SharedData::OperationMode mode,
    std::function<void(std::optional<Ids::OperationId> const&, std::string const& info)> onOperationCreated
)
{
    Log::info(
        "Frontend Operation Queue archive upload: {} paths -> {} (codec={}, level={}, extreme={})",
        localPaths.size(),
        remoteArchivePath.value(),
        compressionCodec,
        compressionLevel,
        xzExtreme
    );
    impl_->fileEngine->addArchiveUpload(
        std::move(localPaths),
        remoteArchivePath,
        compressionCodec,
        compressionLevel,
        xzExtreme,
        mayOverwrite,
        mode,
        [onOperationCreated =
                std::move(onOperationCreated)](std::optional<Ids::OperationId> opId, std::string const& info)
        {
            onOperationCreated(opId, info);
        }
    );
}

void RemoteOperationQueue::enqueueBulkDownload(
    std::vector<SharedData::BulkDownloadEntry> entries,
    bool allowOverwrite,
    bool insertRefresh,
    SharedData::OperationMode mode,
    std::function<void(Ids::OperationId const& opId, bool success)> onEachComplete,
    std::function<void(bool success, std::string const& info)> onBulkAck,
    std::function<void(std::vector<Ids::OperationId> const&)> onEnqueued
)
{
    auto operationIds = generateBulkIds(entries.size());
    impl_->watchEntries(operationIds, onEachComplete);
    if (onEnqueued)
        onEnqueued(operationIds);

    Log::info("Frontend Operation Queue bulk download: {} entries, one RPC", entries.size());
    impl_->fileEngine->addBulkDownload(
        std::move(entries), std::move(operationIds), allowOverwrite, insertRefresh, mode, std::move(onBulkAck)
    );
}

void RemoteOperationQueue::enqueueBulkUpload(
    std::vector<SharedData::BulkUploadEntry> entries,
    bool allowOverwrite,
    bool insertRefresh,
    SharedData::OperationMode mode,
    std::function<void(Ids::OperationId const& opId, bool success)> onEachComplete,
    std::function<void(bool success, std::string const& info)> onBulkAck,
    std::function<void(std::vector<Ids::OperationId> const&)> onEnqueued
)
{
    auto operationIds = generateBulkIds(entries.size());
    impl_->watchEntries(operationIds, onEachComplete);
    if (onEnqueued)
        onEnqueued(operationIds);

    Log::info("Frontend Operation Queue bulk upload: {} entries, one RPC", entries.size());
    impl_->fileEngine->addBulkUpload(
        std::move(entries), std::move(operationIds), allowOverwrite, insertRefresh, mode, std::move(onBulkAck)
    );
}

void RemoteOperationQueue::enqueueBulkDelete(
    std::vector<SharedData::BulkDeleteEntry> entries,
    bool insertRefresh,
    SharedData::OperationMode mode,
    std::function<void(bool success)> onBulkComplete,
    std::function<void(bool success, std::string const& info)> onBulkAck,
    std::function<void(Ids::OperationId const&)> onEnqueued
)
{
    const auto bulkOperationId = Ids::generateOperationId();
    if (onBulkComplete)
        impl_->cards->addCompletionCallback(bulkOperationId, std::move(onBulkComplete));
    if (onEnqueued)
        onEnqueued(bulkOperationId);

    Log::info("Frontend Operation Queue bulk delete: {} entries, one RPC", entries.size());
    impl_->fileEngine->addBulkDelete(std::move(entries), bulkOperationId, insertRefresh, mode, std::move(onBulkAck));
}

void RemoteOperationQueue::resumeInterrupted()
{
    const auto interrupted = impl_->cards->interruptedOperations();
    if (interrupted.empty())
        return;
    Log::info("Resuming {} operation(s) of the last connection", interrupted.size());

    std::vector<Ids::OperationId> bulks{};
    for (auto const& card : interrupted)
    {
        const auto operationId = card.operationId;
        if (!card.resumable)
        {
            impl_->cards->removeInterrupted(operationId);
            continue;
        }

        // The new card shows by now, the interrupted one goes in either case.
        const std::function<void(std::optional<Ids::OperationId> const&, std::string const&)> onQueued =
            impl_->lifetime.guarded(
                [this, operationId](std::optional<Ids::OperationId> const& resumed, std::string const& info)
                {
                    if (!resumed)
                        Log::error("Failed to resume the operation '{}': {}", operationId.value(), info);
                    impl_->cards->removeInterrupted(operationId);
                }
            );
        std::visit(
            Utility::overloaded{
                [&](Resumable::Download const& download)
                {
                    enqueueDownload(
                        download.source,
                        download.destination,
                        resumeSize,
                        onQueued,
                        download.allowOverwrite,
                        /*insertRefresh=*/true
                    );
                },
                [&](Resumable::Upload const& upload)
                {
                    enqueueUpload(
                        upload.source,
                        upload.destination,
                        resumeSize,
                        onQueued,
                        upload.allowOverwrite,
                        /*insertRefresh=*/true
                    );
                },
                [&](Resumable::Rename const& rename)
                {
                    enqueueRename(rename.source, rename.destination, onQueued);
                },
                [&](Resumable::Delete const& remove)
                {
                    enqueueDelete(
                        {remove.target},
                        remove.recursive,
                        [onQueued](
                            std::optional<std::vector<Ids::OperationId>> const& operationIds, std::string const& info
                        )
                        {
                            if (!operationIds || operationIds->empty())
                                return onQueued(std::nullopt, info);
                            onQueued(operationIds->front(), info);
                        }
                    );
                },
                [&](Resumable::Bulk const& bulk)
                {
                    bulks.push_back(bulk.operationId);
                },
            },
            *card.resumable
        );
    }
    if (!bulks.empty())
        resumeBulks(bulks);
}

void RemoteOperationQueue::resumeBulks(std::vector<Ids::OperationId> const& operationIds)
{
    Nui::val ids = Nui::val::array();
    for (auto const& operationId : operationIds)
        ids.call<void>("push", operationId.value());
    Nui::val parameters = Nui::val::object();
    parameters.set("sessionId", impl_->sessionId.value());
    parameters.set("operationIds", ids);
    Nui::RpcClient::callWithBackChannel(
        "SessionManager::adoptBulkResume",
        impl_->lifetime.guarded(
            [this, operationIds](Nui::val reply)
            {
                if (reply.hasOwnProperty("error"))
                {
                    Log::error("Cannot resume the bulk operations: {}", reply["error"].as<std::string>());
                    return impl_->giveUp(operationIds);
                }
                // The card of a resumed one took the place of the interrupted one.
                std::vector<Ids::OperationId> resumed{};
                Nui::convertFromVal(reply["resumed"], resumed);
                std::vector<Ids::OperationId> refused{};
                std::ranges::copy_if(
                    operationIds,
                    std::back_inserter(refused),
                    [&resumed](auto const& operationId)
                    {
                        return !std::ranges::contains(resumed, operationId);
                    }
                );
                impl_->giveUp(refused);
            }
        ),
        parameters
    );
}

void RemoteOperationQueue::openSyncSession(
    Ids::SyncSessionId syncSessionId,
    std::filesystem::path localPath,
    std::filesystem::path remotePath,
    bool respectIgnoreFiles,
    bool recursive,
    bool ignoreHidden,
    std::function<void(SharedData::ScanProgress const&)> onRemoteProgress,
    std::function<void(SharedData::ScanProgress const&)> onLocalProgress,
    std::function<void(bool)> onScanPhaseDone,
    std::function<void(std::string const&)> onScanFailed,
    std::function<void(std::uint64_t)> onDiffProgress
)
{
    const auto remoteScanId = Ids::generateOperationId();
    const auto localScanId = Ids::generateOperationId();

    // Register per-operation scan-progress + per-session routing before hitting the
    // backend so no events are missed.
    impl_->syncScanProgressCallbacks[remoteScanId] = std::move(onRemoteProgress);
    impl_->syncScanProgressCallbacks[localScanId] = std::move(onLocalProgress);
    impl_->syncSessionRouting[syncSessionId] = Implementation::SyncSessionRouting{
        .scanIds = {remoteScanId, localScanId},
        .onScanPhaseDone = std::move(onScanPhaseDone),
        .onScanFailed = std::move(onScanFailed),
        .onDiffProgress = std::move(onDiffProgress),
    };

    impl_->fileEngine->openSyncSession(
        localPath,
        remotePath,
        syncSessionId,
        remoteScanId,
        localScanId,
        respectIgnoreFiles,
        recursive,
        ignoreHidden,
        impl_->lifetime.guarded(
            [this, syncSessionId, remoteScanId, localScanId](bool success, std::string const& info)
            {
                if (success)
                    return;
                Log::error(
                    "Failed to open sync session (remoteId={}, localId={}): {}",
                    remoteScanId.value(),
                    localScanId.value(),
                    info
                );
                // No scan runs, so neither phase would ever report back.
                const auto routingIt = impl_->syncSessionRouting.find(syncSessionId);
                if (routingIt != impl_->syncSessionRouting.end() && routingIt->second.onScanFailed)
                    routingIt->second.onScanFailed(info);
            }
        )
    );
}

void RemoteOperationQueue::clearSyncSessionRouting(Ids::SyncSessionId syncSessionId)
{
    const auto routingIt = impl_->syncSessionRouting.find(syncSessionId);
    if (routingIt == impl_->syncSessionRouting.end())
        return;
    // Drop the per-scan-operation progress entries too in case a phase-done never fired.
    for (auto const& scanId : routingIt->second.scanIds)
        impl_->syncScanProgressCallbacks.erase(scanId);
    impl_->syncSessionRouting.erase(routingIt);
}

void RemoteOperationQueue::recomputeSyncDiff(
    Ids::SyncSessionId syncSessionId,
    SharedData::Sync::DiffOptions options,
    SharedData::Sync::LoadedParents loadedParents,
    std::function<void(SharedData::Sync::DiffSnapshot)> onSnapshot
)
{
    impl_->fileEngine->recomputeSyncDiff(
        syncSessionId, std::move(options), std::move(loadedParents), std::move(onSnapshot)
    );
}

void RemoteOperationQueue::loadSyncDiffChildren(
    Ids::SyncSessionId syncSessionId,
    SharedData::Sync::DiffSection section,
    std::string const& parentRelKey,
    std::uint64_t generation,
    std::function<void(std::vector<SharedData::Sync::DiffTreeNode>)> onResolved,
    std::function<void(std::string const&)> onRejected
)
{
    impl_->fileEngine->loadSyncDiffChildren(
        syncSessionId, section, parentRelKey, generation, std::move(onResolved), std::move(onRejected)
    );
}

void RemoteOperationQueue::cancelSyncDiff(Ids::SyncSessionId syncSessionId)
{
    impl_->fileEngine->cancelSyncDiff(syncSessionId);
}

void RemoteOperationQueue::closeSyncSession(Ids::SyncSessionId syncSessionId)
{
    impl_->fileEngine->closeSyncSession(syncSessionId);
}

void RemoteOperationQueue::executeSyncSelection(
    SharedData::Sync::SyncExecutionRequest request,
    std::function<void(SharedData::Sync::SyncExecutionResult)> onResolved,
    std::function<void(std::string const&)> onRejected
)
{
    const auto localDeleteId = request.localDeleteId;
    LocalOperationRouter::instance().expect(localDeleteId, impl_->workspaceId);
    impl_->fileEngine->executeSyncSelection(
        std::move(request),
        [onResolved = std::move(onResolved), localDeleteId](SharedData::Sync::SyncExecutionResult result)
        {
            if (result.localDeletes.empty())
                LocalOperationRouter::instance().forget(localDeleteId);
            onResolved(std::move(result));
        },
        [onRejected = std::move(onRejected), localDeleteId](std::string const& reason)
        {
            LocalOperationRouter::instance().forget(localDeleteId);
            onRejected(reason);
        }
    );
}

void RemoteOperationQueue::cancel(
    Ids::OperationId const& operationId,
    bool keepPartialFiles,
    std::function<void()> onCanceled
)
{
    impl_->call("cancel", std::move(onCanceled), operationId, keepPartialFiles);
}

void RemoteOperationQueue::cancelAll(CancelAll::Variant variant, std::function<void()> onCanceled)
{
    impl_->call("cancelAll", std::move(onCanceled), Utility::enumToString(CancelAll::partialFilesOnCancel(variant)));
}

void RemoteOperationQueue::pause(bool doPause)
{
    impl_->call("pauseUnpause", {}, doPause);
}

void RemoteOperationQueue::move(Ids::OperationId const& operationId, std::size_t newIndex)
{
    impl_->call("moveOperation", {}, operationId, static_cast<std::int32_t>(newIndex));
}

void RemoteOperationQueue::limitTransfers(TransferLimit::Limits const& limits)
{
    impl_->call("setTransferRateLimits", {}, limits.enabled, limits.download, limits.upload);
}

void RemoteOperationQueue::unsafeFast(bool enable, std::function<void()> onChanged)
{
    impl_->call("setUnsafeFastMode", std::move(onChanged), enable);
}

void RemoteOperationQueue::continueKept(Ids::OperationId const& operationId)
{
    impl_->fileEngine->continueKept(
        operationId,
        [operationId](bool success, std::string const& info)
        {
            if (!success)
                Log::error("Cannot continue the transfer {}: {}", operationId.value(), info);
        }
    );
}

void RemoteOperationQueue::forgetKept(std::vector<Ids::OperationId> operationIds)
{
    impl_->call("forgetKept", {}, std::move(operationIds));
}

void RemoteOperationQueue::discardKept(
    std::vector<Ids::OperationId> operationIds,
    std::function<void(std::vector<Ids::OperationId> const& discarded)> onDiscarded
)
{
    impl_->fileEngine->discardKept(
        operationIds,
        [operationIds, onDiscarded = std::move(onDiscarded)](bool success, std::string const& info)
        {
            if (!success)
                return Log::error(
                    "Cannot delete the partial files of {} canceled transfer(s): {}", operationIds.size(), info
                );
            onDiscarded(operationIds);
        }
    );
}
