#include <backend/sftp/operation_queue.hpp>
#include <utility/error_message.hpp>
#include <utility/localized_message.hpp>
#include <backend/rpc_helper.hpp>
#include <paths/common_parent.hpp>
#include <paths/native.hpp>
#include <nui/utility/scope_exit.hpp>
#include <backend/local_delete_guard.hpp>
#include <backend/sftp/parallel_budget.hpp>
#include <backend/sftp/sequential_scan_progress.hpp>
#include <backend/sftp/transfer_path.hpp>
#include <shared_data/file_operations/transfer_progress.hpp>
#include <shared_data/file_operations/bulk_progress.hpp>
#include <shared_data/file_operations/bulk_delete_progress.hpp>
#include <shared_data/file_operations/scan_progress.hpp>
#include <shared_data/file_operations/operation_added.hpp>
#include <shared_data/file_operations/operation_completed.hpp>
#include <shared_data/file_operations/operations_reordered.hpp>
#include <shared_data/error_or_success.hpp>
#include <shared_data/is_paused.hpp>
#include <shared_data/unsafe_fast_mode_state.hpp>

#include <boost/asio/post.hpp>
#include <gimo.hpp>
#include <gimo_ext/std-expected.hpp>

#include <log/log.hpp>
#include <utility/overloaded.hpp>

#include <algorithm>
#include <array>
#include <cassert>
#include <filesystem>
#include <functional>
#include <future>
#include <iterator>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

using namespace std::chrono_literals;

namespace
{
    /**
     * @brief The size of the file at @p path, 0 when it cannot be read.
     */
    std::uintmax_t localFileSize(std::filesystem::path const& path)
    {
        std::error_code error{};
        const auto size = std::filesystem::file_size(path, error);
        return error ? 0u : size;
    }

    /**
     * @brief No path instead of an unset one, which the frontend would refuse to read.
     */
    template <typename PathT>
    std::optional<PathT> unlessEmpty(PathT path)
    {
        if (path.empty())
            return std::nullopt;
        return path;
    }

    /**
     * @brief The closest directory holding the path @p member of every file of a prescanned bulk.
     */
    template <typename FileT, typename PathT>
    PathT commonParentOf(std::vector<FileT> const& files, PathT FileT::* member)
    {
        std::vector<PathT> paths;
        paths.reserve(files.size());
        std::ranges::transform(files, std::back_inserter(paths), member);
        auto parent = Paths::commonParentOf(std::span<PathT const>{paths});
        return parent ? *std::move(parent) : PathT{};
    }

    using ProgressObservers = std::unordered_map<Ids::OperationId, OperationQueue::ProgressObserver, Ids::IdHash>;

    /**
     * @brief Holds back the progress the operations of a queue report while a batch of them works on this thread, so
     *        the queue hands it on before the completions of that batch instead of after them.
     */
    class HeldProgress
    {
      public:
        using Delivery = std::function<void()>;

        /**
         * @brief Holds back the progress of the operations of @p queue in @p deliveries until destroyed. @p queue is
         *        only compared, it may be gone.
         */
        HeldProgress(OperationQueue const* queue, std::vector<Delivery>& deliveries)
            : queue_{queue}
            , deliveries_{&deliveries}
            , outer_{std::exchange(current_, this)}
        {}
        ~HeldProgress()
        {
            current_ = outer_;
        }
        HeldProgress(HeldProgress const&) = delete;
        HeldProgress& operator=(HeldProgress const&) = delete;
        HeldProgress(HeldProgress&&) = delete;
        HeldProgress& operator=(HeldProgress&&) = delete;

        /**
         * @brief Holds @p delivery back when a batch of @p queue works on this thread.
         * @return False when none does, @p delivery is left as it was then.
         */
        static bool holdBack(OperationQueue const& queue, Delivery& delivery)
        {
            if (current_ == nullptr || current_->queue_ != &queue)
                return false;
            current_->deliveries_->push_back(std::move(delivery));
            return true;
        }

      private:
        inline static thread_local HeldProgress* current_{nullptr};
        OperationQueue const* queue_;
        std::vector<Delivery>* deliveries_;
        HeldProgress* outer_;
    };

    /**
     * @brief Runs @p delivery of progress on the strand of @p queue: after the batch it was reported in when that works
     *        on this thread, else as soon as the strand is free.
     */
    void deliverProgress(OperationQueue const& queue, HeldProgress::Delivery delivery)
    {
        if (!HeldProgress::holdBack(queue, delivery))
            queue.within_strand_do(std::move(delivery));
    }

    /**
     * @brief Tells the observer of the operation of @p progress in @p observers, if it has one. It runs as a copy, so
     *        it may end its operation, which drops it from @p observers.
     */
    template <typename ProgressT>
    void tellObserver(ProgressObservers const& observers, ProgressT const& progress)
    {
        const auto found = observers.find(progress.operationId);
        if (found == observers.end())
            return;
        const auto observer = found->second;
        observer(OperationQueue::OperationProgress{progress});
    }

    /**
     * @brief Whether @p result ends its operation, completed or failed.
     */
    bool endsOperation(std::expected<Operation::WorkStatus, Operation::Error> const& result)
    {
        return !result.has_value() || result.value() == Operation::WorkStatus::Complete;
    }

    bool changedSinceCompare(SharedData::OperationError const& error)
    {
        return error.type == SharedData::OperationErrorType::ChangedSinceCompare;
    }

    /**
     * @brief @p completed as it ends an operation whose owner asks about changed destinations itself, see
     *        OperationQueue::leaveChangedDestinationsToOwner.
     */
    void leaveChangesToOwner(OperationQueue::OperationCompleted& completed)
    {
        if (completed.reason == SharedData::OperationCompletionReason::Failed && completed.error &&
            changedSinceCompare(*completed.error))
            completed.reason = SharedData::OperationCompletionReason::Canceled;
        std::erase_if(
            completed.failedEntries,
            [](auto const& failed)
            {
                return changedSinceCompare(failed.second);
            }
        );
    }

    OperationQueue::PartialFilesOnCancel partialFilesOnCancel(bool keepPartialFiles)
    {
        return keepPartialFiles ? OperationQueue::PartialFilesOnCancel::Kept
                                : OperationQueue::PartialFilesOnCancel::Deleted;
    }

    void forceTryContinue(Persistence::SftpOptions& options)
    {
        options.downloadOptions = options.downloadOptions.value_or(Persistence::DownloadOptions{});
        options.downloadOptions->tryContinue = true;
        options.uploadOptions = options.uploadOptions.value_or(Persistence::UploadOptions{});
        options.uploadOptions->tryContinue = true;
    }

    /**
     * @brief Deletes the partial file @p path on the processing thread.
     * @return Whether there is none any more. A transfer that never started has none.
     */
    bool isGoneInStrand(RemoteIo::IRemoteFileSystem& fileSystem, Paths::RemotePath const& path)
    {
        const auto removed = fileSystem.inStrand(RemoteIo::RemoveFile{.path = path});
        if (removed)
        {
            Log::info("Removed the partial file '{}'.", path.value());
            return true;
        }
        if (removed.error().kind == RemoteIo::RemoteErrorKind::NoSuchFile)
            return true;
        Log::warn("Cannot remove the partial file '{}': {}", path.value(), removed.error().toString());
        return false;
    }

    Operation::Error cannotContinue()
    {
        return {
            .type = SharedData::OperationErrorType::ImplementationError, .extraInfo = "Nothing is left to continue"
        };
    }

    /**
     * @brief How @p operation is queued anew, nothing for a scan, an archive transfer and a bulk, which has a backup.
     */
    std::optional<KeptContinuation> continuationOf(Operation const& operation)
    {
        const auto describe = [&operation](auto const& transfer)
        {
            return KeptSingleTransfer{
                .type = operation.type(),
                .localPath = transfer.localPath(),
                .remotePath = transfer.remotePath(),
                .allowOverwrite = transfer.mayOverwrite(),
                .createMissingDirectories = transfer.createsMissingDirectories(),
            };
        };
        if (operation.type() == SharedData::OperationType::Download)
            return describe(static_cast<DownloadOperation const&>(operation));
        // The save of a document sends its content, which has no local file.
        if (operation.type() == SharedData::OperationType::Upload &&
            !static_cast<UploadOperation const&>(operation).localPath().empty())
            return describe(static_cast<UploadOperation const&>(operation));
        if (operation.type() == SharedData::OperationType::Rename)
        {
            auto const& rename = static_cast<RenameOperation const&>(operation);
            return InterruptedRename{.source = rename.sourcePath(), .destination = rename.destinationPath()};
        }
        if (operation.type() == SharedData::OperationType::Delete)
        {
            auto const& remove = static_cast<DeleteOperation const&>(operation);
            return InterruptedDelete{.target = remove.remotePath(), .recursive = remove.isRecursive()};
        }
        return std::nullopt;
    }

    OperationQueue::OperationCompleted makeCompletedOperation(
        OperationQueue::CompletionReason reason,
        Ids::OperationId operationId,
        Operation const& operation,
        std::optional<Operation::Error> error = std::nullopt
    )
    {
        OperationQueue::OperationCompleted completed{
            .reason = reason,
            .operationId = std::move(operationId),
            .completionTime = std::chrono::system_clock::now(),
            .error = std::move(error),
        };
        const auto transferPaths = [&completed](auto const& transfer)
        {
            completed.localPath = unlessEmpty(transfer.localPath());
            completed.remotePath = unlessEmpty(transfer.remotePath());
        };
        const auto bulkFailures = [&completed](BulkTransferOperation const& bulk)
        {
            completed.failedEntries = bulk.getFailed();
            completed.indexedFailures = bulk.indexedFailures();
            if (completed.reason == OperationQueue::CompletionReason::Completed)
                completed.entryCount = bulk.entryCount();
        };
        operation.visit(
            Utility::overloaded(
                [&](DownloadOperation const& download)
                {
                    transferPaths(download);
                },
                [&](UploadOperation const& upload)
                {
                    transferPaths(upload);
                },
                [&](ScanOperation const& scan)
                {
                    completed.remotePath = unlessEmpty(scan.remotePath());
                },
                [&](LocalScanOperation const& scan)
                {
                    completed.localPath = unlessEmpty(scan.localPath());
                },
                [&](BulkDownloadOperation const& bulk)
                {
                    bulkFailures(bulk);
                },
                [&](BulkUploadOperation const& bulk)
                {
                    bulkFailures(bulk);
                },
                [&](DeleteOperation const& deletion)
                {
                    completed.remotePath = unlessEmpty(deletion.remotePath());
                    completed.failedEntries = deletion.getFailed();
                },
                [](LocalDeleteOperation const&) {},
                [&](RemoteCopyOperation const& copy)
                {
                    completed.failedEntries = copy.getFailed();
                    if (completed.reason == OperationQueue::CompletionReason::Completed)
                        completed.entryCount = copy.entryCount();
                },
                [&](RenameOperation const& rename)
                {
                    completed.remotePath = unlessEmpty(rename.destinationPath());
                },
                [](ArchiveDownloadOperation const&) {},
                [](ArchiveUploadOperation const&) {},
                [](std::nullopt_t) {}
            )
        );
        return completed;
    }

    /**
     * @brief The resume backup of the directory transfer @p source to @p destination: the directory alone, a resume
     *        scans it again.
     */
    template <typename RequestT, typename SourceT, typename DestinationT>
    RequestT directoryResumeRequest(
        SourceT const& source,
        DestinationT const& destination,
        bool allowOverwrite,
        bool insertRefresh,
        SharedData::OperationMode mode
    )
    {
        RequestT request{.allowOverwrite = allowOverwrite, .insertRefresh = insertRefresh, .mode = mode};
        request.entries.push_back({.source = source, .destination = destination, .isDirectory = true});
        return request;
    }

    DownloadOperation::DownloadOperationOptions
    resolveDownloadOptions(Persistence::DownloadOptions const& opts, std::chrono::seconds futureTimeout)
    {
        const auto def = DownloadOperation::DownloadOperationOptions{};
        return {
            .tempFileSuffix = opts.tempFileSuffix.value_or(def.tempFileSuffix),
            .mayOverwrite = opts.mayOverwrite.value_or(def.mayOverwrite),
            .reserveSpace = opts.reserveSpace.value_or(def.reserveSpace),
            .tryContinue = opts.tryContinue.value_or(def.tryContinue),
            .inheritPermissions = opts.inheritPermissions.value_or(def.inheritPermissions),
            .doCleanup = opts.doCleanup.value_or(def.doCleanup),
            .filePermissions = opts.customFilePermissions ? opts.customFilePermissions : def.filePermissions,
            .directoryPermissions =
                opts.customDirectoryPermissions ? opts.customDirectoryPermissions : def.directoryPermissions,
            .futureTimeout = futureTimeout,
            .symlinkHandling = opts.symlinkHandling.value_or(def.symlinkHandling),
            .markAsDownloaded = opts.markAsDownloaded.value_or(def.markAsDownloaded),
        };
    }

    UploadOperation::UploadOperationOptions
    resolveUploadOptions(Persistence::UploadOptions const& opts, std::chrono::seconds futureTimeout)
    {
        const auto def = UploadOperation::UploadOperationOptions{};
        return {
            .tempFileSuffix = opts.tempFileSuffix.value_or(def.tempFileSuffix),
            .mayOverwrite = opts.mayOverwrite.value_or(def.mayOverwrite),
            .tryContinue = opts.tryContinue.value_or(def.tryContinue),
            .inheritPermissions = opts.inheritPermissions.value_or(def.inheritPermissions),
            .filePermissions = opts.customFilePermissions ? opts.customFilePermissions : def.filePermissions,
            .directoryPermissions =
                opts.customDirectoryPermissions ? opts.customDirectoryPermissions : def.directoryPermissions,
            .futureTimeout = futureTimeout,
            .symlinkHandling = opts.symlinkHandling.value_or(def.symlinkHandling),
        };
    }

    /**
     * @brief Why the upload of @p localPath is refused, its status (@p status, @p statusError) unreadable. A source
     *        that may vanish and is gone is nothing that failed. The error is logged with @p failureToast.
     */
    Operation::Error refusedSource(
        Paths::LocalPath const& localPath,
        std::filesystem::file_status status,
        std::error_code const& statusError,
        bool sourceMayVanish,
        Log::Toast failureToast
    )
    {
        if (sourceMayVanish && status.type() == std::filesystem::file_type::not_found)
        {
            Log::debug("Not uploading '{}', it is gone.", localPath.toUtf8());
            return Operation::Error{.type = Operation::ErrorType::FileNotFound};
        }
        Log::error(
            failureToast, "Failed to stat local file '{}': {}", localPath.toUtf8(), Utility::errorMessage(statusError)
        );
        return Operation::Error{.type = Operation::ErrorType::FileStatFailed};
    }
}

struct OperationQueue::WorkResult
{
    /** @brief The index of the operation at the head of its queue. */
    std::size_t index;
    std::expected<Operation::WorkStatus, Operation::Error> result;
};

/**
 * @brief Operations from the head of one queue that work on a processing thread while the strand stays free. It owns
 *        them until it returned to the strand, run or dropped, where finishBatch puts them back.
 */
struct OperationQueue::Batch
{
    std::weak_ptr<OperationQueue> queue{};
    /** @brief The queue, only compared. */
    OperationQueue const* identity{nullptr};
    std::shared_ptr<boost::asio::strand<boost::asio::any_io_executor>> queueStrand{};
    bool priority{false};
    /** @brief The operation that fails for all when the processing thread drops the batch. */
    std::size_t strandIndex{0};
    QueuedOperations operations{};
    std::vector<WorkResult> results{};
    std::vector<HeldProgress::Delivery> heldProgress{};
    bool ran{false};
    /** @brief Set once the batch left its processing thread, run or dropped. */
    std::atomic_bool returned{false};

    void run()
    {
        const HeldProgress holding{identity, heldProgress};
        results = workHead(operations, operations.size(), true);
        ran = true;
    }

    /**
     * @brief Blocks until the batch left its processing thread.
     */
    void waitUntilReturned() const
    {
        returned.wait(false);
    }

