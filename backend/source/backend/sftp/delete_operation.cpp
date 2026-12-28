#include <backend/sftp/compared_state_check.hpp>
#include <backend/sftp/delete_operation.hpp>
#include <gimo.hpp>
#include <gimo_ext/std-expected.hpp>

#include <algorithm>
#include <functional>
#include <future>
#include <iterator>
#include <ranges>
#include <set>
#include <utility>

namespace
{
    /**
     * @brief Removes @p path by itself, a directory only when it is empty. Its type is looked up unless given.
     */
    std::expected<void, RemoteIo::RemoteError> removeOneInStrand(
        RemoteIo::IRemoteFileSystem& fileSystem,
        Paths::RemotePath const& path,
        std::optional<SharedData::FileType> type
    )
    {
        if (!type)
        {
            const auto information = fileSystem.inStrand(RemoteIo::Lstat{.path = path});
            if (!information)
                return std::unexpected(information.error());
            type = information->type;
        }
        return *type == SharedData::FileType::Directory
            ? fileSystem.inStrand(RemoteIo::RemoveEmptyDirectory{.path = path})
            : fileSystem.inStrand(RemoteIo::RemoveFile{.path = path});
    }

    /**
     * @brief The paths of @p targets that have another target below them, sorted, so a parent comes first.
     */
    std::set<Paths::RemotePath> directoriesWithTargetsBelow(std::vector<DeleteOperation::Target> const& targets)
    {
        const auto paths =
            targets | std::views::transform(&DeleteOperation::Target::path) | std::ranges::to<std::set>();
        std::set<Paths::RemotePath> directories{};
        for (auto const& path : paths)
        {
            for (auto parent = path.parent(); parent; parent = parent->parent())
            {
                if (paths.contains(*parent))
                    directories.insert(*parent);
            }
        }
        return directories;
    }
}

DeleteOperation::DeleteOperation(std::weak_ptr<RemoteIo::IRemoteFileSystem> fileSystem, DeleteOperationOptions options)
    : Operation{}
    , fileSystem_{std::move(fileSystem)}
    , remotePath_{std::move(options.remotePath)}
    , filesRemovedProgress_{std::move(options.filesRemovedProgress)}
    , futureTimeout_{options.futureTimeout}
    , recursive_{options.recursive}
{}
DeleteOperation::~DeleteOperation()
{}

RemoteIo::ProcessingStrand* DeleteOperation::strand() const
{
    return strandOf(fileSystem_);
}

std::expected<DeleteOperation::WorkStatus, DeleteOperation::Error> DeleteOperation::work()
{
    using enum OperationState;

    if (scanPhase_)
    {
        auto result = stepScanPhase(scanPhase_);
        if (!result.has_value())
            return enterErrorState<WorkStatus>(std::move(result).error());
        return result;
    }
    if (state_ == NotStarted && !directoriesToAsk_.empty())
    {
        return askBeforeDescent() >>=
            gimo::and_map(
                []()
                {
                    return WorkStatus::MoreWork;
                }
            );
    }

    switch (state_)
    {
        case (NotStarted):
        {
            state_ = Preparing;
            [[fallthrough]];
        }
        case (Preparing):
        {
            if (!recursive_)
            {
                if (remotePath_.empty() || remotePath_.isRoot())
                {
                    Log::error("DeleteOperation: Refusing to delete '{}'.", remotePath_.value());
                    return enterErrorState<WorkStatus>({.type = ErrorType::InvalidPath, .extraInfo = remotePath_.value()});
                }
                targets_ = {Target{.path = remotePath_}};
                totalToDelete_ = 1;
                filesRemovedProgress_ = {};
            }
            else if (!scanDelivered_)
            {
                // Without the scanned tree a recursive delete would silently delete nothing.
                Log::error("DeleteOperation: Recursive delete of '{}' has no scan result.", remotePath_.value());
                return enterErrorState<WorkStatus>({.type = ErrorType::ScanIncomplete});
            }
            else if (invalidScanEntry_)
            {
                Log::error(
                    "DeleteOperation: Scan of '{}' returned '{}', which is not a path below it.",
                    remotePath_.value(),
                    *invalidScanEntry_
                );
                return enterErrorState<WorkStatus>({.type = ErrorType::InvalidPath, .extraInfo = *invalidScanEntry_});
            }

            state_ = Prepared;
            [[fallthrough]];
        }
        case (Prepared):
        {
            state_ = Running;
            [[fallthrough]];
        }
        case (Running):
        {
            if (deletedThusFar_ < totalToDelete_)
            {
                auto removeResult = removeOnce(targets_[totalToDelete_ - deletedThusFar_ - 1]);
                if (!removeResult.has_value())
                    return std::unexpected(removeResult.error());
                if (deletedThusFar_ < totalToDelete_)
                    return WorkStatus::MoreWork;
            }
            // Nothing deleted at all is a failure, some items left behind a partial success.
            if (!failedEntries_.empty() && removalFailures_ == totalToDelete_)
                return enterErrorState<WorkStatus>(failedEntries_.back().second);
            state_ = Completed;
            return WorkStatus::Complete;
        }
        case (Finalizing):
        {
            state_ = Completed;
            return WorkStatus::Complete;
        }
        case (Completed):
        {
            Log::warn("DeleteOperation: Operation already completed.");
            // Dont enter error state here, it would overwrite the success state.
            return std::unexpected(Error{.type = ErrorType::CannotWorkCompletedOperation});
        }
        case (Failed):
        {
            Log::warn("DeleteOperation: Operation already failed.");
            // Do not enter error state here, it would overwrite the error state.
            return std::unexpected(Error{.type = ErrorType::CannotWorkFailedOperation});
        }
        case (Canceled):
        {
            Log::warn("DeleteOperation: Operation was canceled.");
            // Do not enter error state here, it would overwrite the cancel state.
            return std::unexpected(Error{.type = ErrorType::CannotWorkCanceledOperation});
        }
        case (PartialSuccess):
        {
            Log::warn("DeleteOperation: Operation completed with partial success.");
            // Do not enter error state here, it would overwrite the partial success state.
            return std::unexpected(Error{.type = ErrorType::CannotWorkCompletedOperation});
        }
    }
    Log::error("DeleteOperation: Unknown operation state: {}", static_cast<int>(state_));
    return enterErrorState<WorkStatus>({.type = ErrorType::UnknownWorkState});
}

