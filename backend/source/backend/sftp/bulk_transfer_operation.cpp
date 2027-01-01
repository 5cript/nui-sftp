#include <backend/sftp/bulk_transfer_operation.hpp>
#include <backend/sftp/unfinished_operations.hpp>
#include <backend/sftp/transfer_path.hpp>
#include <log/log.hpp>
#include <utility/directory_traversal.hpp>
#include <gimo.hpp>
#include <gimo_ext/std-expected.hpp>

#include <algorithm>
#include <iterator>
#include <optional>
#include <ranges>

namespace
{
    /**
     * @brief The skipped entry at @p index with why @p error says it was skipped: the local problem of a local
     *        failure, the kind of a remote one and the message of a plain remote failure.
     */
    SharedData::IndexedFailure indexedFailureOf(std::size_t index, Operation::Error const& error)
    {
        const auto remoteKind = [&error]() -> std::optional<RemoteIo::RemoteErrorKind>
        {
            if (!error.remoteError || error.remoteError->kind == RemoteIo::RemoteErrorKind::None)
                return std::nullopt;
            return error.remoteError->kind;
        }();
        const auto remoteMessage = [&error, &remoteKind]() -> std::optional<std::string>
        {
            if (remoteKind != RemoteIo::RemoteErrorKind::Failure || error.remoteError->message.empty())
                return std::nullopt;
            return error.remoteError->message;
        }();
        return SharedData::IndexedFailure{
            .index = static_cast<std::uint32_t>(index),
            .type = error.type,
            .localProblem = error.localProblem,
            .remoteErrorKind = remoteKind,
            .remoteMessage = remoteMessage,
        };
    }

    Operation::Error unsupportedType()
    {
        return Operation::Error{
            .type = Operation::ErrorType::OperationNotPossibleOnFileType,
            .extraInfo = "Only files, directories and links are transferred",
        };
    }
}

BulkTransferOperation::BulkTransferOperation(
    std::weak_ptr<RemoteIo::IRemoteFileSystem> fileSystem,
    CommonOptions common
)
    : Operation{}
    , fileSystem_{std::move(fileSystem)}
    , common_{std::move(common)}
    , budget_{std::max(1, common_.concurrency)}
{}

BulkTransferOperation::~BulkTransferOperation()
{
    std::ignore = cancel(false);
    waitForStrandTasks(strand());
}

std::expected<BulkTransferOperation::WorkStatus, BulkTransferOperation::Error> BulkTransferOperation::work()
{
    if (scanPhase_)
    {
        auto result = stepScanPhase(scanPhase_);
        if (!result.has_value())
            return enterErrorState<WorkStatus>(std::move(result).error());
        return result;
    }

    const auto fileSystem = openSession(fileSystem_);
    if (!fileSystem)
        return enterErrorState<WorkStatus>(channelClosedError());
    auto fut = fileSystem->performPromise(
        [this]()
        {
            return workInStrand();
        }
    );
    if (fut.wait_for(common_.futureTimeout) != std::future_status::ready)
    {
        Log::error(common_.failureToast, "{}: work umbrella timed out.", logName());
        return enterErrorState<WorkStatus>({.type = ErrorType::FutureTimeout});
    }
    return fut.get();
}

std::expected<BulkTransferOperation::WorkStatus, BulkTransferOperation::Error> BulkTransferOperation::workInStrand()
{
    using enum OperationState;

    if (scanPhase_)
    {
        Log::error(common_.failureToast, "{}: The scan phase cannot run on the processing thread.", logName());
        return enterErrorState<WorkStatus>(
            Error{.type = ErrorType::ImplementationError, .extraInfo = "Scan phase stepped on the processing thread."}
        );
    }

    switch (state())
    {
        case (NotStarted):
        case (Preparing):
        case (Prepared):
        case (Running):
        {
            const auto fileSystem = openSession(fileSystem_);
            if (!fileSystem)
                return enterErrorState<WorkStatus>(channelClosedError());
            return state() == NotStarted ? start(*fileSystem) : step(*fileSystem);
        }
        case (Finalizing):
        {
            enterState(Completed);
            return WorkStatus::Complete;
        }
        case (Completed):
        {
            Log::warn("{}: Operation already completed.", logName());
            // Dont enter error state here, it would overwrite the success state.
            return std::unexpected(Error{.type = ErrorType::CannotWorkCompletedOperation});
        }
        case (Failed):
        {
            Log::warn("{}: Operation already failed.", logName());
            // Do not enter error state here, it would overwrite the error state.
            return std::unexpected(Error{.type = ErrorType::CannotWorkFailedOperation});
        }
        case (Canceled):
        {
            Log::warn("{}: Operation was canceled.", logName());
            return std::unexpected(Error{.type = ErrorType::CannotWorkCanceledOperation});
        }
        case (PartialSuccess):
        {
            Log::warn("{}: Operation completed with partial success.", logName());
            return std::unexpected(Error{.type = ErrorType::CannotWorkCompletedOperation});
        }
    }
    Log::error(common_.failureToast, "{}: Unknown operation state: {}", logName(), static_cast<int>(state()));
    return enterErrorState<WorkStatus>({.type = ErrorType::UnknownWorkState});
}

