#include <frontend/app_demo/transfer_queue.hpp>

#include <shared_data/file_operations/bulk_delete_progress.hpp>
#include <shared_data/file_operations/bulk_progress.hpp>
#include <shared_data/file_operations/operations_reordered.hpp>
#include <shared_data/file_operations/scan_progress.hpp>
#include <shared_data/file_operations/transfer_progress.hpp>
#include <shared_data/file_operations/unfinished_operations.hpp>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

namespace NuiSftpPage::AppDemo
{
    namespace
    {
        constexpr std::chrono::milliseconds scanDuration{300};
        constexpr std::chrono::milliseconds progressInterval{100};
        /** @brief What opening and closing takes on top of the bytes of a file. */
        constexpr double secondsPerEntry = 0.045;
        constexpr std::size_t transfersAtOnce = 2u;

        nlohmann::json toJson(auto const& described)
        {
            nlohmann::json json{};
            SharedData::to_json(json, described);
            return json;
        }
    }

    TransferQueue::TransferQueue(Emit emit, std::function<std::int64_t()> clock)
        : emit_{std::move(emit)}
        , clock_{std::move(clock)}
    {}

    void TransferQueue::add(Operation operation)
    {
        emit_("onOperationAdded", toJson(operation.added));
        Queued queued{.operation = std::move(operation)};
        for (auto const& entry : queued.operation.entries)
            queued.totalBytes += entry.size;
        queued.scanLeft = queued.operation.scanEvent.empty() ? std::chrono::milliseconds{0} : scanDuration;
        if (queued.operation.added.queuedFirst)
            queue_.push_front(std::move(queued));
        else
            queue_.push_back(std::move(queued));
    }

    void TransferQueue::advance(std::chrono::milliseconds passed)
    {
        // Ends are reported after the walk, what they cause may add operations.
        std::vector<Queued> ended{};
        bool isRegularRunning = false;
        for (auto queued = queue_.begin(); queued != queue_.end();)
        {
            const auto isPrioritized = queued->operation.added.mode != SharedData::OperationMode::Queued;
            const auto mayRun = isPrioritized || (!isPaused_ && !isRegularRunning);
            isRegularRunning = isRegularRunning || !isPrioritized;
            if (!mayRun || !advance(*queued, passed))
            {
                ++queued;
                continue;
            }
            ended.push_back(std::move(*queued));
            queued = queue_.erase(queued);
        }
        for (auto& queued : ended)
            finish(std::move(queued), SharedData::OperationCompletionReason::Completed);
    }

    void TransferQueue::pause(bool isPaused)
    {
        isPaused_ = isPaused;
    }

    bool TransferQueue::isPaused() const
    {
        return isPaused_;
    }

    void TransferQueue::cancel(std::string const& operationId, bool keepPartialFiles)
    {
        const auto position = std::ranges::find_if(
            queue_,
            [&operationId](Queued const& queued)
            {
                return queued.operation.added.operationId.value() == operationId;
            }
        );
        if (position == queue_.end())
            return;
        auto queued = std::move(*position);
        queue_.erase(position);
        endCanceled(std::move(queued), keepPartialFiles);
    }

    void TransferQueue::cancelAll(bool keepPartialFiles)
    {
        for (auto& queued : std::exchange(queue_, {}))
            endCanceled(std::move(queued), keepPartialFiles);
    }

    void TransferQueue::endCanceled(Queued queued, bool keepPartialFiles)
    {
        if (keepPartialFiles && queued.operation.added.canKeepPartialFiles)
            kept_[queued.operation.added.operationId.value()] = queued;
        finish(std::move(queued), SharedData::OperationCompletionReason::Canceled);
    }

    bool TransferQueue::continueKept(std::string const& operationId)
    {
        auto kept = kept_.extract(operationId);
        if (kept.empty())
            return false;
        emit_("onOperationAdded", toJson(kept.mapped().operation.added));
        queue_.push_back(std::move(kept.mapped()));
        return true;
    }

    void TransferQueue::discardKept(std::string const& operationId)
    {
        kept_.erase(operationId);
        emit_(
            "onUnfinishedOperations",
            toJson(
                SharedData::UnfinishedOperationStates{
                    .operations = {{
                        .operationId = Ids::makeOperationId(operationId),
                        .state = SharedData::UnfinishedState::None,
                    }},
                }
            )
        );
    }