std::expected<void, DeleteOperation::Error> DeleteOperation::removeOnce(Target const& target)
{
    const auto fileSystem = openSession(fileSystem_);
    if (!fileSystem)
        return enterErrorState<void>(channelClosedError());
    auto const& path = target.path;
    auto fut = fileSystem->performPromise(
        [weak = std::weak_ptr{fileSystem}, path, compared = target.compared]() -> std::expected<void, Error>
        {
            const auto session = weak.lock();
            if (!session)
                return std::unexpected(channelClosedError());
            return ComparedStateCheck::requireUnchangedRemoteInStrand(*session, path, compared) >>=
                gimo::and_then(
                    [&]() -> std::expected<void, Error>
                    {
                        const auto knownType = compared ? std::optional{compared->type} : std::nullopt;
                        // An item that is already gone, after a resume for one, counts as deleted.
                        if (auto removed = removeOneInStrand(*session, path, knownType);
                            !removed && removed.error().kind != RemoteIo::RemoteErrorKind::NoSuchFile)
                        {
                            return std::unexpected(
                                Error{
                                    .type = ErrorType::DeleteFailed,
                                    .remoteError = std::move(removed).error(),
                                    .extraInfo = path.value(),
                                }
                            );
                        }
                        return {};
                    }
                );
        }
    );
    if (fut.wait_for(futureTimeout_) != std::future_status::ready)
        return enterErrorState<void>({.type = ErrorType::FutureTimeout});

    // One item that cannot be deleted does not keep the others, its directories then stay as well.
    if (auto result = fut.get(); !result.has_value())
    {
        Log::error("DeleteOperation: Failed to delete '{}': {}", path.value(), result.error().toString());
        ++removalFailures_;
        failedEntries_.emplace_back(path.value(), std::move(result).error());
    }

    ++deletedThusFar_;
    if (filesRemovedProgress_)
        filesRemovedProgress_(path.value(), deletedThusFar_, totalToDelete_);
    return {};
}

void DeleteOperation::setScanResult(std::vector<SharedData::DirectoryEntry>&& entries, std::uint64_t /* totalBytes */)
{
    appendScanResult(remotePath_, entries);
}

void DeleteOperation::appendScanResult(Paths::RemotePath const& root, std::vector<SharedData::DirectoryEntry> const& entries)
{
    scanDelivered_ = true;
    for (std::size_t index = 0; index < entries.size(); ++index)
    {
        auto const& entry = entries[index];
        // The scan root is the first entry and the only one without a parent, everything else lies below it.
        if (index > 0 && !entry.parent)
        {
            invalidScanEntry_ = fmt::format("{} has a second root", root.value());
            break;
        }
        const auto relative = SharedData::relativePath(entries, entry);
        if (!relative || root.empty())
        {
            invalidScanEntry_ = relative ? std::string{"no scan root"} : relative.error().toString();
            break;
        }
        auto target = root / *relative;
        if (target.isRoot())
        {
            invalidScanEntry_ = target.value();
            break;
        }
        targets_.push_back(Target{.path = std::move(target)});
    }
    if (invalidScanEntry_)
        targets_.clear();
    totalToDelete_ = targets_.size();
}