std::expected<BulkTransferOperation::WorkStatus, BulkTransferOperation::Error>
BulkTransferOperation::start(RemoteIo::IRemoteFileSystem& fileSystem)
{
    if (entrySource_ == EntrySource::None)
    {
        Log::error(common_.failureToast, "{}: Started without entries.", logName());
        return enterErrorState<WorkStatus>(
            Error{.type = ErrorType::ImplementationError, .extraInfo = "Neither a scan result nor a file list was set."}
        );
    }
    if (entries_.empty())
    {
        if (entrySource_ == EntrySource::Tree)
        {
            Log::error(common_.failureToast, "{}: The scan delivered no entries.", logName());
            return enterErrorState<WorkStatus>(Error{.type = ErrorType::ScanIncomplete});
        }
        Log::info("{}: No entries to transfer.", logName());
        enterState(OperationState::Completed);
        return WorkStatus::Complete;
    }

    if (prescanned())
    {
        // Flat list of absolute (source, destination) pairs: no root to prepare, each child
        // creates its own missing parents.
        cursor_ = 0;
    }
    else
    {
        auto const& root = entries_[0];
        if (!root.isDirectory() || root.parent)
        {
            Log::error(common_.failureToast, "{}: The first entry is not the root directory of the scan.", logName());
            return enterErrorState<WorkStatus>(
                Error{.type = ErrorType::ImplementationError, .extraInfo = "First entry must be a directory."}
            );
        }
        if (common_.remotePath.empty() || common_.localPath.empty())
        {
            Log::error(common_.failureToast, "{}: A scanned tree needs a remote and a local root.", logName());
            return enterErrorState<WorkStatus>(
                Error{.type = ErrorType::ImplementationError, .extraInfo = "A tree needs both roots."}
            );
        }
        const auto result = prepareRootInStrand(fileSystem, root);
        if (!result.has_value())
            return enterErrorState<WorkStatus>(result.error());
        finishedEntries_[0] = true;
        cursor_ = 1;
    }

    enterState(OperationState::Running);
    emitProgress(true);
    return WorkStatus::MoreWork;
}

std::expected<BulkTransferOperation::WorkStatus, BulkTransferOperation::Error>
BulkTransferOperation::step(RemoteIo::IRemoteFileSystem& fileSystem)
{
    if (cursor_ > entries_.size())
    {
        Log::error(common_.failureToast, "{}: Cursor out of range.", logName());
        return enterErrorState<WorkStatus>(Error{
            .type = ErrorType::ImplementationError,
            .extraInfo = "Bulk transfer cursor is beyond the item count, which should never occur."
        });
    }

    const auto slotsBefore = slots_.size();
    const auto completedBefore = completedEntries_;
    const auto releasesBefore = fileSystem.bufferProvider().releaseCount();
    if (const auto filled = fillSlots(fileSystem); !filled.has_value())
        return enterErrorState<WorkStatus>(filled.error());
    // Report newly started files before stepping them: small files finish within this very
    // step and would otherwise never be seen in flight.
    if (slots_.size() > slotsBefore)
        emitProgress(true);

    const auto stepped = stepSlots();
    if (!stepped.has_value())
        return enterErrorState<WorkStatus>(stepped.error());
    std::erase_if(
        slots_,
        [](Slot const& slot)
        {
            return slot.finished;
        }
    );
    setWaitingAside();
    // Waiting only while every file waits for its transfer or a buffer, which wake the queue when they move on.
    // Counted after the erase: an entry deferred again for want of a buffer did not start.
    const bool progressed = *stepped || slots_.size() > slotsBefore || completedEntries_ != completedBefore;
    if (!progressed && !deferred_.empty())
        wakeOnBufferRelease(fileSystem, releasesBefore);

    if (slots_.empty() && deferred_.empty() && waiting_.empty() && cursor_ == entries_.size())
    {
        if (const auto finished = finishInStrand(); !finished.has_value())
            return enterErrorState<WorkStatus>(finished.error());
        emitProgress(true);
        Log::info("{}: Bulk transfer completed.", logName());
        enterState(OperationState::Completed);
        return WorkStatus::Complete;
    }

    // No step follows for a while that would replace the last one.
    emitProgress(progressed && waitsForFile());
    return progressed ? WorkStatus::MoreWork : WorkStatus::Waiting;
}