    /**
     * @brief Hands @p batch back to the strand of its queue, once.
     */
    static void returnToStrand(std::shared_ptr<Batch> const& batch)
    {
        if (batch->returned.exchange(true))
            return;
        batch->returned.notify_all();
        boost::asio::post(
            *batch->queueStrand,
            [batch]()
            {
                if (const auto queue = batch->queue.lock())
                    queue->finishBatch(batch);
            }
        );
    }

    /**
     * @brief Returns its batch when the processing thread drops the task without running it.
     */
    struct Dispatched
    {
        explicit Dispatched(std::shared_ptr<Batch> dispatched)
            : batch{std::move(dispatched)}
        {}
        ~Dispatched()
        {
            returnToStrand(batch);
        }
        Dispatched(Dispatched const&) = delete;
        Dispatched& operator=(Dispatched const&) = delete;
        Dispatched(Dispatched&&) = delete;
        Dispatched& operator=(Dispatched&&) = delete;

        std::shared_ptr<Batch> batch;
    };
};

template <typename FunctionT>
void OperationQueue::onStrand(FunctionT&& request)
{
    within_strand_do(
        [weak = weak_from_this(), request = std::forward<FunctionT>(request)]() mutable
        {
            if (const auto self = weak.lock())
                request(*self);
        }
    );
}

OperationQueue::OperationQueue(
    boost::asio::any_io_executor executor,
    std::shared_ptr<boost::asio::strand<boost::asio::any_io_executor>> strand,
    Nui::Window& wnd,
    Nui::RpcHub& hub,
    Persistence::SftpOptions sftpOpts,
    Ids::SessionId sessionId,
    std::shared_ptr<UnfinishedOperations> unfinishedOperations,
    int parallelism
)
    : RpcHelper::StrandRpc{executor, strand, wnd, hub}
    , sftpOpts_{std::move(sftpOpts)}
    , sessionId_{std::move(sessionId)}
    , parallelism_{parallelism}
    , bulkConcurrency_{sftpOpts_.bulkConcurrency.value_or(Persistence::defaultBulkConcurrency)}
    , unfinishedOperations_{std::move(unfinishedOperations)}
    , turnTimer_{*strand}
{
    limitParallelism(std::nullopt);
}

void OperationQueue::limitParallelism(std::optional<std::size_t> maxParallelTransfers)
{
    const auto limits = parallelLimits(parallelism_, bulkConcurrency_, maxParallelTransfers);
    parallelism_ = limits.parallelism;
    bulkConcurrency_ = limits.bulkConcurrency;
}

std::string OperationQueue::rpcName(std::string_view event) const
{
    return fmt::format("OperationQueue::{}::{}", sessionId_.value(), event);
}

auto OperationQueue::makeScanProgressCallback(std::string_view eventName, Ids::OperationId operationId)
    -> std::function<void(std::uint64_t, std::uint64_t, std::uint64_t)>
{
    return [weak = weak_from_this(),
               name = rpcName(eventName),
               operationId](std::uint64_t totalBytes, std::uint64_t currentIndex, std::uint64_t totalScanned)
    {
        auto self = weak.lock();
        if (!self)
            return;
        // May be invoked from the processing strand (batched umbrella), so the RPC call goes back onto the asio
        // strand that owns the hub, in order with the transfer progress of the same batch.
        deliverProgress(
            *self,
            [weak, name, operationId, totalBytes, currentIndex, totalScanned]()
            {
                auto self = weak.lock();
                if (!self)
                    return;
                RpcHelper::callRemoteSafely(
                    *self->hub_,
                    name,
                    SharedData::ScanProgress{
                        .operationId = operationId,
                        .totalBytes = totalBytes,
                        .currentIndex = currentIndex,
                        .totalScanned = totalScanned,
                    }
                );
            }
        );
    };
}

auto OperationQueue::makeDeleteProgressCallback(Ids::OperationId operationId)
    -> std::function<void(std::string const&, std::uint64_t, std::uint64_t)>
{
    return [weak = weak_from_this(), operationId, name = rpcName("onDeleteProgress")](
               std::string const& path, std::uint64_t itemsDeleted, std::uint64_t totalItems
           )
    {
        auto self = weak.lock();
        if (!self)
            return;
        RpcHelper::callRemoteSafely(
            *self->hub_,
            name,
            SharedData::BulkDeleteProgress{
                .operationId = operationId,
                .currentFile = path,
                .filesDeleted = itemsDeleted,
                .totalFiles = totalItems,
            }
        );
    };
}

auto OperationQueue::makeUploadProgressCallback(Ids::OperationId operationId)
    -> decltype(UploadOperation::UploadOperationOptions::progressCallback)
{
    return [weak = weak_from_this(),
               operationId,
               name = rpcName("onUploadProgress")](auto min, auto max, auto current, auto bytesPerSecond)
    {
        auto self = weak.lock();
        if (!self)
            return;
        deliverProgress(
            *self,
            [weak, name, operationId, min, max, current, bytesPerSecond]()
            {
                auto self = weak.lock();
                if (!self)
                    return;
                const SharedData::TransferProgress progress{
                    .operationId = operationId,
                    .min = min,
                    .max = max,
                    .current = current,
                    .bytesPerSecond = bytesPerSecond,
                };
                RpcHelper::callRemoteSafely(*self->hub_, name, progress);
                tellObserver(self->progressObservers_, progress);
            }
        );
    };
}

auto OperationQueue::makeBulkProgressCallback(std::string_view eventName, Ids::OperationId operationId)
    -> BulkProgressCallback
{
    return [weak = weak_from_this(), name = rpcName(eventName), operationId](SharedData::BulkProgress progress)
    {
        auto self = weak.lock();
        if (!self)
            return;
        // Invoked from the processing strand, marshal the RPC call back onto the asio
        // strand that owns the hub.
        progress.operationId = operationId;
        deliverProgress(
            *self,
            [weak, name, progress = std::move(progress)]()
            {
                auto self = weak.lock();
                if (!self)
                    return;
                RpcHelper::callRemoteSafely(*self->hub_, name, progress);
                tellObserver(self->progressObservers_, progress);
            }
        );
    };
}

void OperationQueue::cancelAll(PartialFilesOnCancel partialFiles)
{
    cancelEvery(
        partialFiles,
        [](Operation const&)
        {
            return true;
        },
        {}
    );
}

void OperationQueue::cancelAllButSaves(PartialFilesOnCancel partialFiles, std::function<void()> onCancelled)
{
    cancelEvery(
        partialFiles,
        [](Operation const& operation)
        {
            return !operation.queuesFirst();
        },
        std::move(onCancelled)
    );
}

std::size_t OperationQueue::operationsButSaves() const
{
    const auto isNoSave = [](QueuedOperations::value_type const& queued)
    {
        return !queued.second->queuesFirst();
    };
    auto count = std::ranges::count_if(priorityOperations_, isNoSave) + std::ranges::count_if(operations_, isNoSave);
    // The processing thread works the operations of the batch, it never changes the deque or what they upload.
    if (batch_)
        count += std::ranges::count_if(batch_->operations, isNoSave);
    return static_cast<std::size_t>(count);
}

void OperationQueue::cancelEvery(
    PartialFilesOnCancel partialFiles,
    std::function<bool(Operation const&)> cancels,
    std::function<void()> onCancelled
)
{
    const WakeOnReturn wakeOnReturn{*this};
    onStrand(
        [partialFiles, cancels = std::move(cancels), onCancelled = std::move(onCancelled)](OperationQueue& self) mutable
        {
            // Taken out first: an owner hearing of its cancel may queue anew.
            QueuedOperations cancelled;
            for (auto* queue : {&self.priorityOperations_, &self.operations_})
            {
                for (auto iter = queue->begin(); iter != queue->end();)
                {
                    if (!cancels(*iter->second))
                    {
                        ++iter;
                        continue;
                    }
                    cancelled.push_back(std::move(*iter));
                    iter = queue->erase(iter);
                }
            }
            // Those in the batch out are cancelled once they are back, what is queued after this stays.
            std::vector<Ids::OperationId> batched;
            if (self.batch_)
            {
                for (auto const& [id, operation] : self.batch_->operations)
                {
                    if (cancels(*operation))
                        batched.push_back(id);
                }
            }
            std::vector<decltype(self.syncScanCallbacks_)::mapped_type> waiting;
            for (auto iter = self.syncScanCallbacks_.begin(); iter != self.syncScanCallbacks_.end();)
            {
                const auto inBatch = std::ranges::any_of(
                    batched,
                    [&iter](Ids::OperationId const& id)
                    {
                        return id.value() == iter->first;
                    }
                );
                if (inBatch)
                {
                    ++iter;
                    continue;
                }
                waiting.push_back(std::move(iter->second));
                iter = self.syncScanCallbacks_.erase(iter);
            }
            for (auto& callback : waiting)
                callback(std::unexpected(Utility::localizedMessage("backend.sync.scanCancelled")));
            for (auto& [id, operation] : cancelled)
                self.completeCancelledByUser(id, *operation, partialFiles);
            for (auto const& id : batched)
            {
                self.afterBatch(
                    [&self, id, partialFiles]()
                    {
                        self.cancelQueued(id, partialFiles);
                    }
                );
            }
            Log::info("The operations in the queue have been canceled.");
            if (!onCancelled)
                return;
            if (batched.empty())
                return onCancelled();
            self.afterBatch(std::move(onCancelled));
        }
    );
}

void OperationQueue::dropAll()
{
    const WakeOnReturn wakeOnReturn{*this};
    onStrand(
        [](OperationQueue& self)
        {
            // The operations of the batch out back first, so they are dropped too.
            self.drainBatch();
            self.operations_.clear();
            self.priorityOperations_.clear();
            // Progress they reported may still be on its way to the strand.
            self.progressObservers_.clear();
            auto waiting = std::exchange(self.syncScanCallbacks_, {});
            for (auto& [id, callback] : waiting)
                callback(std::unexpected(Utility::localizedMessage("backend.sync.scanCancelled")));
            Log::info("All operations in the queue have been dropped.");
        }
    );
}

void OperationQueue::cancel(Ids::OperationId id, PartialFilesOnCancel partialFiles)
{
    const WakeOnReturn wakeOnReturn{*this};
    onStrand(
        [id = std::move(id), partialFiles](OperationQueue& self)
        {
            self.onOperation(
                id,
                [&self, id, partialFiles]()
                {
                    self.cancelQueued(id, partialFiles);
                }
            );
        }
    );
}

void OperationQueue::cancelQueued(Ids::OperationId const& id, PartialFilesOnCancel partialFiles)
{
    const auto cancelled = takeOperation(id);
    failSyncScan(id, Utility::localizedMessage("backend.sync.scanCancelled"));
    if (cancelled)
        completeCancelledByUser(id, *cancelled, partialFiles);
}

std::expected<void, std::string>
OperationQueue::continueKept(std::shared_ptr<RemoteIo::IRemoteFileSystem> const& fileSystem, Ids::OperationId const& id)
{
    // A cancel of it that still waits for the batch out stores what it kept only then.
    if (std::ranges::contains(batchOperationIds(), id))
        drainBatch();
    auto kept = unfinishedOperations_->beginResume(id, SharedData::UnfinishedState::Kept);
    if (!kept)
        return std::unexpected(fmt::format("nothing of '{}' can continue", id.value()));
    // The options are read while an operation is added.
    const auto configured = sftpOpts_;
    const Nui::ScopeExit restoreOptions{[this, &configured]() noexcept
        {
            sftpOpts_ = configured;
        }};
    forceTryContinue(sftpOpts_);
    return queueAgain(fileSystem, id, *std::move(kept)) >>= gimo::or_map_error(&Operation::Error::toString);
}

std::expected<void, Operation::Error> OperationQueue::queueAgain(
    std::shared_ptr<RemoteIo::IRemoteFileSystem> const& fileSystem,
    Ids::OperationId const& id,
    UnfinishedOperation unfinished
)
{
    if (unfinished.claim)
        claimToInherit_.emplace(id, std::move(unfinished.claim));
    const Nui::ScopeExit noLongerInherits{[this]() noexcept
        {
            claimToInherit_.reset();
        }};
    auto queued = queueContinuation(fileSystem, id, *std::move(unfinished.continuation));
    if (!queued)
    {
        unfinishedOperations_->refused(id);
        return queued;
    }
    if (auto* const operation = findOperation(id); operation)
    {
        operation->inheritPartialFiles(std::move(unfinished.partialFiles));
        operation->inheritTurns(std::move(unfinished.turns));
    }
    if (const auto canceled = unfinishedOperations_->resumed(id); canceled)
        cancel(id, *canceled);
    return queued;
}

std::expected<void, Operation::Error> OperationQueue::queueContinuation(
    std::shared_ptr<RemoteIo::IRemoteFileSystem> const& fileSystem,
    Ids::OperationId const& id,
    KeptContinuation continuation
)
{
    return std::visit(
        Utility::overloaded{
            [&](BulkResumeEntry& bulk) -> std::expected<void, Operation::Error>
            {
                return adoptBulkResume(fileSystem, id, std::move(bulk));
            },
            [&](KeptSingleTransfer const& single) -> std::expected<void, Operation::Error>
            {
                // The big-file path, the small-file path does not continue a partial file.
                const auto added = single.type == SharedData::OperationType::Download
                    ? addDownloadOperation(
                          fileSystem,
                          id,
                          single.localPath,
                          single.remotePath,
                          single.allowOverwrite,
                          /*isBigFile=*/true,
                          /*insertRefresh=*/true,
                          single.createMissingDirectories
                      )
                    : addUploadOperation(
                          fileSystem,
                          id,
                          single.localPath,
                          single.remotePath,
                          single.allowOverwrite,
                          /*isBigFile=*/true,
                          /*insertRefresh=*/true,
                          single.createMissingDirectories
                      );
                return added;
            },
            [&](InterruptedRename const& rename)
            {
                return addRenameOperation(fileSystem, id, rename.source, rename.destination);
            },
            [&](InterruptedDelete const& remove)
            {
                return addDeleteOperation(fileSystem, id, remove.target, remove.recursive, /*insertRefresh=*/true);
            },
        },
        continuation
    );
}

void OperationQueue::discardKept(
    std::shared_ptr<RemoteIo::IRemoteFileSystem> const& fileSystem,
    Ids::OperationId const& id
)
{
    const WakeOnReturn wakeOnReturn{*this};
    afterBatch(
        [this, fileSystem, id]()
        {
            if (findOperation(id))
                return cancelQueued(id, PartialFilesOnCancel::Deleted);
            const auto state = unfinishedOperations_->cancel(id, PartialFilesOnCancel::Deleted, partialFilesInUse());
            reportUnfinished({{.operationId = id, .state = state}});
            if (state == SharedData::UnfinishedState::ToDelete)
                deleteDuePartialFiles(fileSystem);
        }
    );
}

Operation::KeptPartialFiles OperationQueue::partialFilesInUse() const
{
    Operation::KeptPartialFiles inUse{};
    for (auto const* queue : {&priorityOperations_, &operations_})
    {
        for (auto const& [id, operation] : *queue)
            inUse.append(operation->partialFilesInUse());
    }
    if (fileLine_.files)
        inUse.append(Operation::partialFilesIn(*fileLine_.files, fileLine_.server));
    return inUse;
}

void OperationQueue::deleteDuePartialFiles(std::shared_ptr<RemoteIo::IRemoteFileSystem> const& fileSystem)
{
    if (batch_)
    {
        return afterBatch(
            [this, fileSystem]()
            {
                deleteDuePartialFiles(fileSystem);
            }
        );
    }
    auto due = unfinishedOperations_->toDelete(partialFilesInUse());
    if (due.empty())
        return;
    fileSystem->perform(
        [weak = weak_from_this(),
            weakFileSystem = std::weak_ptr<RemoteIo::IRemoteFileSystem>{fileSystem},
            unfinishedOperations = unfinishedOperations_,
            due = std::move(due)]()
        {
            const auto locked = weakFileSystem.lock();
            if (!locked)
                return;
            std::vector<SharedData::UnfinishedOperationState> states{};
            for (auto const& [operationId, paths] : due)
            {
                // Every one is tried, whatever became of those before.
                const auto left = std::ranges::count_if(
                    paths,
                    [&locked](Paths::RemotePath const& path)
                    {
                        return !isGoneInStrand(*locked, path);
                    }
                );
                if (left == 0)
                    unfinishedOperations->deleted(operationId);
                states.push_back({.operationId = operationId, .state = unfinishedOperations->state(operationId)});
            }
            if (const auto self = weak.lock(); self)
                self->reportUnfinished(std::move(states));
        }
    );
}