void DeleteOperation::setTargets(std::vector<Target> targets)
{
    scanDelivered_ = true;
    for (auto& target : targets)
    {
        if (target.path.empty() || target.path.isRoot())
        {
            invalidScanEntry_ = target.path.value();
            break;
        }
        targets_.push_back(std::move(target));
    }
    if (invalidScanEntry_)
        targets_.clear();
    totalToDelete_ = targets_.size();
    directoriesToAsk_ = directoriesWithTargetsBelow(targets_) | std::views::reverse | std::ranges::to<std::vector>();
}

std::vector<DeleteOperation::Target> DeleteOperation::takeTargetsBelow(Paths::RemotePath const& directory)
{
    const auto isBelow = [&directory](Paths::RemotePath const& path)
    {
        return path != directory && path.isWithin(directory);
    };
    const auto below = std::ranges::stable_partition(targets_, std::not_fn(isBelow), &Target::path);
    std::vector<Target> taken{std::make_move_iterator(below.begin()), std::make_move_iterator(below.end())};
    targets_.erase(below.begin(), below.end());
    std::erase_if(directoriesToAsk_, isBelow);
    totalToDelete_ = targets_.size();
    return taken;
}

std::expected<void, DeleteOperation::Error> DeleteOperation::askBeforeDescent()
{
    const auto fileSystem = openSession(fileSystem_);
    if (!fileSystem)
        return enterErrorState<void>(channelClosedError());
    const auto directory = std::move(directoriesToAsk_.back());
    directoriesToAsk_.pop_back();
    auto future = fileSystem->later(RemoteIo::RemoveBeforeDescent{.path = directory});
    if (future.wait_for(futureTimeout_) != std::future_status::ready)
        return enterErrorState<void>({.type = ErrorType::FutureTimeout});
    const auto result = future.get();
    if (!result && result.error().kind != RemoteIo::RemoteErrorKind::PermissionDenied)
        return enterErrorState<void>({.type = ErrorType::SftpError, .remoteError = result.error()});
    if (result == RemoteIo::BeforeDescent::MayDescend)
        return {};

    // The directory stays a target: it counts as deleted when it is gone, its delete reports why it cannot be.
    const auto below = takeTargetsBelow(directory);
    if (result)
        return {};
    Log::warn(
        "DeleteOperation: '{}' cannot be removed and may be a link, {} items below it stay: {}",
        directory.value(),
        below.size(),
        result.error().toString()
    );
    for (auto const& target : below)
        addFailedTarget(target.path, Error{.type = ErrorType::DeleteFailed, .remoteError = result.error()});
    return {};
}

void DeleteOperation::addScanRoot(std::unique_ptr<ScanOperation> scan)
{
    if (!scanPhase_)
    {
        scanPhase_ = std::make_unique<ScanPhase<ScanOperation>>(
            [this](ScanOperation& finished)
            {
                appendScanResult(finished.remotePath(), finished.ejectEntries());
            },
            [this](ScanOperation& failed, Error const& error)
            {
                Log::error(
                    "DeleteOperation: Scan of '{}' failed, nothing of it is deleted: {}",
                    failed.remotePath().value(),
                    error.toString()
                );
                // The other roots are still deleted, the failure alone does not mean the scans are incomplete.
                scanDelivered_ = true;
                addFailedTarget(failed.remotePath(), error);
            }
        );
    }
    scan->scanForDelete();
    scanRoots_.push_back(scan->remotePath());
    scanPhase_->addRoot(std::move(scan));
}

void DeleteOperation::addFailedTarget(Paths::RemotePath const& target, Error error)
{
    if (!error.extraInfo)
        error.extraInfo = target.value();
    failedEntries_.emplace_back(target.value(), std::move(error));
}

std::expected<void, DeleteOperation::Error> DeleteOperation::cancel(bool adoptCancelState)
{
    if (scanPhase_)
        scanPhase_->cancel(adoptCancelState);

    if (adoptCancelState)
    {
        Log::info("DeleteOperation: Delete of '{}' canceled.", remotePath_.value());
        state_ = OperationState::Canceled;
    }
    return {};
}

PathClaims::Uses DeleteOperation::uses() const
{
    using enum PathClaims::Purpose;
    PathClaims::Uses uses{};
    uses.reserve(targets_.size() + scanRoots_.size() + 1u);
    if (!remotePath_.empty())
        uses.push_back(use(remotePath_, Remove, recursive_));
    for (auto const& root : scanRoots_)
        uses.push_back(use(root, Remove, true));
    for (auto const& target : targets_)
        uses.push_back(use(target.path, Remove, false));
    return uses;
}