std::expected<void, BulkTransferOperation::Error>
BulkTransferOperation::fillSlots(RemoteIo::IRemoteFileSystem& fileSystem)
{
    // Directories are created inline and each blocks the strand (a round trip or two on
    // upload), so a step creates only a few before yielding to the queue.
    constexpr std::size_t directoriesPerStep = 8;
    std::size_t directoriesCreated = 0;
    while (static_cast<int>(slots_.size()) < budget_)
    {
        if (auto ready = takeReady(); ready)
        {
            slots_.push_back(*std::move(ready));
            continue;
        }
        // While buffers are short, only probe with a deferred entry once nothing else runs;
        // fresh entries would just burn their prepare round trips and get deferred as well.
        std::size_t index = 0;
        if (!deferred_.empty() && (retryDeferred_ || slots_.empty()))
        {
            index = deferred_.front();
            deferred_.pop_front();
        }
        else if (cursor_ < entries_.size() && retryDeferred_)
        {
            if (entries_[cursor_].isDirectory() && directoriesCreated == directoriesPerStep)
                break;
            index = cursor_++;
        }
        else
        {
            break;
        }

        auto const& entry = entries_[index];
        const auto paths = transferablePaths(index);
        if (!paths)
        {
            Log::warn("{}: Skipping '{}': {}", logName(), displayPath(index), paths.error().toString());
            if (auto source = failureSource(index); !isLeftOut(source))
            {
                failedEntries_.emplace_back(std::move(source), paths.error());
                indexedFailures_.push_back(indexedFailureOf(index, paths.error()));
            }
            completedBytes_ += entry.isRegularFile() ? entry.size : 0u;
            ++completedEntries_;
            continue;
        }
        if (entry.isDirectory())
        {
            // Created inline while the cursor passes it, so files listed after it only start once
            // it exists. Scan order lists parents before children.
            const auto result = createDirectoryInStrand(fileSystem, index, *paths);
            if (!result.has_value())
            {
                // Without a tree, nothing else depends on a directory entry.
                if (!prescanned() && !isSkippableDirectoryError(result.error()))
                    return std::unexpected(result.error());
                Log::warn("{}: Skipping directory '{}': {}", logName(), displayPath(index), result.error().toString());
                failedEntries_.emplace_back(failureSource(index), result.error());
                indexedFailures_.push_back(indexedFailureOf(index, result.error()));
            }
            else
            {
                finishedEntries_[index] = true;
                releaseEntry(*paths);
            }
            ++completedEntries_;
            ++directoriesCreated;
            continue;
        }
        auto child = makeChild(
            index,
            *paths,
            [this, index](std::uint64_t current, std::uint64_t max)
            {
                if (auto* slot = slotFor(index); slot)
                {
                    slot->bytes = current;
                    slot->totalBytes = max;
                }
            }
        );
        child->setWake(wake_);
        child->setWakeAt(wakeAt_);
        // The options of the bulk say for all files whether they overwrite.
        child->fileLine({.files = fileLine().files, .server = fileLine().server, .overwritesAwaited = false});
        handOverWhatIsLeft(*child);
        slots_.push_back(
            Slot{.entryIndex = index, .paths = *paths, .child = std::move(child), .totalBytes = entry.size}
        );
    }
    return {};
}