void OperationQueue::reportUnfinished(std::vector<SharedData::UnfinishedOperationState> operations) const
{
    RpcHelper::callRemoteSafely(
        *hub_,
        rpcName("onUnfinishedOperations"),
        SharedData::UnfinishedOperationStates{.operations = std::move(operations)}
    );
}

void OperationQueue::forgetKept(Ids::OperationId id)
{
    onStrand(
        [id = std::move(id)](OperationQueue& self)
        {
            self.onOperation(
                id,
                [&self, id]()
                {
                    const auto goesOn = self.findOperation(id) != nullptr;
                    if (goesOn)
                        self.cancelQueued(id, PartialFilesOnCancel::Kept);
                    if (self.unfinishedOperations_->forget(id))
                        Log::info("OperationQueue: forgot the kept transfer '{}', its partial files stay.", id.value());
                    // Takes away the card it came back with.
                    if (goesOn)
                        self.reportUnfinished({{.operationId = id, .state = SharedData::UnfinishedState::None}});
                }
            );
        }
    );
}

void OperationQueue::cancelUpload(Ids::OperationId id, UploadOperation::PartialFile partial)
{
    const WakeOnReturn wakeOnReturn{*this};
    onStrand(
        [id = std::move(id), partial](OperationQueue& self)
        {
            self.onOperation(
                id,
                [&self, id, partial]()
                {
                    const auto cancelled = self.takeOperation(id);
                    if (!cancelled)
                        return;
                    if (cancelled->type() == SharedData::OperationType::Upload)
                        static_cast<UploadOperation&>(*cancelled).partialFileOnCancel(partial);
                    self.completeCancelled(id, *cancelled);
                }
            );
        }
    );
}

void OperationQueue::discardPartialUpload(
    std::shared_ptr<RemoteIo::IRemoteFileSystem> const& fileSystem,
    Paths::RemotePath const& remotePath,
    std::function<void()> onDone
)
{
    const WakeOnReturn wakeOnReturn{*this};
    const auto suffix = Persistence::effectiveTempFileSuffix(
        sftpOpts_.uploadOptions.value_or(Persistence::UploadOptions{}).tempFileSuffix
    );
    const auto partial = remotePath.withFilenameSuffix(suffix);
    const auto isWritten = [this, &partial]()
    {
        return fileLine_.files &&
            std::ranges::contains(fileLine_.files->partialFiles(fileLine_.server), partial->value());
    };
    if (!partial || isWritten())
    {
        boost::asio::post(*strand_, std::move(onDone));
        return;
    }
    fileSystem->perform(
        [weak = std::weak_ptr<RemoteIo::IRemoteFileSystem>{fileSystem},
            partial = *partial,
            strand = strand_,
            onDone = std::move(onDone)]()
        {
            if (const auto locked = weak.lock())
            {
                if (const auto removed = locked->inStrand(RemoteIo::RemoveFile{.path = partial}); removed.has_value())
                    Log::info("OperationQueue: removed the partial upload '{}'.", partial.value());
            }
            boost::asio::post(*strand, onDone);
        }
    );
}

std::unique_ptr<Operation> OperationQueue::takeOperation(Ids::OperationId const& id)
{
    for (auto* queue : {&operations_, &priorityOperations_})
    {
        const auto found = std::ranges::find_if(
            *queue,
            [&id](auto const& queued)
            {
                return queued.first == id;
            }
        );
        if (found == queue->end())
            continue;
        auto operation = std::move(found->second);
        queue->erase(found);
        return operation;
    }
    return nullptr;
}

void OperationQueue::completeCancelled(Ids::OperationId const& id, Operation& operation)
{
    std::ignore = operation.cancel(true);
    completeOperation(makeCompletedOperation(OperationQueue::CompletionReason::Canceled, id, operation));
}

void OperationQueue::completeCancelledByUser(
    Ids::OperationId const& id,
    Operation& operation,
    PartialFilesOnCancel onCancel
)
{
    if (onCancel == PartialFilesOnCancel::Kept)
        operation.keepPartialFiles();
    else
        operation.deletePartialFiles();
    // The cancel ends both.
    auto partialFiles = operation.keptPartialFiles();
    auto turns = partialFiles ? operation.turnsForLater() : WrittenFiles::Turns{};
    std::ignore = operation.cancel(true);
    auto completed = makeCompletedOperation(OperationQueue::CompletionReason::Canceled, id, operation);
    if (partialFiles)
    {
        completed.unfinished =
            rememberKept(id, operation, {.partialFiles = *std::move(partialFiles), .turns = std::move(turns)});
    }
    completeOperation(std::move(completed));
}

SharedData::UnfinishedState
OperationQueue::rememberKept(Ids::OperationId const& id, Operation const& operation, UnfinishedOperation kept)
{
    kept.continuation = continuationOf(operation);
    if (auto backup = bulkResumeStash_.extract(id); !backup.empty())
    {
        leaveOutFinished(operation, backup.mapped());
        kept.continuation = std::move(backup.mapped());
    }
    return unfinishedOperations_->store(id, std::move(kept), SharedData::UnfinishedState::Kept);
}

void OperationQueue::moveOperation(Ids::OperationId operationId, std::size_t newIndex)
{
    const WakeOnReturn wakeOnReturn{*this};
    onStrand(
        [operationId = std::move(operationId), newIndex](OperationQueue& self)
        {
            // Only a paused queue reorders, a running one would hand the moved operation slots it is not due. Decided
            // when asked, so a resume while the batch is out does not refuse a move made while paused.
            if (!self.paused_)
            {
                Log::warn(
                    "OperationQueue::moveOperation refused, the queue is not paused (op '{}')", operationId.value()
                );
                return self.reportReorder(operationId, newIndex, false);
            }
            self.afterBatch(
                [&self, operationId, newIndex]()
                {
                    self.reorder(operationId, newIndex);
                }
            );
        }
    );
}

void OperationQueue::reportReorder(Ids::OperationId const& operationId, std::size_t index, bool applied)
{
    RpcHelper::callRemoteSafely(
        *hub_,
        rpcName("onOperationsReordered"),
        SharedData::OperationsReordered{
            .operationId = operationId,
            .newIndex = static_cast<std::int32_t>(index),
            .applied = applied,
        }
    );
}

void OperationQueue::reorder(Ids::OperationId const& operationId, std::size_t newIndex)
{
    // Priority queue is intentionally not user-reorderable.
    for (auto const& [pid, _op] : priorityOperations_)
    {
        if (pid == operationId)
        {
            Log::warn("OperationQueue::moveOperation refused, '{}' is a priority op", operationId.value());
            return reportReorder(operationId, newIndex, false);
        }
    }

    auto& queue = operations_;
    std::size_t oldIndex = 0;
    bool found = false;
    for (std::size_t idx = 0; idx < queue.size(); ++idx)
    {
        if (queue[idx].first == operationId)
        {
            oldIndex = idx;
            found = true;
            break;
        }
    }
    if (!found)
    {
        // Op completed/canceled between click and strand tick: silent
        // resolution; the frontend already removed the card via
        // onOperationCompleted, so applied=false is purely informational.
        return reportReorder(operationId, newIndex, false);
    }

    if (queue.empty())
        return reportReorder(operationId, newIndex, false);
    if (newIndex >= queue.size())
        newIndex = queue.size() - 1;
    if (oldIndex == newIndex)
        return reportReorder(operationId, newIndex, false);

    reorderClaims(oldIndex, newIndex);
    auto entry = std::move(queue[oldIndex]);
    queue.erase(queue.begin() + static_cast<std::ptrdiff_t>(oldIndex));
    queue.insert(queue.begin() + static_cast<std::ptrdiff_t>(newIndex), std::move(entry));

    Log::info(
        "OperationQueue::moveOperation '{}' from {} to {} (queue size {})",
        operationId.value(),
        oldIndex,
        newIndex,
        queue.size()
    );

    reportReorder(operationId, newIndex, true);
}

void OperationQueue::reorderClaims(std::size_t oldIndex, std::size_t newIndex)
{
    const auto [first, last] = std::minmax(oldIndex, newIndex);
    const auto range = std::ranges::subrange(
        operations_.begin() + static_cast<std::ptrdiff_t>(first),
        operations_.begin() + static_cast<std::ptrdiff_t>(last) + 1
    );
    auto& moved = *operations_[oldIndex].second;
    for (auto& [id, passed] : range)
    {
        if (passed.get() == &moved)
            continue;
        if (newIndex < oldIndex)
            moved.goAheadOf(*passed);
        else
            passed->goAheadOf(moved);
    }
    for (auto const& [id, operation] : range)
        reportWaiting(id, *operation);
}

void OperationQueue::claimUses(Ids::OperationId const& id, Operation& operation)
{
    // From any thread.
    auto look = [weak = weak_from_this(), strand = strand_, id]()
    {
        boost::asio::post(
            *strand,
            [weak, id]()
            {
                const auto self = weak.lock();
                if (!self)
                    return;
                if (auto const* const queued = self->findOperation(id); queued)
                    self->reportWaiting(id, *queued);
                self->wake();
            }
        );
    };
    if (claimToInherit_ && claimToInherit_->first == id)
        operation.inheritClaim(std::exchange(claimToInherit_, std::nullopt)->second, look);
    else
        operation.claimUses(look);
    // The frontend has its card by then.
    if (operation.isHeldUp())
        look();
}

void OperationQueue::giveWake(Operation& operation)
{
    if (operation.hasWake())
        return;
    operation.setWake(wake_);
    operation.setWakeAt(
        [weak = weak_from_this()](std::chrono::steady_clock::time_point time)
        {
            if (const auto self = weak.lock(); self)
                self->wakeAt(time);
        }
    );
}

void OperationQueue::completeOperation(SharedData::OperationCompleted&& operationCompleted)
{
    within_strand_do(
        [weak = weak_from_this(), operationCompleted = std::move(operationCompleted)]() mutable
        {
            auto self = weak.lock();
            if (!self)
                return;

            if (self->changedDestinationsLeftToOwner_.erase(operationCompleted.operationId) > 0)
                leaveChangesToOwner(operationCompleted);
            const auto failureToast = self->failuresWithoutToast_.erase(operationCompleted.operationId) > 0
                ? Log::Toast::Skip
                : Log::Toast::Show;
            if (operationCompleted.error)
                Log::log(
                    Operation::failureLevelOf(*operationCompleted.error),
                    failureToast,
                    "Operation failed: {}",
                    operationCompleted.error->toString()
                );

            // Drop any resume backup tied to this operation, it has run to
            // completion (success, failure, or cancel) and no longer needs
            // a backup for reconnect adoption.
            self->bulkResumeStash_.erase(operationCompleted.operationId);
            self->progressObservers_.erase(operationCompleted.operationId);
            self->shownWaitingFor_.erase(operationCompleted.operationId);

            if (self->completionObserver_)
                self->completionObserver_(operationCompleted);
            RpcHelper::callRemoteSafely(*self->hub_, self->rpcName("onOperationCompleted"), operationCompleted);
            if (auto callback = self->completionCallbacks_.extract(operationCompleted.operationId); !callback.empty())
                callback.mapped()(operationCompleted);
        }
    );
}

void OperationQueue::setCompletionObserver(std::function<void(OperationCompleted const&)> observer)
{
    completionObserver_ = std::move(observer);
}

void OperationQueue::whenCompleted(
    Ids::OperationId const& operationId,
    std::function<void(OperationCompleted const&)> callback
)
{
    completionCallbacks_.insert_or_assign(operationId, std::move(callback));
}

void OperationQueue::whenProgressing(Ids::OperationId const& operationId, ProgressObserver observer)
{
    progressObservers_.insert_or_assign(operationId, std::move(observer));
}

void OperationQueue::discardResumeBackup(Ids::OperationId const& operationId)
{
    bulkResumeStash_.erase(operationId);
}

void OperationQueue::leaveChangedDestinationsToOwner(Ids::OperationId const& operationId)
{
    changedDestinationsLeftToOwner_.insert(operationId);
}

void OperationQueue::rememberFailureToast(Ids::OperationId const& operationId, Log::Toast failureToast)
{
    if (failureToast == Log::Toast::Skip)
        failuresWithoutToast_.insert(operationId);
}

std::optional<UnfinishedOperation> OperationQueue::whatIsLeftOf(Ids::OperationId const& id, Operation const& operation)
{
    UnfinishedOperation left{
        .partialFiles = operation.partialFilesAfterLoss(),
        .continuation = continuationOf(operation),
        .turns = operation.turnsForLater(),
        .claim = operation.claimForLater(),
    };
    if (auto backup = bulkResumeStash_.extract(id); !backup.empty())
    {
        leaveOutFinished(operation, backup.mapped());
        left.continuation = std::move(backup.mapped());
    }
    if (!left.continuation && left.partialFiles.empty() && !left.claim)
        return std::nullopt;
    return left;
}

void OperationQueue::rememberInterrupted()
{
    using SharedData::UnfinishedState;
    // A bulk out in the batch leaves out what it finished too.
    drainBatch();
    for (auto const* queue : {&priorityOperations_, &operations_})
    {
        for (auto const& [id, operation] : *queue)
        {
            if (auto left = whatIsLeftOf(id, *operation); left)
                unfinishedOperations_->store(id, *std::move(left), UnfinishedState::Interrupted);
        }
    }
    // Nobody heard of the end of the others.
    for (auto& [id, entry] : bulkResumeStash_)
        unfinishedOperations_->store(id, {.continuation = std::move(entry)}, UnfinishedState::Interrupted);
    bulkResumeStash_.clear();
    Log::info("OperationQueue::rememberInterrupted: {} operation(s) are unfinished", unfinishedOperations_->size());
}

std::expected<void, Operation::Error> OperationQueue::resumeInterrupted(
    std::shared_ptr<RemoteIo::IRemoteFileSystem> const& fileSystem,
    Ids::OperationId const& id
)
{
    auto interrupted = unfinishedOperations_->beginResume(id, SharedData::UnfinishedState::Interrupted);
    if (!interrupted)
        return std::unexpected(cannotContinue());
    return queueAgain(fileSystem, id, *std::move(interrupted));
}

Operation* OperationQueue::findOperation(Ids::OperationId const& operationId)
{
    for (auto* queue : {&priorityOperations_, &operations_})
    {
        const auto found =
            std::ranges::find(*queue, operationId, &std::pair<Ids::OperationId, std::unique_ptr<Operation>>::first);
        if (found != queue->end())
            return found->second.get();
    }
    return nullptr;
}

void OperationQueue::leaveOutFinished(Operation const& operation, BulkResumeEntry& entry)
{
    const auto trim = [&entry](auto const& bulk, auto& request)
    {
        auto remaining = bulk.resumeRequest(request);
        if (remaining)
        {
            request = *std::move(remaining);
            entry.finished = bulk.finishedProgress();
        }
        else
        {
            entry.finished = bulk.earlierProgress();
        }
    };
    std::visit(
        Utility::overloaded{
            [&](SharedData::BulkDownloadRequest& download)
            {
                if (operation.type() == SharedData::OperationType::BulkDownload)
                    trim(static_cast<BulkDownloadOperation const&>(operation), download);
            },
            [&](SharedData::BulkUploadRequest& upload)
            {
                if (operation.type() == SharedData::OperationType::BulkUpload)
                    trim(static_cast<BulkUploadOperation const&>(operation), upload);
            },
            [](SharedData::BulkDeleteRequest&)
            {
                // A delete of an item that is gone already counts as done, the whole request can run again.
            },
        },
        entry.request
    );
}