    void TransferQueue::forgetKept(std::string const& operationId)
    {
        kept_.erase(operationId);
    }

    void TransferQueue::move(std::string const& operationId, std::size_t newIndex)
    {
        const auto position = std::ranges::find_if(
            queue_,
            [&operationId](Queued const& queued)
            {
                return queued.operation.added.operationId.value() == operationId;
            }
        );
        const auto isApplied = isPaused_ && position != queue_.end() && newIndex < queue_.size();
        if (isApplied)
        {
            auto queued = std::move(*position);
            queue_.erase(position);
            queue_.insert(queue_.begin() + static_cast<std::ptrdiff_t>(newIndex), std::move(queued));
        }
        emit_(
            "onOperationsReordered",
            toJson(
                SharedData::OperationsReordered{
                    .operationId = Ids::makeOperationId(operationId),
                    .newIndex = static_cast<std::int32_t>(newIndex),
                    .applied = isApplied,
                }
            )
        );
    }

    void TransferQueue::limitRates(bool isEnabled, int download, int upload)
    {
        isLimited_ = isEnabled;
        downloadLimit_ = download;
        uploadLimit_ = upload;
    }

    void TransferQueue::start(Queued& queued)
    {
        queued.hasStarted = true;
        if (queued.operation.scanEvent.empty())
            reportProgress(queued);
        else
            reportScan(queued, false);
    }

    bool TransferQueue::advance(Queued& queued, std::chrono::milliseconds passed)
    {
        if (!queued.hasStarted)
        {
            start(queued);
            return false;
        }
        if (queued.scanLeft.count() > 0)
        {
            queued.scanLeft -= passed;
            if (queued.scanLeft.count() > 0)
                return false;
            reportScan(queued, true);
            reportProgress(queued);
            return queued.operation.entries.empty();
        }

        auto const& entries = queued.operation.entries;
        const auto atOnce = queued.operation.progressKind == ProgressKind::Bulk ? transfersAtOnce : 1u;
        queued.elapsed += passed;
        auto budget = rateOf(queued) * static_cast<double>(passed.count()) / 1000.0;
        while (budget > 0.0 && queued.finishedEntries != entries.size())
        {
            while (queued.running.size() < atOnce && queued.nextEntry != entries.size())
                queued.running.push_back({.index = queued.nextEntry++});
            const auto share = budget / static_cast<double>(queued.running.size());
            for (auto& running : queued.running)
            {
                const auto taken = std::min(share, costOf(queued, running.index) - running.done);
                running.done += taken;
                budget -= taken;
            }
            // Rounding never keeps the loop alive: what is left of a byte counts as done.
            const auto isDone = [this, &queued](Running const& running)
            {
                return costOf(queued, running.index) - running.done < 1.0;
            };
            for (auto const& running : queued.running)
            {
                if (!isDone(running))
                    continue;
                auto const& entry = entries[running.index];
                ++queued.finishedEntries;
                queued.finishedBytes += entry.size;
                if (entry.apply)
                    entry.apply();
            }
            std::erase_if(queued.running, isDone);
            if (budget < 1.0)
                break;
        }

        queued.sinceProgress += passed;
        const auto isThrough = queued.finishedEntries == entries.size();
        if (isThrough || queued.sinceProgress >= progressInterval)
        {
            queued.sinceProgress = {};
            reportProgress(queued);
        }
        return isThrough;
    }

    double TransferQueue::rateOf(Queued const& queued) const
    {
        const auto isDownload = SharedData::isDownload(queued.operation.added.type);
        const auto limit = isDownload ? downloadLimit_ : uploadLimit_;
        // A line is never perfectly even.
        const auto seconds = static_cast<double>(queued.elapsed.count()) / 1000.0;
        const auto rate = queued.operation.bytesPerSecond * (0.94 + 0.06 * std::sin(seconds * 2.3));
        if (!isLimited_ || limit <= 0 || SharedData::isTransferWithinServer(queued.operation.added.type))
            return rate;
        return std::min(rate, static_cast<double>(limit) * 1024.0);
    }

    double TransferQueue::costOf(Queued const& queued, std::size_t index) const
    {
        return static_cast<double>(queued.operation.entries[index].size) +
            queued.operation.bytesPerSecond * secondsPerEntry;
    }