std::expected<bool, BulkTransferOperation::Error> BulkTransferOperation::stepSlots()
{
    bool progressed = false;
    for (auto& slot : slots_)
    {
        auto result = slot.child->workInStrand();
        if (result.has_value() && result.value() != WorkStatus::Waiting)
            progressed = true;
        if (result.has_value())
        {
            if (result.value() != WorkStatus::Complete)
                continue;
            // A source that may vanish and was gone ends cancelled: no error, but its owner hears it did not go.
            const bool transferred = slot.child->state() != OperationState::Canceled;
            if (!transferred)
                indexedFailures_.push_back(
                    {.index = static_cast<std::uint32_t>(slot.entryIndex), .type = ErrorType::FileNotFound}
                );
            finishSlot(slot, transferred);
            continue;
        }

        const auto error = result.error();
        if (isBufferShortage(error) && slot.bytes == 0)
        {
            // The transfer buffer pool is exhausted, most likely by our own siblings. Put the
            // entry back and try again once a slot frees up instead of failing the bulk.
            if (!bufferShortageLogged_)
            {
                Log::warn("{}: Transfer buffers exhausted, deferring entries until a slot frees up.", logName());
                bufferShortageLogged_ = true;
            }
            deferred_.push_back(slot.entryIndex);
            retryDeferred_ = false;
            // It may have opened its partial file already.
            rememberWhatIsLeftOf(*slot.child);
            slot.child.reset();
            slot.finished = true;
            continue;
        }

        progressed = true;
        Log::log(
            failureLevelOf(error),
            common_.failureToast,
            "{}: Transfer failed for: {}: {}",
            logName(),
            slot.paths.remote.value(),
            error.toString()
        );
        if (isSkippableError(error))
        {
            // Not critical for the bulk as a whole: record the entry for the user and move on.
            failedEntries_.emplace_back(failureSource(slot.paths), error);
            indexedFailures_.push_back(indexedFailureOf(slot.entryIndex, error));
            finishSlot(slot, false);
            if (common_.failFast)
            {
                Log::error(
                    common_.failureToast,
                    "{}: failFast is enabled, failing the whole operation due to the error.",
                    logName()
                );
                return std::unexpected(error);
            }
            continue;
        }
        return std::unexpected(error);
    }
    return progressed;
}

void BulkTransferOperation::setWaitingAside()
{
    const auto waits = std::ranges::stable_partition(
        slots_,
        [](Slot const& slot)
        {
            return !slot.child->waitsForFile();
        }
    );
    std::ranges::move(waits, std::back_inserter(waiting_));
    slots_.erase(waits.begin(), waits.end());
}

std::optional<BulkTransferOperation::Slot> BulkTransferOperation::takeReady()
{
    const auto ready = std::ranges::find_if_not(
        waiting_,
        [](Slot const& slot)
        {
            return slot.child->waitsForFile();
        }
    );
    if (ready == waiting_.end())
        return std::nullopt;
    auto slot = std::move(*ready);
    waiting_.erase(ready);
    return slot;
}

bool BulkTransferOperation::waitsForFile() const
{
    return !waiting_.empty() && slots_.empty() && deferred_.empty() && cursor_ == entries_.size() &&
        std::ranges::all_of(
            waiting_,
            [](Slot const& slot)
            {
                return slot.child->waitsForFile();
            }
        );
}

std::string BulkTransferOperation::awaitedSource() const
{
    return waiting_.empty() ? std::string{} : waiting_.front().child->awaitedSource();
}

void BulkTransferOperation::wakeOnBufferRelease(RemoteIo::IRemoteFileSystem& fileSystem, std::size_t since)
{
    if (!wake_ || awaitedRelease_ == since)
        return;
    awaitedRelease_ = since;
    fileSystem.bufferProvider().notifyOnRelease(since, wake_);
}

void BulkTransferOperation::rememberWhatIsLeftOf(Operation const& child)
{
    leftPartialFiles_.append(child.partialFilesAfterLoss());
    std::ranges::move(child.turnsForLater(), std::back_inserter(leftTurns_));
}

void BulkTransferOperation::handOverWhatIsLeft(Operation& child)
{
    if (auto partialFiles = child.partialFilesInUse(); leftPartialFiles_.leaveOut(partialFiles) > 0u)
        child.inheritPartialFiles(std::move(partialFiles));
    std::erase_if(
        leftTurns_,
        [&child](auto const& turn)
        {
            return child.continuesTurn(*turn);
        }
    );
}

void BulkTransferOperation::finishSlot(Slot& slot, bool transferred)
{
    if (transferred)
    {
        finishedEntries_[slot.entryIndex] = true;
        if (slot.child->leftSomethingOut())
            leftSomethingOut_ = true;
        else
            releaseEntry(slot.paths);
    }
    // Advance by the entry's reported size, not the child's measured size: totalBytes_ is
    // summed from the same reported sizes, so the two converge exactly.
    completedBytes_ += entries_[slot.entryIndex].size;
    ++completedEntries_;
    if (!transferred)
        rememberWhatIsLeftOf(*slot.child);
    slot.child.reset();
    slot.finished = true;
    retryDeferred_ = true;
}