std::expected<void, Operation::Error> OperationQueue::adoptBulkResume(
    std::shared_ptr<RemoteIo::IRemoteFileSystem> const& fileSystem,
    Ids::OperationId const& operationId,
    BulkResumeEntry entry
)
{
    const WakeOnReturn wakeOnReturn{*this};
    const auto [entryCount, directoriesWithContent] = std::visit(
        Utility::overloaded{
            [](SharedData::BulkDeleteRequest const& request)
            {
                return std::pair{request.entries.size(), std::size_t{0}};
            },
            [](auto const& request)
            {
                const auto directories = std::ranges::count_if(
                    request.entries,
                    [](auto const& transferEntry)
                    {
                        return transferEntry.isDirectory && !transferEntry.withoutContent;
                    }
                );
                return std::pair{request.entries.size(), static_cast<std::size_t>(directories)};
            },
        },
        entry.request
    );
    // A backup holds the files of one card or a single directory, more would complete the card more than once.
    if (directoriesWithContent > 1 || (directoriesWithContent == 1 && entryCount > 1))
    {
        Log::error(
            "OperationQueue::adoptBulkResume: refusing the backup of '{}', it holds {} directories among {} entries",
            operationId.value(),
            directoriesWithContent,
            entryCount
        );
        return std::unexpected(cannotContinue());
    }
    Log::info(
        "OperationQueue::adoptBulkResume: re-issuing bulk operation '{}' ({} entries)", operationId.value(), entryCount
    );

    const auto operationIdFor = [&operationId](std::size_t)
    {
        return operationId;
    };
    std::optional<Operation::Error> refusal{};
    const auto noteRefusal = [&refusal](Operation::Error const& error)
    {
        if (!refusal)
            refusal = error;
    };
    std::visit(
        Utility::overloaded{
            [&](SharedData::BulkDownloadRequest& request)
            {
                addBulkDownloadOperation(fileSystem, std::move(request), operationIdFor, operationId, noteRefusal);
            },
            [&](SharedData::BulkUploadRequest& request)
            {
                addBulkUploadOperation(
                    fileSystem,
                    std::move(request),
                    operationIdFor,
                    operationId,
                    /*sourceMayVanish=*/false,
                    /*onSent=*/{},
                    Log::Toast::Show,
                    noteRefusal
                );
            },
            [&](SharedData::BulkDeleteRequest const& request)
            {
                auto guard = remoteDeleteGuard(fileSystem);
                addBulkDeleteOperation(guard, fileSystem, request, operationId, noteRefusal);
            },
        },
        entry.request
    );

    auto* const adopted = findOperation(operationId);
    if (!adopted)
        return std::unexpected(refusal.value_or(cannotContinue()));
    if ((adopted->type() == SharedData::OperationType::BulkDownload ||
            adopted->type() == SharedData::OperationType::BulkUpload))
        static_cast<BulkTransferOperation&>(*adopted).countEarlierProgress(entry.finished);
    return {};
}

void OperationQueue::deepPause(bool pause)
{
    const WakeOnReturn wakeOnReturn{*this};
    // Every operation, not just the slot window: a reorder can push an operation with
    // running transfers out of the window, and it must still stop and start with the queue.
    for (auto& [id, operation] : operations_)
        operation->pause(pause);
}

bool OperationQueue::workQueue(QueuedOperations& queue)
{
    // Assumed in (asio) strand.

    // Distribute the transfer-slot budget over the head of the queue; barrier ops stop the run.
    const auto eligible = collectEligibleOperations(queue, parallelism_);
    if (eligible.empty())
        return false;

    // The operations that use a strand share one batch on the processing thread of the first one's. Those that do not
    // run on the strand afterwards: their work() blocks on that very thread and would deadlock inside it.
    RemoteIo::ProcessingStrand* strand = nullptr;
    std::size_t strandIndex = 0;
    for (const auto& item : eligible)
    {
        auto* operation = queue[item.index].second.get();
        operation->setParallelBudget(item.slots);
        giveWake(*operation);
        if (operation->usesStrand() && !strand)
        {
            strand = operation->strand();
            strandIndex = item.index;
        }
    }

    // The eligible operations are the head of the queue, so their count says which.
    if (strand)
    {
        startBatch(queue, eligible.size(), *strand, strandIndex);
        return false;
    }

    std::vector<HeldProgress::Delivery> heldProgress;
    const auto results = [&]()
    {
        const HeldProgress holding{this, heldProgress};
        return workHead(queue, eligible.size(), std::nullopt);
    }();
    return applyResults(queue, results, heldProgress);
}

auto OperationQueue::workHead(QueuedOperations& operations, std::size_t count, std::optional<bool> onlyUsesStrand)
    -> std::vector<WorkResult>
{
    std::vector<WorkResult> results;
    results.reserve(count);
    RemoteIo::ProcessingStrand const* waitedFor = nullptr;
    for (std::size_t index = 0; index < count; ++index)
    {
        auto& operation = *operations[index].second;
        if (onlyUsesStrand.has_value() && operation.usesStrand() != *onlyUsesStrand)
            continue;
        if (auto* const strand = operation.strand(); !operation.usesStrand() && strand && strand != waitedFor)
        {
            strand->waitForPushedTasks();
            waitedFor = strand;
        }
        if (operation.isHeldUp())
        {
            results.push_back({index, Operation::WorkStatus::Waiting});
            continue;
        }
        operation.begin();
        results.push_back({index, operation.usesStrand() ? operation.workInStrand() : operation.work()});
        // One completion per cycle: the others see the queue without the ended one on the next.
        if (endsOperation(results.back().result))
            break;
    }
    return results;
}

void OperationQueue::startBatch(
    QueuedOperations& queue,
    std::size_t count,
    RemoteIo::ProcessingStrand& strand,
    std::size_t strandIndex
)
{
    auto batch = std::make_shared<Batch>();
    batch->queue = weak_from_this();
    batch->identity = this;
    batch->queueStrand = strand_;
    batch->priority = &queue == &priorityOperations_;
    batch->strandIndex = strandIndex;
    const auto end = queue.begin() + static_cast<std::ptrdiff_t>(count);
    std::move(queue.begin(), end, std::back_inserter(batch->operations));
    queue.erase(queue.begin(), end);
    batch_ = batch;

    // A refused or dropped task returns the batch unrun.
    strand.pushTask(
        [dispatched = std::make_shared<Batch::Dispatched>(batch)]()
        {
            dispatched->batch->run();
            Batch::returnToStrand(dispatched->batch);
        }
    );
}

bool OperationQueue::finishBatch(std::shared_ptr<Batch> const& batch)
{
    if (batch_ != batch)
        return false;
    const auto count = batch->operations.size();
    auto& queue = putBatchBack(*batch);

    std::vector<WorkResult> results;
    if (!batch->ran)
    {
        // The processing thread no longer runs tasks, the operations that need it fail one per cycle.
        results.push_back(
            {batch->strandIndex,
                std::unexpected(
                    Operation::Error{
                        .type = Operation::ErrorType::ChannelClosed,
                        .extraInfo = "The processing thread no longer runs tasks",
                    }
                )}
        );
    }
    else
    {
        results = std::move(batch->results);
        if (std::ranges::none_of(
                results,
                [](auto const& item)
                {
                    return endsOperation(item.result);
                }
            ))
        {
            const HeldProgress holding{this, batch->heldProgress};
            auto local = workHead(queue, count, false);
            results.insert(results.end(), std::make_move_iterator(local.begin()), std::make_move_iterator(local.end()));
        }
    }

    const bool asked = std::exchange(workAskedDuringBatch_, false);
    const bool moreWork = applyResults(queue, results, batch->heldProgress) || asked;
    // The batch's operations went back in front of those queued first meanwhile.
    if (std::exchange(queuedFirstDuringBatch_, false))
        moveFirstQueuedAhead(queue);
    for (auto& request : std::exchange(afterBatch_, {}))
        request();
    if (moreWork)
        wake();
    return moreWork;
}

bool OperationQueue::applyResults(
    QueuedOperations& queue,
    std::vector<WorkResult> const& results,
    std::vector<std::function<void()>>& heldProgress
)
{
    const auto deliverHeldProgress = [&heldProgress]()
    {
        for (auto const& delivery : std::exchange(heldProgress, {}))
            delivery();
    };

    // Out of the queue before its owner hears of its progress or end, who may cancel or queue operations then.
    const auto takeFinished = [&queue](std::size_t index)
    {
        auto finished = std::move(queue[index]);
        queue.erase(queue.begin() + static_cast<std::ptrdiff_t>(index));
        return finished;
    };

    bool moreWork = false;
    for (auto const& item : results)
    {
        if (!item.result.has_value())
        {
            const auto [id, operation] = takeFinished(item.index);
            deliverHeldProgress();
            failSyncScan(
                id,
                Utility::localizedMessage(
                    operation->type() == SharedData::OperationType::LocalScan ? "backend.sync.localScanFailed"
                                                                              : "backend.sync.remoteScanFailed",
                    item.result.error().toString()
                )
            );
            completeOperation(
                makeCompletedOperation(OperationQueue::CompletionReason::Failed, id, *operation, item.result.error())
            );
            return true;
        }

        const auto workStatus = item.result.value();
        if (workStatus != Operation::WorkStatus::Complete)
            reportWaiting(queue[item.index].first, *queue[item.index].second);
        if (workStatus == Operation::WorkStatus::Complete)
        {
            const auto [id, operation] = takeFinished(item.index);
            deliverHeldProgress();
            deliverSyncScan(id, *operation);
            // An upload whose source may vanish and was gone ends cancelled, nothing went.
            const auto reason = operation->state() == SharedData::OperationState::Canceled
                ? OperationQueue::CompletionReason::Canceled
                : OperationQueue::CompletionReason::Completed;
            auto completed = makeCompletedOperation(reason, id, *operation);
            if (reason == OperationQueue::CompletionReason::Completed && completed.failedEntries.empty() &&
                !operation->leftSomethingOut())
                operation->completeClaim();
            completeOperation(std::move(completed));
            return true;
        }
        else if (workStatus == Operation::WorkStatus::MoreWork)
        {
            moreWork = true;
            continue;
        }
    }
    deliverHeldProgress();
    return moreWork;
}

bool OperationQueue::allWaitForOthers(QueuedOperations const& queue)
{
    return std::ranges::all_of(
        queue,
        [](auto const& queued)
        {
            return queued.second->waitsForOthers();
        }
    );
}

void OperationQueue::reportWaiting(Ids::OperationId const& id, Operation const& operation)
{
    const auto known = shownWaitingFor_.find(id);
    SharedData::OperationWaits report{.operationId = id, .waits = operation.waitsForOthers()};
    if (report.waits)
    {
        const auto awaited = operation.awaited();
        if (known != shownWaitingFor_.end() && known->second == awaited)
            return;
        report.source = awaited.path;
        report.state = awaited.state;
        shownWaitingFor_.insert_or_assign(id, awaited);
    }
    else
    {
        if (known == shownWaitingFor_.end())
            return;
        shownWaitingFor_.erase(known);
    }
    RpcHelper::callRemoteSafely(*hub_, rpcName("onOperationWaits"), report);
}

void OperationQueue::afterBatch(std::function<void()> request)
{
    if (!batch_)
        return request();
    afterBatch_.push_back(std::move(request));
}

void OperationQueue::onOperation(Ids::OperationId const& id, std::function<void()> request)
{
    if (std::ranges::contains(batchOperationIds(), id))
        return afterBatch_.push_back(std::move(request));
    request();
}

std::vector<Ids::OperationId> OperationQueue::batchOperationIds() const
{
    std::vector<Ids::OperationId> ids;
    if (!batch_)
        return ids;
    // The processing thread works the operations, it never changes the deque or their ids.
    std::ranges::transform(batch_->operations, std::back_inserter(ids), &QueuedOperations::value_type::first);
    return ids;
}

bool OperationQueue::drainBatch()
{
    if (!batch_)
        return false;
    const auto batch = batch_;
    batch->waitUntilReturned();
    return finishBatch(batch);
}

void OperationQueue::takeBackBatch()
{
    if (!batch_)
        return;
    const auto batch = batch_;
    batch->waitUntilReturned();
    if (batch_ != batch)
        return;
    putBatchBack(*batch);
    for (auto& request : std::exchange(afterBatch_, {}))
        request();
}

OperationQueue::QueuedOperations& OperationQueue::putBatchBack(Batch& batch)
{
    batch_.reset();
    // In front of what was queued meanwhile, in the order they left.
    auto& queue = batch.priority ? priorityOperations_ : operations_;
    queue.insert(
        queue.begin(),
        std::make_move_iterator(batch.operations.begin()),
        std::make_move_iterator(batch.operations.end())
    );
    batch.operations.clear();
    return queue;
}

void OperationQueue::cancelSiblingScan(Ids::OperationId const& id)
{
    // Assumed in strand. The sync waits for both scans, so the other one is of no use once one failed.
    syncScanCallbacks_.erase(id.value());
    // Posted: the failed scan is still being taken out of the queue the sibling lies in.
    boost::asio::post(
        *strand_,
        [weak = weak_from_this(), id]()
        {
            const auto locked = weak.lock();
            if (!locked)
                return;
            locked->onOperation(
                id,
                [&self = *locked, id]()
                {
                    const auto matches = [&id](auto& operation)
                    {
                        if (operation.first != id)
                            return false;
                        std::ignore = operation.second->cancel(true);
                        return true;
                    };
                    const WakeOnReturn wakeOnReturn{self};
                    if (std::erase_if(self.priorityOperations_, matches) + std::erase_if(self.operations_, matches) > 0)
                    {
                        self.completeOperation(
                            SharedData::OperationCompleted{
                                .reason = SharedData::OperationCompletionReason::Canceled,
                                .operationId = id,
                                .completionTime = std::chrono::system_clock::now(),
                            }
                        );
                    }
                }
            );
        }
    );
}

void OperationQueue::failSyncScan(Ids::OperationId const& id, std::string const& reason)
{
    auto callback = syncScanCallbacks_.extract(id.value());
    if (!callback.empty())
        callback.mapped()(std::unexpected(reason));
}

void OperationQueue::deliverSyncScan(Ids::OperationId const& id, Operation& operation)
{
    const auto type = operation.type();
    if (type != SharedData::OperationType::Scan && type != SharedData::OperationType::LocalScan)
        return;

    // Scans of transfers and deletes run inside their consumer, a standalone scan belongs to a sync.
    auto callback = syncScanCallbacks_.extract(id.value());
    if (callback.empty())
    {
        Log::error("OperationQueue: Scan '{}' completed without a sync session waiting for it.", id.value());
        return;
    }
    auto tree = type == SharedData::OperationType::Scan
        ? static_cast<ScanOperation&>(operation).ejectScanTree()
        : static_cast<LocalScanOperation&>(operation).ejectScanTree();
    callback.mapped()(std::move(tree));
}

bool OperationQueue::work()
{
    // Assumed in strand

    // One batch at a time, it wakes the queue once it returned.
    if (batch_)
    {
        workAskedDuringBatch_ = true;
        return false;
    }

    // Priority queue always runs, regardless of paused state.
    // Regular queue is effectively paused while priority items are being processed. It goes on while those wait, maybe
    // for one of its own operations.
    if (!allWaitForOthers(priorityOperations_))
        return workQueue(priorityOperations_);

    if (paused_)
        return false;

    return workQueue(operations_);
}

void OperationQueue::setWake(std::function<void()> wake)
{
    wake_ = std::move(wake);
}

void OperationQueue::wake() const
{
    if (wake_)
        wake_();
}

void OperationQueue::wakeAt(std::chrono::steady_clock::time_point time)
{
    boost::asio::post(
        *strand_,
        [weak = weak_from_this(), time]()
        {
            const auto self = weak.lock();
            if (!self || (self->turnTimerExpiry_ && *self->turnTimerExpiry_ <= time))
                return;
            self->turnTimerExpiry_ = time;
            // Setting the time ends the wait for a later one.
            self->turnTimer_.expires_at(time);
            self->turnTimer_.async_wait(
                [weak](boost::system::error_code const& error)
                {
                    const auto self = weak.lock();
                    if (!self || error)
                        return;
                    self->turnTimerExpiry_.reset();
                    self->wake();
                }
            );
        }
    );
}

bool OperationQueue::paused() const
{
    return paused_;
}

bool OperationQueue::unsafeFast() const
{
    return unsafeFast_->load();
}