    std::uint64_t TransferQueue::shownBytes(Queued const& queued, Running const& running, double cost)
    {
        const auto size = static_cast<double>(queued.operation.entries[running.index].size);
        return static_cast<std::uint64_t>(size * std::min(1.0, running.done / cost));
    }

    void TransferQueue::reportScan(Queued const& queued, bool isDone)
    {
        const auto found =
            queued.operation.scanned.value_or(Scanned{queued.operation.entries.size(), queued.totalBytes});
        emit_(
            queued.operation.scanEvent,
            toJson(
                SharedData::ScanProgress{
                    .operationId = queued.operation.added.operationId,
                    .totalBytes = isDone ? found.bytes : 0u,
                    .currentIndex = isDone ? found.entries : 0u,
                    .totalScanned = isDone ? found.entries : 0u,
                }
            )
        );
    }

    void TransferQueue::reportProgress(Queued const& queued)
    {
        auto const& operation = queued.operation;
        auto const& entries = operation.entries;
        auto bytesDone = queued.finishedBytes;
        std::vector<SharedData::BulkFileProgress> inFlight{};
        for (auto const& running : queued.running)
        {
            auto const& entry = entries[running.index];
            const auto bytes = shownBytes(queued, running, costOf(queued, running.index));
            bytesDone += bytes;
            inFlight.push_back({
                .file = entry.shownPath,
                .entryIndex = running.index,
                .bytes = bytes,
                .totalBytes = entry.size,
            });
        }
        const auto rate = queued.elapsed.count() == 0 ? std::int64_t{0} : static_cast<std::int64_t>(rateOf(queued));
        if (operation.onProgress)
            operation.onProgress(bytesDone, queued.totalBytes);

        switch (operation.progressKind)
        {
            case ProgressKind::Single:
                return emit_(
                    operation.progressEvent,
                    toJson(
                        SharedData::TransferProgress{
                            .operationId = operation.added.operationId,
                            .min = 0u,
                            .max = queued.totalBytes,
                            .current = bytesDone,
                            .bytesPerSecond = rate,
                        }
                    )
                );
            case ProgressKind::Bulk:
                return emit_(
                    operation.progressEvent,
                    toJson(
                        SharedData::BulkProgress{
                            .operationId = operation.added.operationId,
                            .fileCurrentIndex = queued.finishedEntries,
                            .fileCount = entries.size(),
                            .bytesCurrent = bytesDone,
                            .bytesTotal = queued.totalBytes,
                            .bytesPerSecond = rate,
                            .inFlight = std::move(inFlight),
                        }
                    )
                );
            case ProgressKind::Items:
                return emit_(
                    operation.progressEvent,
                    toJson(
                        SharedData::BulkDeleteProgress{
                            .operationId = operation.added.operationId,
                            .currentFile = entries.empty()
                                ? std::string{}
                                : entries[std::min(queued.finishedEntries, entries.size() - 1u)].shownPath,
                            .filesDeleted = queued.finishedEntries,
                            .totalFiles = entries.size(),
                        }
                    )
                );
            case ProgressKind::None:
                return;
        }
    }

    void TransferQueue::finish(Queued queued, SharedData::OperationCompletionReason reason)
    {
        auto const& added = queued.operation.added;
        const auto now = std::chrono::system_clock::time_point{std::chrono::seconds{clock_()}};
        SharedData::OperationCompleted completed{
            .reason = reason,
            .operationId = added.operationId,
            .completionTime = now,
            .unfinished = kept_.contains(added.operationId.value())
                ? SharedData::UnfinishedState::Kept
                : SharedData::UnfinishedState::None,
        };
        if (queued.operation.progressKind == ProgressKind::Single)
        {
            completed.localPath = added.localPath;
            completed.remotePath = added.remotePath;
        }
        else if (queued.operation.progressKind != ProgressKind::None)
            completed.entryCount = SharedData::EntryCount{
                .arrived = queued.finishedEntries,
                .total = queued.operation.entries.size(),
            };
        emit_("onOperationCompleted", toJson(completed));
        if (queued.operation.onEnd)
            queued.operation.onEnd(reason == SharedData::OperationCompletionReason::Completed);
    }
}