BulkTransferOperation::Slot* BulkTransferOperation::slotFor(std::size_t entryIndex) noexcept
{
    const auto it = std::find_if(
        slots_.begin(),
        slots_.end(),
        [entryIndex](Slot const& slot)
        {
            return slot.entryIndex == entryIndex;
        }
    );
    return it == slots_.end() ? nullptr : &*it;
}

std::uint64_t BulkTransferOperation::fileCount() const noexcept
{
    // Tree mode treats entries_[0] as the synthetic root (not counted toward the user-visible
    // total); prescanned mode has no root, so every entry counts.
    if (entries_.empty())
        return earlierProgress_.entries;
    return earlierProgress_.entries + entries_.size() - (prescanned() ? 0 : 1);
}

std::uint64_t BulkTransferOperation::bytesNow() const noexcept
{
    // Clamp to the listed size: completion adds that size, so a file that grew since the
    // listing must not make the total step backwards.
    std::uint64_t inFlight = 0;
    for (auto const& slot : slots_)
        inFlight += std::min(slot.bytes, entries_[slot.entryIndex].size);
    return completedBytes_ + inFlight;
}

void BulkTransferOperation::emitProgress(bool force)
{
    const auto now = std::chrono::steady_clock::now();
    if (!force && (now - lastEmit_) < common_.progressEmitInterval)
        return;
    lastEmit_ = now;

    SharedData::BulkProgress update{
        .operationId = {},
        .fileCurrentIndex = completedEntries_,
        .fileCount = fileCount(),
        .bytesCurrent = bytesNow(),
        .bytesTotal = totalBytes_,
        .bytesPerSecond = 0,
        .inFlight = {},
        .failedEntryIndices = {},
    };
    update.failedEntryIndices.reserve(indexedFailures_.size());
    std::ranges::transform(
        indexedFailures_, std::back_inserter(update.failedEntryIndices), &SharedData::IndexedFailure::index
    );
    update.bytesPerSecond = rate_.sample(update.bytesCurrent, now);
    update.inFlight.reserve(slots_.size() + deferred_.size() + waiting_.size());
    for (auto const& slot : slots_)
    {
        if (slot.finished)
            continue;
        update.inFlight.push_back(
            SharedData::BulkFileProgress{
                .file = slot.paths.remote.value(),
                .entryIndex = slot.entryIndex,
                .bytes = slot.bytes,
                .totalBytes = slot.totalBytes,
            }
        );
    }
    // Deferred and waiting entries stay listed so consumers do not take their absence for completion.
    const auto listIdle = [this, &update](std::size_t entryIndex)
    {
        update.inFlight.push_back(
            SharedData::BulkFileProgress{
                .file = displayPath(entryIndex),
                .entryIndex = entryIndex,
                .bytes = 0,
                .totalBytes = entries_[entryIndex].size,
            }
        );
    };
    std::ranges::for_each(deferred_, listIdle);
    std::ranges::for_each(waiting_, listIdle, &Slot::entryIndex);
    common_.overallProgressCallback(std::move(update));
}

bool BulkTransferOperation::isBufferShortage(Error const& error) noexcept
{
    return error.remoteError.has_value() &&
        error.remoteError->wrapperError == RemoteIo::WrapperErrors::BufferUnavailable;
}

int BulkTransferOperation::parallelWorkDoable(int parallel) const noexcept
{
    const auto pending = static_cast<std::int64_t>(entries_.size() - std::min(cursor_, entries_.size())) +
        static_cast<std::int64_t>(deferred_.size()) + static_cast<std::int64_t>(slots_.size()) +
        static_cast<std::int64_t>(waiting_.size());
    const auto wanted = std::min<std::int64_t>({parallel, common_.concurrency, pending});
    return static_cast<int>(std::clamp<std::int64_t>(wanted, 1, std::max(1, parallel)));
}

void BulkTransferOperation::setParallelBudget(int slots)
{
    budget_ = std::clamp(slots, 1, std::max(1, common_.concurrency));
}

void BulkTransferOperation::setScanResult(std::vector<SharedData::DirectoryEntry>&& entries, std::uint64_t totalBytes)
{
    entries_ = std::move(entries);
    finishedEntries_.assign(entries_.size(), false);
    totalBytes_ = totalBytes + earlierProgress_.bytes;
    prescannedPaths_.clear();
    entrySource_ = EntrySource::Tree;
}

void BulkTransferOperation::setPrescannedEntries(
    std::vector<SharedData::DirectoryEntry> entries,
    std::vector<EntryPaths> paths,
    std::uint64_t totalBytes
)
{
    entries_ = std::move(entries);
    finishedEntries_.assign(entries_.size(), false);
    prescannedPaths_ = std::move(paths);
    totalBytes_ = totalBytes + earlierProgress_.bytes;
    entrySource_ = EntrySource::Flat;
}