namespace
{
    /**
     * @brief Whether @p rate in KiB/s is no limit or a limit the queue takes.
     */
    bool isTransferRate(int rate)
    {
        return rate == 0 ||
            (rate >= SharedData::minimumTransferRateLimit && rate <= SharedData::maximumTransferRateLimit);
    }

    /**
     * @brief What the limiter gets for @p limits: bytes per second, nothing held back while they are off.
     */
    RemoteIo::TransferRateLimits limiterLimitsOf(SharedData::TransferRateLimits const& limits)
    {
        constexpr std::uint64_t bytesPerKibibyte = 1024u;
        if (!limits.enabled)
            return {};
        return RemoteIo::TransferRateLimits{
            .downloadBytesPerSecond = static_cast<std::uint64_t>(limits.downloadKibibytesPerSecond) * bytesPerKibibyte,
            .uploadBytesPerSecond = static_cast<std::uint64_t>(limits.uploadKibibytesPerSecond) * bytesPerKibibyte,
        };
    }
}

void OperationQueue::rateLimiter(std::shared_ptr<RemoteIo::TransferRateLimiter> limiter)
{
    rateLimiter_ = std::move(limiter);
}

void OperationQueue::writtenFiles(std::shared_ptr<WrittenFiles> files, std::string server)
{
    fileLine_ = {.files = std::move(files), .server = std::move(server)};
}

SharedData::TransferRateLimits const& OperationQueue::transferRateLimits() const
{
    return transferRateLimits_;
}

std::expected<void, std::string> OperationQueue::transferRateLimits(SharedData::TransferRateLimits const& limits)
{
    if (!isTransferRate(limits.downloadKibibytesPerSecond) || !isTransferRate(limits.uploadKibibytesPerSecond))
    {
        return std::unexpected(fmt::format(
            "A transfer rate limit is 0 or {} to {} KiB/s",
            SharedData::minimumTransferRateLimit,
            SharedData::maximumTransferRateLimit
        ));
    }
    transferRateLimits_ = limits;
    rateLimiter_->set(limiterLimitsOf(limits), std::chrono::steady_clock::now());
    // An operation that waits for its turn asks again.
    wake();
    Log::info(
        "OperationQueue: transfer rate limit {} for '{}', download {} KiB/s, upload {} KiB/s.",
        limits.enabled ? "on" : "off",
        sessionId_.value(),
        limits.downloadKibibytesPerSecond,
        limits.uploadKibibytesPerSecond
    );
    return {};
}

void OperationQueue::unsafeFast(bool enabled)
{
    if (unsafeFast_->exchange(enabled) != enabled)
        Log::info("OperationQueue: unsafe fast mode {} for '{}'.", enabled ? "on" : "off", sessionId_.value());
}

UnsafeFastMode OperationQueue::unsafeFastModeFor(UploadOperation::OnSent const& onSent) const
{
    if (onSent)
        return {};
    return [enabled = unsafeFast_]()
    {
        return enabled->load();
    };
}

bool OperationQueue::hasPriorityWork() const
{
    return !priorityOperations_.empty() || (batch_ && batch_->priority);
}

void OperationQueue::paused(bool pause)
{
    const WakeOnReturn wakeOnReturn{*this};
    onStrand(
        [pause](OperationQueue& self)
        {
            self.paused_ = pause;
            // The operations of a batch out pause once they are back.
            self.afterBatch(
                [&self]()
                {
                    self.deepPause(self.paused_);
                }
            );
        }
    );
}

auto OperationQueue::queueFor(SharedData::OperationMode mode)
    -> std::deque<std::pair<Ids::OperationId, std::unique_ptr<Operation>>>&
{
    return mode == SharedData::OperationMode::PriorityQueued ? priorityOperations_ : operations_;
}

void OperationQueue::enqueue(
    SharedData::OperationMode mode,
    Ids::OperationId operationId,
    std::unique_ptr<Operation> operation
)
{
    operation->fileLine(fileLine_);
    claimUses(operationId, *operation);
    auto& queue = queueFor(mode);
    if (mode != SharedData::OperationMode::PriorityQueued || !operation->queuesFirst())
    {
        queue.emplace_back(std::move(operationId), std::move(operation));
        return;
    }
    const auto behind = std::ranges::find_if_not(
        queue,
        [](auto const& queued)
        {
            return queued.second->queuesFirst();
        }
    );
    queue.emplace(behind, std::move(operationId), std::move(operation));
    if (batch_ && (&queue == &priorityOperations_) == batch_->priority)
        queuedFirstDuringBatch_ = true;
}

void OperationQueue::moveFirstQueuedAhead(QueuedOperations& queue)
{
    std::ranges::stable_partition(
        queue,
        [](auto const& queued)
        {
            return queued.second->queuesFirst();
        }
    );
}

template <typename RequestT, typename QueueDirectoryT, typename QueueFilesT>
std::size_t OperationQueue::splitBulkRequest(
    RequestT request,
    Ids::OperationId const& bulkCardId,
    QueueDirectoryT&& queueDirectory,
    QueueFilesT&& queueFiles
)
{
    // A directory resumes as a unit of its own under its own id, so the card's backup holds the rest.
    RequestT unit{
        .allowOverwrite = request.allowOverwrite,
        .insertRefresh = request.insertRefresh,
        .mode = request.mode,
        .localRoot = std::move(request.localRoot),
        .remoteRoot = std::move(request.remoteRoot),
    };
    std::size_t queued = 0;
    for (std::size_t index = 0; index < request.entries.size(); ++index)
    {
        auto& entry = request.entries[index];
        if (entry.isDirectory && !entry.withoutContent)
        {
            if (queueDirectory(index, entry, unit))
                ++queued;
            continue;
        }
        unit.entries.push_back(std::move(entry));
    }
    // Without any entry the card is still queued, so a resumed card that had nothing left completes.
    if (unit.entries.empty() && !request.entries.empty())
        return queued;

    queueFiles(unit);
    queued += unit.entries.size();
    bulkResumeStash_.insert_or_assign(bulkCardId, BulkResumeEntry{.request = std::move(unit)});
    return queued;
}

std::expected<void, Operation::Error> OperationQueue::addDownloadOperation(
    std::shared_ptr<RemoteIo::IRemoteFileSystem> const& fileSystem,
    Ids::OperationId operationId,
    Paths::LocalPath const& localPath,
    Paths::RemotePath const& remotePath,
    bool allowOverwrite,
    bool isBigFile,
    bool insertRefresh,
    bool createMissingDirectories,
    SharedData::OperationMode mode
)
{
    const WakeOnReturn wakeOnReturn{*this};
    // Assumed in strand

    auto fut = fileSystem->later(RemoteIo::Lstat{.path = remotePath});
    if (fut.wait_for(sftpOpts_.operationTimeout.value_or(defaultFutureTimeout)) != std::future_status::ready)
    {
        Log::error("Failed to stat remote file: timeout");
        return std::unexpected(Operation::Error{.type = Operation::ErrorType::FutureTimeout});
    }

    const auto result = fut.get();
    if (!result.has_value())
    {
        Log::error("Failed to stat remote file: {}", result.error().message);
        return std::unexpected(
            Operation::Error{.type = Operation::ErrorType::SftpError, .remoteError = result.error()}
        );
    }

    auto transferOptions = sftpOpts_.downloadOptions.value_or(Persistence::DownloadOptions{});
    if (allowOverwrite)
        transferOptions.mayOverwrite = allowOverwrite;

    const auto resolvedTimeout = sftpOpts_.operationTimeout.value_or(defaultFutureTimeout);

    if (result->isRegularFile() || result->isSymlink())
    {
        auto opts = resolveDownloadOptions(transferOptions, resolvedTimeout);
        opts.remotePath = remotePath;
        opts.localPath = localPath;
        // The caller's size can be missing, the slow path reports no speed.
        opts.bigFileOptimized = isBigFile || takesAsynchronousPath(fileSystem->capabilities(), result->size);
        opts.entry = result.value();
        opts.createMissingDirectories = createMissingDirectories;
        opts.unsafeFastMode = unsafeFastModeFor();
        opts.progressCallback = [weak = weak_from_this(), operationId, name = rpcName("onDownloadProgress")](
                                    auto min, auto max, auto current, auto bytesPerSecond
                                )
        {
            auto self = weak.lock();
            if (!self)
                return;
            // Invoked from the processing strand via workInStrand, marshal back.
            deliverProgress(
                *self,
                [weak, name, operationId, min, max, current, bytesPerSecond]()
                {
                    auto self = weak.lock();
                    if (!self)
                        return;
                    const SharedData::TransferProgress progress{
                        .operationId = operationId,
                        .min = min,
                        .max = max,
                        .current = current,
                        .bytesPerSecond = bytesPerSecond,
                    };
                    RpcHelper::callRemoteSafely(*self->hub_, name, progress);
                    tellObserver(self->progressObservers_, progress);
                }
            );
        };

        enqueue(mode, operationId, std::make_unique<DownloadOperation>(fileSystem, std::move(opts)));

        Log::info("Calling OperationQueue::{}::onOperationAdded", sessionId_.value());
        RpcHelper::callRemoteSafely(
            *hub_,
            rpcName("onOperationAdded"),
            SharedData::OperationAdded{
                .operationId = operationId,
                .type = SharedData::OperationType::Download,
                .mode = mode,
                .insertRefresh = insertRefresh,
                .totalBytes = result->size,
                .localPath = localPath,
                .remotePath = remotePath,
                .allowOverwrite = allowOverwrite,
                .canKeepPartialFiles = true,
            }
        );

        return {};
    }
    else if (result->isDirectory())
    {
        auto individualOptions = resolveDownloadOptions(transferOptions, resolvedTimeout);
        individualOptions.unsafeFastMode = unsafeFastModeFor();
        auto bulk = std::make_unique<BulkDownloadOperation>(
            fileSystem,
            BulkDownloadOperation::BulkDownloadOperationOptions{
                .overallProgressCallback = makeBulkProgressCallback("onBulkDownloadProgress", operationId),
                .remotePath = remotePath,
                .localPath = localPath,
                .individualOptions = std::move(individualOptions),
                .failFast = transferOptions.failFast.value_or(false),
                .concurrency = bulkConcurrency_,
            }
        );

        // The scan is part of the bulk, so cancelling or moving the card acts on both.
        bulk->scanFirst(
            std::make_unique<ScanOperation>(
                fileSystem,
                ScanOperation::ScanOperationOptions{
                    .progressCallback = makeScanProgressCallback("onScanProgress", operationId),
                    .remotePath = remotePath,
                    .futureTimeout = resolvedTimeout,
                }
            )
        );

        enqueue(mode, operationId, std::move(bulk));

        RpcHelper::callRemoteSafely(
            *hub_,
            rpcName("onOperationAdded"),
            SharedData::OperationAdded{
                .operationId = operationId,
                .type = SharedData::OperationType::BulkDownload,
                .mode = mode,
                .insertRefresh = insertRefresh,
                .localPath = localPath,
                .remotePath = remotePath,
                .scanPhase = true,
                .canKeepPartialFiles = true,
            }
        );

        bulkResumeStash_.insert_or_assign(
            operationId,
            BulkResumeEntry{
                .request = directoryResumeRequest<SharedData::BulkDownloadRequest>(
                    remotePath, localPath, allowOverwrite, insertRefresh, mode
                )
            }
        );

        return {};
    }
    else
    {
        Log::error("Remote path is neither a file nor a directory: {}.", static_cast<std::uint8_t>(result->type));
        return std::unexpected(Operation::Error{.type = Operation::ErrorType::OperationNotPossibleOnFileType});
    }
}

std::expected<void, Operation::Error> OperationQueue::addArchiveDownloadOperation(
    std::shared_ptr<RemoteIo::IRemoteFileSystem> const& fileSystem,
    Ids::OperationId operationId,
    std::vector<SharedData::ArchiveDownloadRoot> roots,
    Paths::LocalPath const& localArchivePath,
    TarArchive::Compression compression,
    TarArchive::CompressionOptions const& compressionOptions,
    bool mayOverwrite,
    SharedData::OperationMode mode
)
{
    const WakeOnReturn wakeOnReturn{*this};
    // Assumed in strand.

    if (roots.empty())
    {
        Log::error("addArchiveDownloadOperation: no roots provided.");
        return std::unexpected(
            Operation::Error{
                .type = Operation::ErrorType::InvalidPath,
                .extraInfo = "archive has no entries",
            }
        );
    }

    std::uint64_t totalPayloadBytes = 0u;
    for (auto const& root : roots)
    {
        // Every root is packed under its own name, the remote root directory has none.
        if (!root.path.filename())
        {
            return std::unexpected(
                Operation::Error{
                    .type = Operation::ErrorType::InvalidPath,
                    .extraInfo = fmt::format("'{}' cannot be archived under its own name", root.path.value()),
                }
            );
        }
        if (root.entry.type == SharedData::FileType::Regular)
            totalPayloadBytes += root.entry.size;
    }
    const auto rootCount = roots.size();

    // Collect each directory root's full remote path so we can enqueue a
    // preceding ScanOperation per root. The archive operation consumes those
    // scans' results via setScanResultForRoot and never recurses itself, so
    // scan work is always visible as a separate queue card.
    std::vector<Paths::RemotePath> directoryRootPaths;
    for (auto const& root : roots)
    {
        if (root.entry.type == SharedData::FileType::Directory)
            directoryRootPaths.push_back(root.path);
    }

    ArchiveDownloadOperation::Options opts{};
    opts.roots = std::move(roots);
    opts.localArchivePath = localArchivePath;
    opts.tempFileSuffix = Persistence::effectiveTempFileSuffix(
        sftpOpts_.downloadOptions.value_or(Persistence::DownloadOptions{}).tempFileSuffix
    );
    opts.compression = compression;
    opts.compressionOptions = compressionOptions;
    opts.mayOverwrite = mayOverwrite;
    opts.markAsDownloaded = sftpOpts_.downloadOptions.value_or(Persistence::DownloadOptions{}).markAsDownloaded.value_or(
        Persistence::defaultMarkAsDownloaded
    );
    opts.createMissingDirectories = true;
    opts.futureTimeout = sftpOpts_.operationTimeout.value_or(defaultFutureTimeout);
    opts.progressCallback = [weak = weak_from_this(), operationId, name = rpcName("onArchiveDownloadProgress")](
                                auto min, auto max, auto current, auto bytesPerSecond
                            )
    {
        auto self = weak.lock();
        if (!self)
            return;
        deliverProgress(
            *self,
            [weak, name, operationId, min, max, current, bytesPerSecond]()
            {
                auto self = weak.lock();
                if (!self)
                    return;
                const SharedData::TransferProgress progress{
                    .operationId = operationId,
                    .min = min,
                    .max = max,
                    .current = current,
                    .bytesPerSecond = bytesPerSecond,
                };
                RpcHelper::callRemoteSafely(*self->hub_, name, progress);
                tellObserver(self->progressObservers_, progress);
            }
        );
    };

    // Directory roots are scanned by the archive operation itself before it packs.
    auto archive = std::make_unique<ArchiveDownloadOperation>(fileSystem, std::move(opts));
    for (auto const& rootPath : directoryRootPaths)
    {
        archive->addScanRoot(
            std::make_unique<ScanOperation>(
                fileSystem,
                ScanOperation::ScanOperationOptions{
                    .progressCallback = makeScanProgressCallback("onScanProgress", operationId),
                    .remotePath = rootPath,
                    .futureTimeout = sftpOpts_.operationTimeout.value_or(defaultFutureTimeout),
                }
            )
        );
    }
    const auto scanPhase = archive->scanning();
    enqueue(mode, operationId, std::move(archive));

    Log::info(
        "OperationQueue::{}::onOperationAdded (ArchiveDownload, {} entries, {} bytes, {} pre-scans)",
        sessionId_.value(),
        rootCount,
        totalPayloadBytes,
        directoryRootPaths.size()
    );
    RpcHelper::callRemoteSafely(
        *hub_,
        rpcName("onOperationAdded"),
        SharedData::OperationAdded{
            .operationId = operationId,
            .type = SharedData::OperationType::ArchiveDownload,
            .mode = mode,
            .insertRefresh = true,
            .totalBytes = totalPayloadBytes,
            .localPath = localArchivePath,
            .scanPhase = scanPhase,
        }
    );

    return {};
}