void BulkTransferOperation::addRejectedEntries(std::vector<std::string> const& paths)
{
    for (auto const& path : paths)
    {
        Log::warn("{}: Skipping '{}', its name is not a valid path segment.", logName(), path);
        leftOut_.emplace_back(
            path, Error{.type = ErrorType::InvalidName, .extraInfo = "The name is not a valid path segment"}
        );
    }
}

void BulkTransferOperation::addSkippedLinks(std::vector<std::string> const& paths)
{
    for (auto const& path : paths)
    {
        Log::warn("{}: Skipping the link '{}', links are not transferred from here.", logName(), path);
        leftOut_.emplace_back(
            path,
            Error{
                .type = ErrorType::OperationNotPossibleOnFileType,
                .extraInfo = "Links and junctions are not transferred"
            }
        );
    }
}

void BulkTransferOperation::addSkippedSpecialFiles(std::vector<std::string> const& paths)
{
    for (auto const& path : paths)
    {
        Log::warn("{}: Skipping '{}', it is neither a file nor a directory.", logName(), path);
        leftOut_.emplace_back(path, unsupportedType());
    }
}

void BulkTransferOperation::addUnreadableDirectories(std::vector<std::string> const& paths)
{
    for (auto const& path : paths)
    {
        Log::warn("{}: Skipping the content of '{}', it cannot be listed.", logName(), path);
        leftOut_.emplace_back(
            path, Error{.type = ErrorType::DirectoryUnreadable, .extraInfo = "The directory cannot be listed"}
        );
    }
}

std::vector<std::pair<std::string, BulkTransferOperation::Error>> BulkTransferOperation::getFailed() const
{
    auto failed = earlierProgress_.leftOut;
    failed.insert(failed.end(), leftOut_.begin(), leftOut_.end());
    failed.insert(failed.end(), failedEntries_.begin(), failedEntries_.end());
    return failed;
}

SharedData::EntryCount BulkTransferOperation::entryCount() const
{
    // Without the root of a tree, see fileCount().
    const auto finished = finishedEntries_ | std::views::drop(prescanned() ? 0 : 1);
    const auto arrived = earlierProgress_.arrived + static_cast<std::uint64_t>(std::ranges::count(finished, true));
    // Every other entry is listed once.
    return {
        .arrived = arrived,
        .total = arrived + earlierProgress_.leftOut.size() + leftOut_.size() + failedEntries_.size(),
    };
}

void BulkTransferOperation::countEarlierProgress(BulkResumeProgress progress)
{
    completedEntries_ += progress.entries;
    completedBytes_ += progress.bytes;
    totalBytes_ += progress.bytes;
    earlierProgress_ = std::move(progress);
}

BulkResumeProgress BulkTransferOperation::finishedProgress() const
{
    auto progress = earlierProgress_;
    progress.leftSomethingOut = leftSomethingOut();
    progress.leftOut.insert(progress.leftOut.end(), leftOut_.begin(), leftOut_.end());
    for (std::size_t index = prescanned() ? 0 : 1; index < finishedEntries_.size(); ++index)
    {
        if (finishedEntries_[index])
        {
            ++progress.entries;
            ++progress.arrived;
            progress.bytes += entries_[index].isRegularFile() ? entries_[index].size : 0u;
        }
        else if (const auto paths = transferablePaths(index); !paths)
        {
            // Not in the list of the resumed bulk, whether its turn came or not.
            ++progress.entries;
            if (auto source = failureSource(index); !isLeftOut(source))
                progress.leftOut.emplace_back(std::move(source), paths.error());
        }
    }
    return progress;
}

std::vector<std::size_t> BulkTransferOperation::unfinishedEntryIndices() const
{
    std::vector<std::size_t> unfinished;
    for (std::size_t index = 0; index < finishedEntries_.size(); ++index)
    {
        if (!finishedEntries_[index])
            unfinished.push_back(index);
    }
    return unfinished;
}

std::expected<BulkTransferOperation::EntryPaths, BulkTransferOperation::Error>
BulkTransferOperation::entryPaths(std::size_t entryIndex) const
{
    if (prescanned())
        return prescannedPaths_[entryIndex];
    return BulkTransferDetail::treeEntryPaths(entries_, entryIndex, common_.remotePath, common_.localPath);
}