std::expected<void, Operation::Error> OperationQueue::addArchiveUploadOperation(
    std::shared_ptr<RemoteIo::IRemoteFileSystem> const& fileSystem,
    Ids::OperationId operationId,
    std::vector<Paths::LocalPath> localPaths,
    Paths::RemotePath const& remoteArchivePath,
    TarArchive::Compression compression,
    TarArchive::CompressionOptions const& compressionOptions,
    bool mayOverwrite,
    SharedData::OperationMode mode
)
{
    const WakeOnReturn wakeOnReturn{*this};
    // Assumed in strand.
    if (localPaths.empty())
    {
        Log::error("addArchiveUploadOperation: no local paths provided.");
        return std::unexpected(
            Operation::Error{
                .type = Operation::ErrorType::InvalidPath,
                .extraInfo = "archive has no entries",
            }
        );
    }

    // Rough totalBytes estimate for the OperationAdded event; actual progress
    // comes from the per-chunk callback. The resolved-entries lstat happens
    // inside the operation itself.
    std::uint64_t estimatedTotalBytes = 0u;
    for (auto const& localPath : localPaths)
    {
        std::error_code sizeErr{};
        const auto size = std::filesystem::file_size(localPath.native(), sizeErr);
        if (!sizeErr)
            estimatedTotalBytes += size;
    }

    // Local directory roots get a visible LocalScanOperation each; the
    // archive op itself never recurses and instead consumes each scan's
    // output via setScanResultForRoot, keyed by the root's local path.
    std::vector<Paths::LocalPath> directoryRootPaths;
    for (auto const& localPath : localPaths)
    {
        std::error_code isDirErr{};
        if (std::filesystem::is_directory(localPath.native(), isDirErr))
            directoryRootPaths.push_back(localPath);
    }
    const auto rootCount = localPaths.size();

    ArchiveUploadOperation::Options opts{};
    opts.localPaths = std::move(localPaths);
    opts.remoteArchivePath = remoteArchivePath;
    opts.tempFileSuffix = Persistence::effectiveTempFileSuffix(
        sftpOpts_.uploadOptions.value_or(Persistence::UploadOptions{}).tempFileSuffix
    );
    opts.compression = compression;
    opts.compressionOptions = compressionOptions;
    opts.mayOverwrite = mayOverwrite;
    opts.futureTimeout = sftpOpts_.operationTimeout.value_or(defaultFutureTimeout);
    opts.progressCallback = [weak = weak_from_this(), operationId, name = rpcName("onArchiveUploadProgress")](
                                auto min, auto max, auto current, auto bytesPerSecond
                            )
    {
        auto self = weak.lock();
        if (!self)
            return;
        deliverProgress(
            *self,
            [weak, name, operationId, min, max, current, bytesPerSecond]()
            {
                auto self = weak.lock();
                if (!self)
                    return;
                const SharedData::TransferProgress progress{
                    .operationId = operationId,
                    .min = min,
                    .max = max,
                    .current = current,
                    .bytesPerSecond = bytesPerSecond,
                };
                RpcHelper::callRemoteSafely(*self->hub_, name, progress);
                tellObserver(self->progressObservers_, progress);
            }
        );
    };

    // Directory roots are scanned by the archive operation itself before it packs.
    auto archive = std::make_unique<ArchiveUploadOperation>(fileSystem, std::move(opts));
    for (auto const& rootPath : directoryRootPaths)
    {
        archive->addScanRoot(std::make_unique<LocalScanOperation>(LocalScanOperation::ScanOperationOptions{
            .progressCallback = makeScanProgressCallback("onLocalScanProgress", operationId),
            .localPath = rootPath,
        }));
    }
    const auto scanPhase = archive->scanning();
    enqueue(mode, operationId, std::move(archive));

    Log::info(
        "OperationQueue::{}::onOperationAdded (ArchiveUpload, {} paths, ~{} bytes, {} pre-scans)",
        sessionId_.value(),
        rootCount,
        estimatedTotalBytes,
        directoryRootPaths.size()
    );
    RpcHelper::callRemoteSafely(
        *hub_,
        rpcName("onOperationAdded"),
        SharedData::OperationAdded{
            .operationId = operationId,
            .type = SharedData::OperationType::ArchiveUpload,
            .mode = mode,
            .insertRefresh = true,
            .totalBytes = estimatedTotalBytes,
            .remotePath = remoteArchivePath,
            .scanPhase = scanPhase,
        }
    );
    return {};
}

std::size_t OperationQueue::addBulkDownloadOperation(
    std::shared_ptr<RemoteIo::IRemoteFileSystem> const& fileSystem,
    SharedData::BulkDownloadRequest request,
    std::function<Ids::OperationId(std::size_t)> const& operationIdFor,
    Ids::OperationId const& bulkCardId,
    RefusalObserver const& onRefused
)
{
    const WakeOnReturn wakeOnReturn{*this};
    // Assumed in strand.
    auto transferOptions = sftpOpts_.downloadOptions.value_or(Persistence::DownloadOptions{});
    if (request.allowOverwrite)
        transferOptions.mayOverwrite = true;
    const auto resolvedTimeout = sftpOpts_.operationTimeout.value_or(defaultFutureTimeout);
    const auto allowOverwrite = request.allowOverwrite;

    return splitBulkRequest(
        std::move(request),
        bulkCardId,
        [&](std::size_t index, SharedData::BulkDownloadEntry const& entry, SharedData::BulkDownloadRequest const& unit)
        {
            const auto result = addDownloadOperation(
                fileSystem,
                operationIdFor(index),
                entry.destination,
                entry.source,
                allowOverwrite || entry.mayOverwrite,
                /*isBigFile*/ false,
                unit.insertRefresh,
                /*createMissingDirectories*/ true,
                unit.mode
            );
            if (!result)
            {
                Log::error(
                    "Bulk download: directory entry '{}' failed to queue: {}",
                    entry.source.value(),
                    result.error().toString()
                );
                if (onRefused)
                    onRefused(result.error());
            }
            return result.has_value();
        },
        [&](SharedData::BulkDownloadRequest& unit)
        {
            std::vector<BulkDownloadOperation::PrescannedFile> files;
            files.reserve(unit.entries.size());
            std::ranges::transform(
                unit.entries,
                std::back_inserter(files),
                [](SharedData::BulkDownloadEntry const& entry)
                {
                    return BulkDownloadOperation::PrescannedFile{
                        .source = entry.source,
                        .destination = entry.destination,
                        .sizeBytes = entry.sizeBytes,
                        .mtime = entry.mtime,
                        .mtimeNsec = entry.mtimeNsec,
                        .mtimePrecision = entry.mtimePrecision,
                        .mayOverwrite = entry.mayOverwrite,
                        .isDirectory = entry.isDirectory,
                        .isSymlink = entry.isSymlink,
                        .comparedDestination = entry.comparedDestination,
                    };
                }
            );
            unit.remoteRoot = unit.remoteRoot ? *unit.remoteRoot
                                              : commonParentOf(files, &BulkDownloadOperation::PrescannedFile::source);
            unit.localRoot = unit.localRoot
                ? *unit.localRoot
                : commonParentOf(files, &BulkDownloadOperation::PrescannedFile::destination);

            auto downloadOptions = resolveDownloadOptions(transferOptions, resolvedTimeout);
            // Sync plans list files of directories that do not exist locally yet.
            downloadOptions.createMissingDirectories = true;
            downloadOptions.unsafeFastMode = unsafeFastModeFor();
            auto bulk = std::make_unique<BulkDownloadOperation>(
                fileSystem,
                BulkDownloadOperation::BulkDownloadOperationOptions{
                    .overallProgressCallback = makeBulkProgressCallback("onBulkDownloadProgress", bulkCardId),
                    .remotePath = *unit.remoteRoot,
                    .localPath = *unit.localRoot,
                    .individualOptions = std::move(downloadOptions),
                    .failFast = transferOptions.failFast.value_or(false),
                    .concurrency = bulkConcurrency_,
                }
            );
            bulk->setPrescannedFileList(std::move(files));
            enqueue(unit.mode, bulkCardId, std::move(bulk));
            RpcHelper::callRemoteSafely(
                *hub_,
                rpcName("onOperationAdded"),
                SharedData::OperationAdded{
                    .operationId = bulkCardId,
                    .type = SharedData::OperationType::BulkDownload,
                    .mode = unit.mode,
                    .insertRefresh = unit.insertRefresh,
                    .localPath = *unit.localRoot,
                    .remotePath = *unit.remoteRoot,
                    .canKeepPartialFiles = true,
                }
            );
        }
    );
}

std::expected<void, Operation::Error> OperationQueue::addUploadOperation(
    std::shared_ptr<RemoteIo::IRemoteFileSystem> const& fileSystem,
    Ids::OperationId operationId,
    Paths::LocalPath const& localPath,
    Paths::RemotePath const& remotePath,
    bool allowOverwrite,
    bool isBigFile,
    bool insertRefresh,
    bool createMissingDirectories,
    SharedData::OperationMode mode,
    bool sourceMayVanish,
    std::optional<SharedData::ComparedState> comparedDestination,
    UploadOperation::OnSent onSent,
    std::optional<Paths::RemotePath> adoptPartialOf,
    Log::Toast failureToast
)
{
    const WakeOnReturn wakeOnReturn{*this};
    // Assumed in strand

    const auto localNativePath = localPath.native();

    std::error_code ec;
    // lstat-style: do not follow links here so dangling symlinks can still be uploaded as
    // symlinks (UploadOperation::handleSymlink recreates the literal on the remote).
    const auto symStat = std::filesystem::symlink_status(localNativePath, ec);

    if (ec)
        return std::unexpected(refusedSource(localPath, symStat, ec, sourceMayVanish, failureToast));

    const bool isSymlink = std::filesystem::is_symlink(symStat);
    std::filesystem::file_status stat = symStat;
    if (!isSymlink)
    {
        stat = std::filesystem::status(localNativePath, ec);
        if (ec)
            return std::unexpected(refusedSource(localPath, stat, ec, sourceMayVanish, failureToast));
    }

    auto transferOptions = sftpOpts_.uploadOptions.value_or(Persistence::UploadOptions{});
    if (allowOverwrite)
        transferOptions.mayOverwrite = allowOverwrite;

    const auto resolvedTimeout = sftpOpts_.operationTimeout.value_or(defaultFutureTimeout);

    // Symlinks always go through the single-file UploadOperation path so handleSymlink() can
    // recreate them on the remote, whether or not the target exists or is a directory.
    if (isSymlink || stat.type() == std::filesystem::file_type::regular)
    {
        auto opts = resolveUploadOptions(transferOptions, resolvedTimeout);
        opts.remotePath = remotePath;
        opts.localPath = localPath;
        // A dropped or tracked file comes without a size, the slow path reports no speed.
        opts.bigFileOptimized = isBigFile ||
            takesAsynchronousPath(fileSystem->capabilities(), isSymlink ? 0u : localFileSize(localNativePath));
        opts.createMissingDirectories = createMissingDirectories;
        opts.sourceMayVanish = sourceMayVanish;
        opts.comparedDestination = std::move(comparedDestination);
        opts.onSent = std::move(onSent);
        opts.unsafeFastMode = unsafeFastModeFor(opts.onSent);
        opts.adoptPartialOf = std::move(adoptPartialOf);
        opts.failureToast = failureToast;
        opts.progressCallback = makeUploadProgressCallback(operationId);

        enqueue(mode, operationId, std::make_unique<UploadOperation>(fileSystem, std::move(opts)));
        rememberFailureToast(operationId, failureToast);

        RpcHelper::callRemoteSafely(
            *hub_,
            rpcName("onOperationAdded"),
            SharedData::OperationAdded{
                .operationId = operationId,
                .type = SharedData::OperationType::Upload,
                .mode = mode,
                .insertRefresh = insertRefresh,
                .localPath = localPath,
                .remotePath = remotePath,
                .allowOverwrite = allowOverwrite,
                .canKeepPartialFiles = true,
            }
        );

        return {};
    }
    else if (stat.type() == std::filesystem::file_type::directory)
    {
        auto individualOptions = resolveUploadOptions(transferOptions, resolvedTimeout);
        individualOptions.sourceMayVanish = sourceMayVanish;
        individualOptions.onSent = std::move(onSent);
        individualOptions.unsafeFastMode = unsafeFastModeFor(individualOptions.onSent);
        individualOptions.failureToast = failureToast;
        auto bulk = std::make_unique<BulkUploadOperation>(
            fileSystem,
            BulkUploadOperation::BulkUploadOperationOptions{
                .overallProgressCallback = makeBulkProgressCallback("onBulkUploadProgress", operationId),
                .remotePath = remotePath,
                .localPath = localPath,
                .individualOptions = std::move(individualOptions),
                .failFast = transferOptions.failFast.value_or(false),
                .concurrency = bulkConcurrency_,
            }
        );
        // The scan is part of the bulk, so cancelling or moving the card acts on both.
        bulk->scanFirst(
            std::make_unique<LocalScanOperation>(LocalScanOperation::ScanOperationOptions{
                .progressCallback = makeScanProgressCallback("onLocalScanProgress", operationId),
                .localPath = localPath,
                .failureToast = failureToast,
            })
        );

        enqueue(mode, operationId, std::move(bulk));
        rememberFailureToast(operationId, failureToast);

        RpcHelper::callRemoteSafely(
            *hub_,
            rpcName("onOperationAdded"),
            SharedData::OperationAdded{
                .operationId = operationId,
                .type = SharedData::OperationType::BulkUpload,
                .mode = mode,
                .insertRefresh = insertRefresh,
                .localPath = localPath,
                .remotePath = remotePath,
                .scanPhase = true,
                .canKeepPartialFiles = true,
            }
        );

        bulkResumeStash_.insert_or_assign(
            operationId,
            BulkResumeEntry{
                .request = directoryResumeRequest<SharedData::BulkUploadRequest>(
                    localPath, remotePath, allowOverwrite, insertRefresh, mode
                )
            }
        );

        return {};
    }
    else
    {
        Log::error(
            failureToast, "Local path is neither a file nor a directory: {}.", static_cast<std::uint8_t>(stat.type())
        );
        return std::unexpected(Operation::Error{.type = Operation::ErrorType::OperationNotPossibleOnFileType});
    }
}

std::expected<void, Operation::Error> OperationQueue::addContentUploadOperation(
    std::shared_ptr<RemoteIo::IRemoteFileSystem> const& fileSystem,
    Ids::OperationId operationId,
    UploadSource::Content content,
    Paths::RemotePath const& remotePath,
    SharedData::OperationMode mode,
    std::optional<SharedData::ComparedState> comparedDestination,
    Log::Toast failureToast,
    std::function<void(RemoteIo::FileInformation const& written)> onReplacing
)
{
    const WakeOnReturn wakeOnReturn{*this};
    // Assumed in strand
    assert(content);
    auto opts = resolveUploadOptions(
        sftpOpts_.uploadOptions.value_or(Persistence::UploadOptions{}),
        sftpOpts_.operationTimeout.value_or(defaultFutureTimeout)
    );
    const auto size = content->size();
    opts.progressCallback = makeUploadProgressCallback(operationId);
    opts.remotePath = remotePath;
    opts.bigFileOptimized = takesAsynchronousPath(fileSystem->capabilities(), size);
    opts.content = std::move(content);
    opts.mayOverwrite = true;
    opts.comparedDestination = std::move(comparedDestination);
    opts.failureToast = failureToast;
    opts.onReplacing = std::move(onReplacing);
    enqueue(mode, operationId, std::make_unique<UploadOperation>(fileSystem, std::move(opts)));
    rememberFailureToast(operationId, failureToast);
    // No local file to show or to continue from.
    RpcHelper::callRemoteSafely(
        *hub_,
        rpcName("onOperationAdded"),
        SharedData::OperationAdded{
            .operationId = operationId,
            .type = SharedData::OperationType::Upload,
            .mode = mode,
            .totalBytes = size,
            .remotePath = remotePath,
            .allowOverwrite = true,
            .queuedFirst = mode == SharedData::OperationMode::PriorityQueued,
        }
    );
    return {};
}