std::expected<BulkTransferOperation::EntryPaths, BulkTransferOperation::Error>
BulkTransferOperation::transferablePaths(std::size_t entryIndex) const
{
    auto const& entry = entries_[entryIndex];
    if (entry.isRegularFile() || entry.isSymlink() || entry.isDirectory())
        return entryPaths(entryIndex);
    return std::unexpected(unsupportedType());
}

bool BulkTransferOperation::isLeftOut(std::string const& source) const
{
    return std::ranges::contains(leftOut_, source, &std::pair<std::string, Error>::first);
}

bool BulkTransferOperation::childTakesAsynchronousPath(std::uint64_t size) const
{
    const auto locked = fileSystem_.lock();
    return takesAsynchronousPath(locked ? locked->capabilities() : RemoteIo::Capabilities{}, size);
}

namespace BulkTransferDetail
{
    std::expected<BulkTransferOperation::EntryPaths, Operation::Error> treeEntryPaths(
        std::vector<SharedData::DirectoryEntry> const& entries,
        std::size_t entryIndex,
        Paths::RemotePath const& remoteRoot,
        Paths::LocalPath const& localRoot
    )
    {
        using ErrorType = Operation::ErrorType;
        if (remoteRoot.empty() || localRoot.empty())
            return std::unexpected(
                Operation::Error{.type = ErrorType::ImplementationError, .extraInfo = "A tree needs both roots"}
            );
        if (entryIndex >= entries.size())
            return std::unexpected(
                Operation::Error{.type = ErrorType::ImplementationError, .extraInfo = "Entry out of range"}
            );

        const auto refused = [](Paths::PathError const& error)
        {
            if (error.reason == Paths::PathRejection::UnknownParent)
                return Operation::Error{.type = ErrorType::ImplementationError, .extraInfo = "Parent out of range"};
            return Operation::Error{.type = ErrorType::InvalidName, .extraInfo = error.toString()};
        };
        return Utility::walkedRelativePath(entries, entries[entryIndex]) >>=
            gimo::and_then(
                [&](Paths::RelativePath const& relative)
                {
                    return localRoot.join(relative) >>=
                        gimo::and_map(
                            [&](Paths::LocalPath local)
                            {
                                return BulkTransferOperation::EntryPaths{
                                    .remote = remoteRoot / relative, .local = std::move(local)
                                };
                            }
                        );
                }
            ) |
            gimo::or_map_error(refused);
    }
}

std::string BulkTransferOperation::displayPath(std::size_t entryIndex) const
{
    if (auto paths = entryPaths(entryIndex); paths)
        return paths->remote.value();
    return describeEntry(entryIndex);
}

std::string BulkTransferOperation::failureSource(std::size_t entryIndex) const
{
    if (auto paths = entryPaths(entryIndex); paths)
        return failureSource(*paths);
    return describeEntry(entryIndex);
}

std::string BulkTransferOperation::failureSource(EntryPaths const& paths) const
{
    return sourceIsRemote() ? paths.remote.value() : paths.local.toUtf8();
}

std::string BulkTransferOperation::describeEntry(std::size_t entryIndex) const
{
    // The names as listed, one of them is no path segment or the entry would have paths.
    return Utility::describeWalkedEntry(
        sourceIsRemote() ? common_.remotePath.value() : common_.localPath.toUtf8(), entries_, entries_[entryIndex]
    );
}

void BulkTransferOperation::cancelChildrenInStrand(bool adoptCancelState)
{
    const auto cancelChild = [this, adoptCancelState](Slot& slot)
    {
        if (!slot.child)
            return;
        if (childrenKeepPartialFiles_ == true)
            slot.child->keepPartialFiles();
        else if (childrenKeepPartialFiles_ == false)
            slot.child->deletePartialFiles();
        // A lost connection may have made the bulk fail, it goes on later.
        if (!adoptCancelState)
            rememberWhatIsLeftOf(*slot.child);
        std::ignore = slot.child->cancel(adoptCancelState);
    };
    std::ranges::for_each(slots_, cancelChild);
    std::ranges::for_each(waiting_, cancelChild);
    slots_.clear();
    waiting_.clear();
    deferred_.clear();
}

void BulkTransferOperation::keepPartialFiles()
{
    childrenKeepPartialFiles_ = true;
    // Asked for what they leave before they are canceled.
    const auto keep = [](Slot const& slot)
    {
        if (slot.child)
            slot.child->keepPartialFiles();
    };
    std::ranges::for_each(slots_, keep);
    std::ranges::for_each(waiting_, keep);
}

void BulkTransferOperation::deletePartialFiles()
{
    childrenKeepPartialFiles_ = false;
}

Operation::KeptPartialFiles BulkTransferOperation::partialFilesAfterLoss() const
{
    auto left = leftPartialFiles_;
    const auto addFiles = [&left](Slot const& slot)
    {
        if (slot.child)
            left.append(slot.child->partialFilesAfterLoss());
    };
    std::ranges::for_each(slots_, addFiles);
    std::ranges::for_each(waiting_, addFiles);
    return left;
}

WrittenFiles::Turns BulkTransferOperation::turnsForLater() const
{
    auto turns = leftTurns_;
    const auto addTurns = [&turns](Slot const& slot)
    {
        if (slot.child)
            std::ranges::move(slot.child->turnsForLater(), std::back_inserter(turns));
    };
    std::ranges::for_each(slots_, addTurns);
    std::ranges::for_each(waiting_, addTurns);
    return turns;
}

void BulkTransferOperation::inheritTurns(WrittenFiles::Turns turns)
{
    leftTurns_ = std::move(turns);
}

void BulkTransferOperation::inheritPartialFiles(KeptPartialFiles partialFiles)
{
    leftPartialFiles_ = std::move(partialFiles);
}

void BulkTransferOperation::deleteLeftPartialFiles()
{
    auto left = std::exchange(leftPartialFiles_, {});
    left.leaveOut(partialFilesOfOthers());
    left.leaveOut(partialFilesOthersWrote(leftTurns_));
    removeLocalPartialFiles(left.local);
    if (const auto fileSystem = openSession(fileSystem_); fileSystem)
        removeRemotePartialFiles(fileSystem, left.remote);
}

bool BulkTransferOperation::keepsPartialFiles() const
{
    return childrenKeepPartialFiles_ == true;
}

std::expected<void, BulkTransferOperation::Error> BulkTransferOperation::cancel(bool adoptCancelState)
{
    if (scanPhase_)
        scanPhase_->cancel(adoptCancelState);

    // Each child's cancel and destructor would block on the processing thread separately;
    // hop once and do all of them there.
    const auto fileSystem = openSession(fileSystem_);
    if (!(slots_.empty() && waiting_.empty()) && fileSystem && !fileSystem->strand()->withinProcessingThread())
    {
        // Only wait, never get(): a finalized strand hands back an exceptional future and this
        // runs from the destructor too.
        auto fut = fileSystem->performPromise(
            [this, adoptCancelState]() -> bool
            {
                cancelChildrenInStrand(adoptCancelState);
                return true;
            }
        );
        if (fut.wait_for(common_.futureTimeout) != std::future_status::ready)
            Log::error(
                common_.failureToast,
                "{}: cancel umbrella timed out, children stay with the processing thread.",
                logName()
            );
    }
    else
    {
        cancelChildrenInStrand(adoptCancelState);
    }
    if (adoptCancelState)
    {
        if (childrenKeepPartialFiles_ == false)
            deleteLeftPartialFiles();
        enterState(OperationState::Canceled);
    }
    return {};
}

void BulkTransferOperation::pause(bool doPause)
{
    // No progress is taken while paused, the pause would count as time in which nothing moved.
    if (!doPause)
        rate_.restart();
    for (auto& slot : slots_)
    {
        if (slot.child)
            slot.child->pause(doPause);
    }
}

RemoteIo::ProcessingStrand* BulkTransferOperation::strand() const
{
    return strandOf(fileSystem_);
}

void BulkTransferOperation::releaseEntry(EntryPaths const& paths)
{
    // Otherwise the claim is that of the whole directory.
    if (entrySource_ == EntrySource::Flat)
        noLongerUses(paths.remote, paths.local);
}

PathClaims::Uses BulkTransferOperation::uses() const
{
    using enum PathClaims::Purpose;
    const auto remotePurpose = sourceIsRemote() ? Read : Write;
    const auto localPurpose = sourceIsRemote() ? Write : Read;
    PathClaims::Uses uses{};
    const auto add = [this, &uses, remotePurpose, localPurpose](auto const& remote, auto const& local, bool withContent)
    {
        uses.push_back(use(remote, remotePurpose, withContent));
        uses.push_back(use(local, localPurpose, withContent));
    };
    if (entrySource_ != EntrySource::Flat)
    {
        add(common_.remotePath, common_.localPath, true);
        return uses;
    }
    // A directory in the list comes without its content.
    uses.reserve(2u * prescannedPaths_.size());
    for (auto const& paths : prescannedPaths_)
        add(paths.remote, paths.local, false);
    return uses;
}