std::size_t OperationQueue::addBulkUploadOperation(
    std::shared_ptr<RemoteIo::IRemoteFileSystem> const& fileSystem,
    SharedData::BulkUploadRequest request,
    std::function<Ids::OperationId(std::size_t)> const& operationIdFor,
    Ids::OperationId const& bulkCardId,
    bool sourceMayVanish,
    UploadOperation::OnSent const& onSent,
    Log::Toast failureToast,
    RefusalObserver const& onRefused
)
{
    const WakeOnReturn wakeOnReturn{*this};
    // Assumed in strand.
    auto transferOptions = sftpOpts_.uploadOptions.value_or(Persistence::UploadOptions{});
    if (request.allowOverwrite)
        transferOptions.mayOverwrite = true;
    const auto resolvedTimeout = sftpOpts_.operationTimeout.value_or(defaultFutureTimeout);
    const auto allowOverwrite = request.allowOverwrite;

    return splitBulkRequest(
        std::move(request),
        bulkCardId,
        [&](std::size_t index, SharedData::BulkUploadEntry const& entry, SharedData::BulkUploadRequest const& unit)
        {
            const auto result = addUploadOperation(
                fileSystem,
                operationIdFor(index),
                entry.source,
                entry.destination,
                allowOverwrite || entry.mayOverwrite,
                /*isBigFile*/ false,
                unit.insertRefresh,
                /*createMissingDirectories*/ true,
                unit.mode,
                sourceMayVanish,
                std::nullopt,
                onSent,
                std::nullopt,
                failureToast
            );
            if (!result)
            {
                Log::error(
                    failureToast,
                    "Bulk upload: directory entry '{}' failed to queue: {}",
                    entry.source.toUtf8(),
                    result.error().toString()
                );
                if (onRefused)
                    onRefused(result.error());
            }
            return result.has_value();
        },
        [&](SharedData::BulkUploadRequest& unit)
        {
            std::vector<BulkUploadOperation::PrescannedFile> files;
            files.reserve(unit.entries.size());
            std::ranges::transform(
                unit.entries,
                std::back_inserter(files),
                [](SharedData::BulkUploadEntry const& entry)
                {
                    return BulkUploadOperation::PrescannedFile{
                        .source = entry.source,
                        .destination = entry.destination,
                        .sizeBytes = entry.sizeBytes,
                        .mayOverwrite = entry.mayOverwrite,
                        .isDirectory = entry.isDirectory,
                        .comparedDestination = entry.comparedDestination,
                    };
                }
            );
            unit.localRoot =
                unit.localRoot ? *unit.localRoot : commonParentOf(files, &BulkUploadOperation::PrescannedFile::source);
            unit.remoteRoot = unit.remoteRoot
                ? *unit.remoteRoot
                : commonParentOf(files, &BulkUploadOperation::PrescannedFile::destination);

            auto uploadOptions = resolveUploadOptions(transferOptions, resolvedTimeout);
            uploadOptions.createMissingDirectories = true;
            uploadOptions.sourceMayVanish = sourceMayVanish;
            uploadOptions.onSent = onSent;
            uploadOptions.unsafeFastMode = unsafeFastModeFor(onSent);
            uploadOptions.failureToast = failureToast;
            auto bulk = std::make_unique<BulkUploadOperation>(
                fileSystem,
                BulkUploadOperation::BulkUploadOperationOptions{
                    .overallProgressCallback = makeBulkProgressCallback("onBulkUploadProgress", bulkCardId),
                    .remotePath = *unit.remoteRoot,
                    .localPath = *unit.localRoot,
                    .individualOptions = std::move(uploadOptions),
                    .failFast = transferOptions.failFast.value_or(false),
                    .concurrency = bulkConcurrency_,
                }
            );
            bulk->setPrescannedFileList(std::move(files));
            enqueue(unit.mode, bulkCardId, std::move(bulk));
            rememberFailureToast(bulkCardId, failureToast);
            RpcHelper::callRemoteSafely(
                *hub_,
                rpcName("onOperationAdded"),
                SharedData::OperationAdded{
                    .operationId = bulkCardId,
                    .type = SharedData::OperationType::BulkUpload,
                    .mode = unit.mode,
                    .insertRefresh = unit.insertRefresh,
                    .localPath = *unit.localRoot,
                    .remotePath = *unit.remoteRoot,
                    .canKeepPartialFiles = true,
                }
            );
        }
    );
}

SharedData::Sync::SyncExecutionResult OperationQueue::executeSyncPlan(
    std::shared_ptr<RemoteIo::IRemoteFileSystem> const& fileSystem,
    SyncSession const& session,
    SyncSession::ResolvedPlan plan,
    SharedData::Sync::SyncExecutionRequest const& request,
    LocalOperationQueue& localDeleteQueue
)
{
    const WakeOnReturn wakeOnReturn{*this};
    // Assumed in strand
    using SharedData::Sync::Action;
    SharedData::Sync::SyncExecutionResult result{.failed = std::move(plan.refused)};

    // An entry replaces only a destination the compare saw, and only while it still holds what the compare saw.
    SharedData::BulkUploadRequest uploads{
        .mode = request.mode,
        .localRoot = session.localRoot(),
        .remoteRoot = session.remoteRoot(),
    };
    SharedData::BulkDownloadRequest downloads{
        .mode = request.mode,
        .localRoot = session.localRoot(),
        .remoteRoot = session.remoteRoot(),
    };
    SharedData::BulkDeleteRequest remoteDeletes{.mode = request.mode, .listedContentOnly = true};
    std::vector<Paths::LocalPath> localDeletes;
    std::vector<SharedData::ComparedState> localDeletesCompared;
    const auto localHomes = localHomeDirectories();
    auto remoteGuard = remoteDeleteGuard(fileSystem);
    remoteGuard.trustScannedBelow(session.remoteRoot());

    // The plan lists a directory before its content, so a refused directory refuses every entry below it.
    std::vector<std::string> refusedRemoteDirectories;
    std::vector<std::string> refusedLocalDirectories;
    const auto isBelowAny = [](std::vector<std::string> const& directories, std::string const& relKey)
    {
        return std::ranges::any_of(
            directories,
            [&relKey](std::string const& directory)
            {
                return relKey.size() > directory.size() && relKey.starts_with(directory) &&
                    relKey[directory.size()] == '/';
            }
        );
    };
    const auto refuse = [&result](
                            SharedData::Sync::EnqueuePlanEntry& entry,
                            std::vector<std::string>& refusedDirectories,
                            std::string_view side,
                            std::string const& reason
                        )
    {
        Log::error("Sync: refusing to delete {} '{}' and what is below it: {}", side, entry.relKey, reason);
        if (entry.isDirectory)
            refusedDirectories.push_back(entry.relKey);
        result.failed.push_back(std::move(entry.relKey));
    };

    for (auto& planned : plan.entries)
    {
        auto& entry = planned.entry;
        auto& paths = planned.paths;
        const auto comparedDestination =
            entry.isDirectory ? std::nullopt : std::optional{planned.compared};
        switch (entry.action)
        {
            case Action::Upload:
            {
                uploads.entries.push_back({
                    .source = std::move(paths.local),
                    .destination = std::move(paths.remote),
                    .sizeBytes = entry.sizeBytes,
                    .isDirectory = entry.isDirectory,
                    .withoutContent = entry.isDirectory,
                    .mayOverwrite = planned.compared.exists,
                    .comparedDestination = comparedDestination,
                });
                result.uploads.push_back(std::move(entry.relKey));
                break;
            }
            case Action::Download:
            {
                downloads.entries.push_back({
                    .source = std::move(paths.remote),
                    .destination = std::move(paths.local),
                    .sizeBytes = entry.sizeBytes,
                    .isDirectory = entry.isDirectory,
                    .isSymlink = entry.isSymlink,
                    .withoutContent = entry.isDirectory,
                    .mtime = entry.mtime,
                    .mtimeNsec = entry.mtimeNsec,
                    .mtimePrecision = entry.mtimePrecision,
                    .mayOverwrite = planned.compared.exists,
                    .comparedDestination = comparedDestination,
                });
                result.downloads.push_back(std::move(entry.relKey));
                break;
            }
            case Action::DeleteRemote:
            {
                if (isBelowAny(refusedRemoteDirectories, entry.relKey))
                {
                    result.failed.push_back(std::move(entry.relKey));
                    break;
                }
                if (auto allowed = remoteGuard.check(paths.remote); !allowed)
                {
                    refuse(entry, refusedRemoteDirectories, "remotely", allowed.error().toString());
                    break;
                }
                result.remoteDeleteSources.push_back(paths.remote.value());
                remoteDeletes.entries.push_back({
                    .target = std::move(paths.remote),
                    .isDirectory = entry.isDirectory,
                    .compared = std::move(planned.compared),
                });
                result.remoteDeletes.push_back(std::move(entry.relKey));
                break;
            }
            case Action::DeleteLocal:
            {
                if (isBelowAny(refusedLocalDirectories, entry.relKey))
                {
                    result.failed.push_back(std::move(entry.relKey));
                    break;
                }
                if (auto allowed = refuseProtectedLocalDelete(paths.local, localHomes); !allowed)
                {
                    refuse(entry, refusedLocalDirectories, "locally", allowed.error());
                    break;
                }
                result.localDeleteSources.push_back(paths.local.toUtf8());
                localDeletes.push_back(std::move(paths.local));
                localDeletesCompared.push_back(std::move(planned.compared));
                result.localDeletes.push_back(std::move(entry.relKey));
                break;
            }
        }
    }

    if (!uploads.entries.empty())
    {
        addBulkUploadOperation(
            fileSystem,
            std::move(uploads),
            [](std::size_t)
            {
                return Ids::generateOperationId();
            },
            request.uploadId
        );
    }
    if (!downloads.entries.empty())
    {
        addBulkDownloadOperation(
            fileSystem,
            std::move(downloads),
            [](std::size_t)
            {
                return Ids::generateOperationId();
            },
            request.downloadId
        );
    }
    if (!remoteDeletes.entries.empty() &&
        addBulkDeleteOperation(remoteGuard, fileSystem, remoteDeletes, request.remoteDeleteId) == 0)
    {
        std::ranges::move(result.remoteDeletes, std::back_inserter(result.failed));
        result.remoteDeletes.clear();
        result.remoteDeleteSources.clear();
    }
    if (!localDeletes.empty() &&
        !localDeleteQueue.addDelete({
            .operationId = request.localDeleteId,
            .targets = std::move(localDeletes),
            .mode = request.mode,
            .comparedStates = std::move(localDeletesCompared),
        }))
    {
        std::ranges::move(result.localDeletes, std::back_inserter(result.failed));
        result.localDeletes.clear();
        result.localDeleteSources.clear();
    }

    Log::info(
        "Sync: queued {} uploads, {} downloads, {} remote and {} local deletes, {} failed",
        result.uploads.size(),
        result.downloads.size(),
        result.remoteDeletes.size(),
        result.localDeletes.size(),
        result.failed.size()
    );
    return result;
}

RemoteDeleteGuard OperationQueue::remoteDeleteGuard(std::shared_ptr<RemoteIo::IRemoteFileSystem> const& fileSystem)
{
    return RemoteDeleteGuard{*fileSystem, remoteHome_, sftpOpts_.operationTimeout.value_or(defaultFutureTimeout)};
}

std::expected<void, Operation::Error> OperationQueue::addDeleteOperation(
    std::shared_ptr<RemoteIo::IRemoteFileSystem> const& fileSystem,
    Ids::OperationId operationId,
    Paths::RemotePath const& remotePath,
    bool recursive,
    bool insertRefresh,
    SharedData::OperationMode mode
)
{
    const WakeOnReturn wakeOnReturn{*this};
    auto guard = remoteDeleteGuard(fileSystem);
    return addDeleteOperation(guard, fileSystem, std::move(operationId), remotePath, recursive, insertRefresh, mode);
}

std::expected<void, Operation::Error> OperationQueue::addDeleteOperation(
    RemoteDeleteGuard& guard,
    std::shared_ptr<RemoteIo::IRemoteFileSystem> const& fileSystem,
    Ids::OperationId operationId,
    Paths::RemotePath const& remotePath,
    bool recursive,
    bool insertRefresh,
    SharedData::OperationMode mode
)
{
    const WakeOnReturn wakeOnReturn{*this};
    // Assumed in strand

    if (auto allowed = guard.check(remotePath); !allowed)
    {
        Log::error("Refusing to delete: {}", allowed.error().toString());
        return std::unexpected(
            Operation::Error{.type = Operation::ErrorType::InvalidPath, .extraInfo = allowed.error().toString()}
        );
    }

    // lstat: a symlink to a directory is removed as a link, recursing would delete the target's content.
    auto statFut = fileSystem->later(RemoteIo::Lstat{.path = remotePath});
    if (statFut.wait_for(sftpOpts_.operationTimeout.value_or(defaultFutureTimeout)) != std::future_status::ready)
    {
        Log::error("addDeleteOperation: lstat timed out for '{}'", remotePath.value());
        return std::unexpected(Operation::Error{.type = Operation::ErrorType::FutureTimeout});
    }
    const auto statResult = statFut.get();
    const bool isDirectory = statResult.has_value() && statResult->isDirectory();
    const auto isBulk = recursive && isDirectory;

    auto operation = std::make_unique<DeleteOperation>(
        fileSystem,
        DeleteOperation::DeleteOperationOptions{
            .filesRemovedProgress = makeDeleteProgressCallback(operationId),
            .remotePath = remotePath,
            .futureTimeout = sftpOpts_.operationTimeout.value_or(defaultFutureTimeout),
            .recursive = isBulk,
        }
    );
    if (isBulk)
    {
        // The scan is part of the delete, so cancelling or moving the card acts on both.
        operation->addScanRoot(
            std::make_unique<ScanOperation>(
                fileSystem,
                ScanOperation::ScanOperationOptions{
                    .progressCallback = makeScanProgressCallback("onScanProgress", operationId),
                    .remotePath = remotePath,
                    .futureTimeout = sftpOpts_.operationTimeout.value_or(defaultFutureTimeout),
                }
            )
        );
    }

    enqueue(mode, operationId, std::move(operation));

    RpcHelper::callRemoteSafely(
        *hub_,
        rpcName("onOperationAdded"),
        SharedData::OperationAdded{
            .operationId = operationId,
            .type = SharedData::OperationType::Delete,
            .mode = mode,
            .insertRefresh = insertRefresh,
            .remotePath = remotePath,
            .scanPhase = isBulk,
        }
    );

    return {};
}

std::size_t OperationQueue::addBulkDeleteOperation(
    std::shared_ptr<RemoteIo::IRemoteFileSystem> const& fileSystem,
    SharedData::BulkDeleteRequest const& request,
    Ids::OperationId bulkOperationId
)
{
    const WakeOnReturn wakeOnReturn{*this};
    auto guard = remoteDeleteGuard(fileSystem);
    return addBulkDeleteOperation(guard, fileSystem, request, std::move(bulkOperationId));
}

std::size_t OperationQueue::addBulkDeleteOperation(
    RemoteDeleteGuard& guard,
    std::shared_ptr<RemoteIo::IRemoteFileSystem> const& fileSystem,
    SharedData::BulkDeleteRequest const& request,
    Ids::OperationId bulkOperationId,
    RefusalObserver const& onRefused
)
{
    const WakeOnReturn wakeOnReturn{*this};
    // Assumed in strand. One DeleteOperation, so one card and one completion for the whole request: files are
    // deleted as given, every real directory is scanned first and deleted with its content.
    const auto resolvedTimeout = sftpOpts_.operationTimeout.value_or(defaultFutureTimeout);

    auto operation = std::make_unique<DeleteOperation>(
        fileSystem,
        DeleteOperation::DeleteOperationOptions{
            .filesRemovedProgress = makeDeleteProgressCallback(bulkOperationId),
            .futureTimeout = resolvedTimeout,
            .recursive = true,
        }
    );

    std::vector<DeleteOperation::Target> fileTargets;
    std::size_t scannedDirectories = 0;
    std::size_t failedTargets = 0;
    const auto failTarget = [&](Paths::RemotePath const& target, Operation::Error error)
    {
        if (onRefused)
            onRefused(error);
        operation->addFailedTarget(target, std::move(error));
        ++failedTargets;
    };
    // The roots are scanned one after another, their counts add up on the card.
    const auto scanProgressOfNextRoot =
        ScanProgressDetail::sequentialScanProgress(makeScanProgressCallback("onScanProgress", bulkOperationId));
    for (auto const& entry : request.entries)
    {
        if (auto allowed = guard.check(entry.target); !allowed)
        {
            Log::error("Bulk delete: refusing to delete: {}", allowed.error().toString());
            failTarget(
                entry.target,
                Operation::Error{.type = Operation::ErrorType::InvalidPath, .extraInfo = allowed.error().toString()}
            );
            continue;
        }
        if (entry.isDirectory && !request.listedContentOnly)
        {
            // lstat: a symlink to a directory is removed as a link, recursing would delete the target's content.
            auto statFuture = fileSystem->later(RemoteIo::Lstat{.path = entry.target});
            if (statFuture.wait_for(resolvedTimeout) != std::future_status::ready)
            {
                Log::error("Bulk delete: lstat timed out for '{}'", entry.target.value());
                failTarget(entry.target, Operation::Error{.type = Operation::ErrorType::FutureTimeout});
                continue;
            }
            const auto information = statFuture.get();
            if (information && information->isDirectory())
            {
                operation->addScanRoot(
                    std::make_unique<ScanOperation>(
                        fileSystem,
                        ScanOperation::ScanOperationOptions{
                            .progressCallback = scanProgressOfNextRoot(),
                            .remotePath = entry.target,
                            .futureTimeout = resolvedTimeout,
                        }
                    )
                );
                ++scannedDirectories;
                continue;
            }
        }
        fileTargets.push_back(DeleteOperation::Target{.path = entry.target, .compared = entry.compared});
    }

    const auto queued = fileTargets.size() + scannedDirectories;
    if (queued == 0)
        return 0;
    if (failedTargets > 0)
        Log::warn("Bulk delete: {} items were refused, they are reported as failed", failedTargets);

    // The card reads "Deleting items in <dir>" before any progress arrives.
    const auto commonParent = commonParentOf(request.entries, &SharedData::BulkDeleteEntry::target);
    const auto fileCount = fileTargets.size();
    operation->setTargets(std::move(fileTargets));
    enqueue(request.mode, bulkOperationId, std::move(operation));

    RpcHelper::callRemoteSafely(
        *hub_,
        rpcName("onOperationAdded"),
        SharedData::OperationAdded{
            .operationId = bulkOperationId,
            .type = SharedData::OperationType::BulkDelete,
            .mode = request.mode,
            .insertRefresh = request.insertRefresh,
            .totalBytes = static_cast<std::uint64_t>(fileCount),
            .remotePath = commonParent,
            .scanPhase = scannedDirectories > 0,
        }
    );
    Log::info("Bulk delete: {} files and {} scanned directories in one operation", fileCount, scannedDirectories);

    if (!request.entries.empty())
    {
        bulkResumeStash_.insert_or_assign(bulkOperationId, BulkResumeEntry{.request = request});
    }

    return queued;
}

std::expected<void, Operation::Error> OperationQueue::addRemoteCopyOperation(
    std::shared_ptr<RemoteIo::IRemoteFileSystem> const& fileSystem,
    Ids::OperationId const& operationId,
    SharedData::RemoteCopyRequest request
)
{
    const WakeOnReturn wakeOnReturn{*this};
    // Assumed in strand
    const auto sourceParent = commonParentOf(request.entries, &SharedData::RemoteCopyEntry::source);
    const auto destinationParent = commonParentOf(request.entries, &SharedData::RemoteCopyEntry::destination);
    auto operation = std::make_unique<RemoteCopyOperation>(
        fileSystem,
        RemoteCopyOperation::RemoteCopyOperationOptions{
            .progress = makeBulkProgressCallback("onRemoteCopyProgress", operationId),
            .scanProgress =
                [report = makeScanProgressCallback("onScanProgress", operationId)](
                    std::uint64_t bytes, std::uint64_t entries
                )
            {
                report(bytes, entries, entries);
            },
            .entries = std::move(request.entries),
            .move = request.move,
            .temporarySuffix = Persistence::effectiveTempFileSuffix(
                sftpOpts_.uploadOptions.value_or(Persistence::UploadOptions{}).tempFileSuffix
            ),
            .futureTimeout = sftpOpts_.operationTimeout.value_or(defaultFutureTimeout),
        }
    );
    const auto type = operation->type();
    enqueue(SharedData::OperationMode::Queued, operationId, std::move(operation));

    RpcHelper::callRemoteSafely(
        *hub_,
        rpcName("onOperationAdded"),
        SharedData::OperationAdded{
            .operationId = operationId,
            .type = type,
            .mode = SharedData::OperationMode::Queued,
            .insertRefresh = true,
            .source = sourceParent,
            .destination = destinationParent,
            .scanPhase = true,
        }
    );
    return {};
}

std::expected<void, Operation::Error> OperationQueue::addRenameOperation(
    std::shared_ptr<RemoteIo::IRemoteFileSystem> const& fileSystem,
    Ids::OperationId operationId,
    Paths::RemotePath const& sourcePath,
    Paths::RemotePath const& destinationPath,
    SharedData::OperationMode mode
)
{
    const WakeOnReturn wakeOnReturn{*this};
    // Assumed in strand

    auto operation = std::make_unique<RenameOperation>(
        fileSystem,
        RenameOperation::RenameOperationOptions{
            .sourcePath = sourcePath,
            .destinationPath = destinationPath,
            .futureTimeout = sftpOpts_.operationTimeout.value_or(defaultFutureTimeout),
        }
    );

    enqueue(mode, operationId, std::move(operation));

    RpcHelper::callRemoteSafely(
        *hub_,
        rpcName("onOperationAdded"),
        SharedData::OperationAdded{
            .operationId = operationId,
            .type = SharedData::OperationType::Rename,
            .mode = mode,
            .source = sourcePath,
            .destination = destinationPath,
        }
    );

    return {};
}

void OperationQueue::addSyncScanOperation(
    std::shared_ptr<RemoteIo::IRemoteFileSystem> const& fileSystem,
    Ids::SyncSessionId syncSessionId,
    Ids::OperationId remoteScanId,
    Ids::OperationId localScanId,
    Paths::RemotePath const& remotePath,
    Paths::LocalPath const& localPath,
    bool respectIgnoreFiles,
    bool recursive,
    bool ignoreHidden
)
{
    const WakeOnReturn wakeOnReturn{*this};
    // Create (or replace) the SyncSession.  A fresh id from the frontend is the
    // norm; re-opening over an existing id is handled as "discard previous state".
    const auto remoteFoldsCase = [&]()
    {
        if (RemoteDeleteGuardDetail::looksCaseFolding(remotePath))
            return true;
        const auto home = remoteDeleteGuard(fileSystem).homeDirectory();
        return home && RemoteDeleteGuardDetail::looksCaseFolding(*home);
    }();
    auto session = std::make_shared<SyncSession>(
        SyncSession::Options{
            .sessionId = syncSessionId,
            .localRoot = localPath,
            .remoteRoot = remotePath,
            .remoteFoldsCase = remoteFoldsCase,
        },
        executor_
    );
    syncSessions_[syncSessionId.value()] = session;

    syncScanCallbacks_[remoteScanId.value()] = makeSyncScanCallback(
        syncSessionId, session, localScanId, /*isLocal=*/false, &SyncSession::setRemoteTreeInStrand
    );
    syncScanCallbacks_[localScanId.value()] = makeSyncScanCallback(
        syncSessionId, session, remoteScanId, /*isLocal=*/true, &SyncSession::setLocalTreeInStrand
    );

    // Queue remote scan in build-tree mode.
    // Temp files of transfers on either side and the asides of replaced destinations, a sync neither copies nor
    // deletes them.
    const auto uploadSuffix = Persistence::effectiveTempFileSuffix(
        sftpOpts_.uploadOptions.value_or(Persistence::UploadOptions{}).tempFileSuffix
    );
    const auto downloadSuffix = Persistence::effectiveTempFileSuffix(
        sftpOpts_.downloadOptions.value_or(Persistence::DownloadOptions{}).tempFileSuffix
    );
    std::vector<std::string> temporarySuffixes{
        uploadSuffix,
        downloadSuffix,
        Persistence::asideFileSuffix(uploadSuffix),
        Persistence::asideFileSuffix(downloadSuffix),
    };

    auto remoteScan = std::make_unique<ScanOperation>(
        fileSystem,
        ScanOperation::ScanOperationOptions{
            .progressCallback = makeScanProgressCallback("onScanProgress", remoteScanId),
            .remotePath = remotePath,
            .futureTimeout = sftpOpts_.operationTimeout.value_or(defaultFutureTimeout),
            .respectIgnoreFiles = respectIgnoreFiles,
            .recursive = recursive,
            .ignoreHidden = ignoreHidden,
            .buildTree = true,
            .excludedSuffixes = temporarySuffixes,
        }
    );
    priorityOperations_.emplace_back(remoteScanId, std::move(remoteScan));

    RpcHelper::callRemoteSafely(
        *hub_,
        rpcName("onOperationAdded"),
        SharedData::OperationAdded{
            .operationId = remoteScanId,
            .type = SharedData::OperationType::Scan,
            .mode = SharedData::OperationMode::PriorityQueued,
            .remotePath = remotePath,
        }
    );

    // Queue local scan in build-tree mode.
    auto localScan = std::make_unique<LocalScanOperation>(LocalScanOperation::ScanOperationOptions{
        .progressCallback = makeScanProgressCallback("onLocalScanProgress", localScanId),
        .localPath = localPath,
        .respectIgnoreFiles = respectIgnoreFiles,
        .recursive = recursive,
        .ignoreHidden = ignoreHidden,
        .buildTree = true,
        .excludedSuffixes = std::move(temporarySuffixes),
    });
    priorityOperations_.emplace_back(localScanId, std::move(localScan));

    RpcHelper::callRemoteSafely(
        *hub_,
        rpcName("onOperationAdded"),
        SharedData::OperationAdded{
            .operationId = localScanId,
            .type = SharedData::OperationType::LocalScan,
            .mode = SharedData::OperationMode::PriorityQueued,
            .localPath = localPath,
        }
    );
}

auto OperationQueue::makeSyncScanCallback(
    Ids::SyncSessionId syncSessionId,
    std::weak_ptr<SyncSession> session,
    Ids::OperationId siblingScanId,
    bool isLocal,
    void (SyncSession::*setTree)(SharedData::Sync::ScanNode)
) -> std::function<void(std::expected<SharedData::Sync::ScanNode, std::string>)>
{
    return [weak = weak_from_this(),
               syncSessionId = std::move(syncSessionId),
               session = std::move(session),
               siblingScanId = std::move(siblingScanId),
               isLocal,
               setTree](std::expected<SharedData::Sync::ScanNode, std::string> tree)
    {
        auto self = weak.lock();
        auto locked = session.lock();
        if (!self || !locked)
            return;
        if (!tree)
        {
            self->cancelSiblingScan(siblingScanId);
            RpcHelper::callRemoteSafely(
                *self->hub_, self->rpcName("onSyncScanFailed"), syncSessionId, isLocal, tree.error()
            );
            return;
        }
        boost::asio::post(
            locked->strand(),
            [locked, setTree, tree = std::move(*tree)]() mutable
            {
                ((*locked).*setTree)(std::move(tree));
            }
        );
        RpcHelper::callRemoteSafely(*self->hub_, self->rpcName("onSyncScanPhaseDone"), syncSessionId, isLocal);
    };
}

std::shared_ptr<SyncSession> OperationQueue::syncSession(Ids::SyncSessionId const& sessionId) const
{
    const auto iter = syncSessions_.find(sessionId.value());
    return iter == syncSessions_.end() ? nullptr : iter->second;
}

void OperationQueue::closeSyncSession(Ids::SyncSessionId const& sessionId)
{
    const auto iter = syncSessions_.find(sessionId.value());
    if (iter == syncSessions_.end())
        return;
    if (iter->second)
        iter->second->cancel();
    syncSessions_.erase(iter);
}

void OperationQueue::registerRpc()
{
    on(rpcName("unsafeFastMode"))
        .perform(
            [weak = weak_from_this()](RpcHelper::RpcOnce&& reply)
            {
                auto self = weak.lock();
                if (!self)
                    return reply(SharedData::error("OperationQueue no longer exists"));
                return reply(SharedData::ErrorOrSuccess{SharedData::UnsafeFastModeState{.enabled = self->unsafeFast()}});
            }
        );

    on(rpcName("setUnsafeFastMode"))
        .perform(
            [weak = weak_from_this()](RpcHelper::RpcOnce&& reply, bool enabled)
            {
                auto self = weak.lock();
                if (!self)
                    return reply(SharedData::error("OperationQueue no longer exists"));
                self->unsafeFast(enabled);
                return reply(SharedData::success());
            }
        );

    on(rpcName("setTransferRateLimits"))
        .perform(
            [weak = weak_from_this()](
                RpcHelper::RpcOnce&& reply,
                bool enabled,
                int downloadKibibytesPerSecond,
                int uploadKibibytesPerSecond
            )
            {
                auto self = weak.lock();
                if (!self)
                    return reply(SharedData::error("OperationQueue no longer exists"));
                const auto taken = self->transferRateLimits({
                    .enabled = enabled,
                    .downloadKibibytesPerSecond = downloadKibibytesPerSecond,
                    .uploadKibibytesPerSecond = uploadKibibytesPerSecond,
                });
                if (!taken)
                    return reply(SharedData::error(taken.error()));
                return reply(SharedData::success());
            }
        );

    on(rpcName("isPaused"))
        .perform(
            [weak = weak_from_this()](RpcHelper::RpcOnce&& reply)
            {
                auto self = weak.lock();
                if (!self)
                    return reply(SharedData::error("OperationQueue no longer exists"));

                return reply(
                    SharedData::ErrorOrSuccess{SharedData::IsPaused{
                        .paused = self->paused(),
                    }}
                );
            }
        );

    on(rpcName("cancel"))
        .perform(
            [weak = weak_from_this()](RpcHelper::RpcOnce&& reply, Ids::OperationId operationId, bool keepPartialFiles)
            {
                auto self = weak.lock();
                if (!self)
                    return reply(SharedData::error("OperationQueue no longer exists"));

                self->cancel(std::move(operationId), partialFilesOnCancel(keepPartialFiles));
                return reply(SharedData::success());
            }
        );

    on(rpcName("cancelAll"))
        .perform(
            [weak = weak_from_this()](RpcHelper::RpcOnce&& reply, PartialFilesOnCancel partialFiles)
            {
                auto self = weak.lock();
                if (!self)
                    return reply(SharedData::error("OperationQueue no longer exists"));

                self->cancelAll(partialFiles);
                return reply(SharedData::success());
            }
        );

    on(rpcName("forgetKept"))
        .perform(
            [weak = weak_from_this()](RpcHelper::RpcOnce&& reply, std::vector<Ids::OperationId> const& operationIds)
            {
                auto self = weak.lock();
                if (!self)
                    return reply(SharedData::error("OperationQueue no longer exists"));

                for (auto const& operationId : operationIds)
                    self->forgetKept(operationId);
                return reply(SharedData::success());
            }
        );

    on(rpcName("moveOperation"))
        .perform(
            [weak = weak_from_this()](RpcHelper::RpcOnce&& reply, Ids::OperationId operationId, std::int32_t newIndex)
            {
                auto self = weak.lock();
                if (!self)
                    return reply(SharedData::error("OperationQueue no longer exists"));

                // Reply immediately to release the frontend's backchannel temp
                // RPC name. The actual move + onOperationsReordered broadcast
                // happen asynchronously inside moveOperation's strand task.
                const auto clamped = newIndex < 0 ? std::size_t{0} : static_cast<std::size_t>(newIndex);
                self->moveOperation(std::move(operationId), clamped);
                return reply(SharedData::success());
            }
        );
}
