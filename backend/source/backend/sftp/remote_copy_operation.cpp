#include <backend/sftp/compared_state_check.hpp>
#include <backend/sftp/remote_copy_operation.hpp>
#include <backend/sftp/remote_delete_guard.hpp>
#include <backend/sftp/temporary_token.hpp>
#include <persistence/state/sftp_options.hpp>
#include <remote_io/remote_file_system_helpers.hpp>
#include <shared_data/file_operations/temporary_copy_name.hpp>
#include <backend/sftp/lookalike_key.hpp>

#include <fmt/format.h>
#include <gimo.hpp>
#include <gimo_ext/std-expected.hpp>

#include <algorithm>
#include <iterator>
#include <atomic>
#include <deque>
#include <future>
#include <mutex>
#include <ranges>
#include <string_view>
#include <tuple>
#include <utility>

namespace
{
    using Error = Operation::Error;
    using ErrorType = Operation::ErrorType;
    using Outcome = RemoteIo::AsyncTransferContext::Outcome;

    bool isTimeLeft(std::chrono::steady_clock::time_point deadline)
    {
        return std::chrono::steady_clock::now() < deadline;
    }

    /**
     * @brief Takes the first of @p items that @p isWanted out of them.
     */
    template <typename ItemT, typename PredicateT>
    std::optional<ItemT> takeFirst(std::vector<ItemT>& items, PredicateT const& isWanted)
    {
        const auto found = std::ranges::find_if(items, isWanted);
        if (found == items.end())
            return std::nullopt;
        auto item = std::optional{std::move(*found)};
        items.erase(found);
        return item;
    }

    Error remoteErrorOf(ErrorType type, RemoteIo::RemoteError error)
    {
        return Error{.type = type, .remoteError = std::move(error)};
    }

    Error cannotReplaceError()
    {
        return Error{
            .type = ErrorType::OperationNotPossibleOnFileType,
            .extraInfo = "a directory and a file cannot replace each other",
        };
    }

    Error cannotCopyError()
    {
        return Error{
            .type = ErrorType::OperationNotPossibleOnFileType,
            .extraInfo = "only files, directories and links are copied",
        };
    }

    /**
     * @brief What a rename that failed with @p error means: false when the item has to be copied instead.
     */
    std::expected<bool, Error> notRenamed(RemoteIo::IRemoteFileSystem const& fileSystem, RemoteIo::RemoteError error)
    {
        // A server tells no more of a rename between two of its file systems, so any other reason may be behind it.
        const bool mayBeElsewhere = error.kind == RemoteIo::RemoteErrorKind::Failure;
        if (mayBeElsewhere && fileSystem.capabilities().serverSideCopy)
            return false;
        auto failure = remoteErrorOf(
            mayBeElsewhere ? ErrorType::CannotMoveWithoutCopy : ErrorType::RenameFailure, std::move(error)
        );
        if (mayBeElsewhere)
            failure.extraInfo =
                "The destination may be on another file system, and this server cannot copy files itself";
        return std::unexpected(std::move(failure));
    }

    /**
     * @brief What is gone already counts as removed.
     */
    std::expected<void, Error> removedOrGone(std::expected<void, RemoteIo::RemoteError> const& removed)
    {
        if (removed || RemoteIo::isMissing(removed.error()))
            return {};
        return std::unexpected(remoteErrorOf(ErrorType::DeleteFailed, removed.error()));
    }

    /**
     * @brief Whether every other item would fail the same way: without the connection, or when the server copies
     *        nothing for this session.
     */
    bool concernsEveryItem(Error const& error)
    {
        using enum RemoteIo::RemoteErrorKind;
        if (error.type == ErrorType::ChannelClosed)
            return true;
        if (!error.remoteError)
            return false;
        const auto kind = error.remoteError->kind;
        // With a code the server said so of the item. OpenSSH does for a name or path its file system refuses. libssh
        // uses the code for an answer of the wrong type as well, then each item fails by itself.
        const bool isBrokenAnswer = kind == ProtocolViolation && error.remoteError->protocolCode == 0;
        return kind == ConnectionLost || kind == ConnectionLimit || kind == TimedOut || isBrokenAnswer;
    }

    Error copyErrorOf(RemoteIo::CopyContext const& context)
    {
        return Operation::remoteMoveError(
            context.error().value_or(RemoteIo::RemoteError{.message = "The copy ended before it was complete"})
        );
    }

    /**
     * @brief Lets the transfers that wait for @p destination know what is there now. In a task of its own, it may ask
     *        the server.
     */
    void tellArrived(
        std::weak_ptr<RemoteIo::IRemoteFileSystem> const& fileSystem,
        std::shared_ptr<WrittenFiles::Turn> turn,
        Paths::RemotePath destination
    )
    {
        const auto session = fileSystem.lock();
        if (!turn || !session || !session->strand())
            return;
        session->strand()->pushTask(
            [fileSystem, turn = std::move(turn), destination = std::move(destination)]()
            {
                const auto session = fileSystem.lock();
                if (session && !turn->leaveUnnoticed())
                    turn->arrived(ComparedStateCheck::knownRemoteStateInStrand(*session, destination));
            }
        );
    }

    /**
     * @brief Removes the temporary file, which nobody else writes while @p turn lasts.
     */
    void removeLater(
        std::weak_ptr<RemoteIo::IRemoteFileSystem> const& fileSystem,
        std::shared_ptr<WrittenFiles::Turn> turn,
        Paths::RemotePath temporary
    )
    {
        if (const auto session = fileSystem.lock(); session && session->strand())
            session->later(
                RemoteIo::RemoveFile{.path = std::move(temporary)}, [turn = std::move(turn)](auto const&) {}
            );
    }

    /**
     * @brief Whether @p path is @p directory or lies below it, both canonical, on a server that may fold case.
     */
    bool isSameOrBelow(Paths::RemotePath const& path, Paths::RemotePath const& directory)
    {
        using namespace RemoteDeleteGuardDetail;
        const bool foldsCase = looksCaseFolding(path) || looksCaseFolding(directory);
        return path.isWithin(directory) || (foldsCase && isWithinIgnoringCase(path, directory));
    }

    bool isSame(Paths::RemotePath const& path, Paths::RemotePath const& other)
    {
        return isSameOrBelow(path, other) && isSameOrBelow(other, path);
    }

    /**
     * @brief The names in @p path, without those that stay where they are.
     */
    std::vector<std::string> namesIn(std::string_view path)
    {
        std::vector<std::string> names{};
        for (auto const part : std::views::split(path, '/'))
        {
            const auto name = std::string_view{part};
            if (!name.empty() && name != ".")
                names.emplace_back(name);
        }
        return names;
    }

    /**
     * @brief Whether the way from the link @p link with the content @p target goes through @p other, a path without
     *        links above its last name, by whatever links are on it. Links count as themselves.
     */
    bool leadsThrough(
        RemoteIo::IRemoteFileSystem& fileSystem,
        Paths::RemotePath const& link,
        std::string_view target,
        Paths::RemotePath const& other
    )
    {
        // No server follows more.
        constexpr int maximumLinks = 64;
        int links = 0;
        auto place = Paths::RemotePath::root();
        std::deque<std::string> left{};
        const auto follow = [&place, &left](std::string_view content)
        {
            if (content.starts_with('/'))
                place = Paths::RemotePath::root();
            const auto names = namesIn(content);
            left.insert(left.begin(), names.begin(), names.end());
        };
        follow(target);
        if (!target.starts_with('/'))
            follow(link.parent().value_or(Paths::RemotePath::root()).value());
        while (!left.empty() && links <= maximumLinks)
        {
            const auto name = std::move(left.front());
            left.pop_front();
            if (name == "..")
            {
                place = place.parent().value_or(place);
                continue;
            }
            const auto segment = Paths::PathSegment::make(name);
            if (!segment)
                return false;
            const auto directory = std::exchange(place, place / *segment);
            if (isSame(place, other))
                return true;
            const auto next = fileSystem.inStrand(RemoteIo::ReadLink{.path = place});
            if (!next)
                continue;
            ++links;
            place = directory;
            follow(*next);
        }
        return false;
    }

    /**
     * @brief Whether @p source holds something at the place where it lies itself below @p destination, all of them
     *        canonical. Merged into @p destination it would then replace itself.
     */
    bool containsItsOwnPlace(
        RemoteIo::IRemoteFileSystem& fileSystem,
        Paths::RemotePath const& source,
        Paths::RemotePath const& destination
    )
    {
        const auto names = source.relativeTo(destination);
        if (!names)
            return true;
        const auto found = fileSystem.inStrand(RemoteIo::Lstat{.path = source / *names});
        return found || !RemoteIo::isMissing(found.error());
    }

    /**
     * @brief The permission bits of @p permissions, nothing when the server did not tell them.
     */
    std::optional<std::filesystem::perms> knownPermissions(std::filesystem::perms permissions)
    {
        if (permissions == std::filesystem::perms::unknown)
            return std::nullopt;
        return permissions & std::filesystem::perms::mask;
    }
}

std::string RemoteCopyOperation::duplicateName(std::string_view name, bool isDirectory, int number)
{
    const auto dot = name.rfind('.');
    const bool hasExtension = !isDirectory && dot != std::string_view::npos && dot != 0u;
    const auto stem = name.substr(0u, hasExtension ? dot : name.size());
    const auto extension = name.substr(stem.size());
    return number == 1 ? fmt::format("{} (copy){}", stem, extension)
                       : fmt::format("{} (copy {}){}", stem, number, extension);
}

class RemoteCopyOperation::LateArrivals
{
  public:
    explicit LateArrivals(std::function<void(SharedData::BulkProgress const&)> report)
        : report_{std::move(report)}
    {}

    void add(std::uint64_t size)
    {
        const std::scoped_lock lock{mutex_};
        ++entries_;
        bytes_ += size;
        if (canceledAt_)
            report();
    }

    /**
     * @brief Reports @p progress with what arrived by now, and again for each that still does.
     */
    void countOnFrom(SharedData::BulkProgress progress)
    {
        const std::scoped_lock lock{mutex_};
        canceledAt_ = std::move(progress);
        canceledAt_->isWhatArrived = true;
        report();
    }

  private:
    void report() const
    {
        auto progress = *canceledAt_;
        progress.fileCurrentIndex += entries_;
        progress.bytesCurrent += bytes_;
        report_(progress);
    }

    std::mutex mutex_{};
    std::function<void(SharedData::BulkProgress const&)> report_;
    std::optional<SharedData::BulkProgress> canceledAt_{};
    std::uint64_t entries_{0u};
    std::uint64_t bytes_{0u};
};

RemoteCopyOperation::RemoteCopyOperation(
    std::weak_ptr<RemoteIo::IRemoteFileSystem> fileSystem,
    RemoteCopyOperationOptions options
)
    : fileSystem_{std::move(fileSystem)}
    , options_{std::move(options)}
    , lateArrivals_{std::make_shared<LateArrivals>(options_.progress)}
    , token_{temporaryToken()}
{
    trees_.reserve(options_.entries.size());
}

RemoteCopyOperation::~RemoteCopyOperation()
{
    // A cancel that was not waited for may still be on its way.
    waitForStrandTasks(RemoteCopyOperation::strand());
    std::ignore = RemoteCopyOperation::cancel(false);
    waitForStrandTasks(RemoteCopyOperation::strand());
}

RemoteIo::ProcessingStrand* RemoteCopyOperation::strand() const
{
    return strandOf(fileSystem_);
}

std::expected<RemoteCopyOperation::WorkStatus, RemoteCopyOperation::Error> RemoteCopyOperation::work()
{
    if (scanPhase_)
    {
        if (auto stepped = stepScanPhase(scanPhase_); !stepped)
            return enterErrorState<WorkStatus>(std::move(stepped).error());
        if (fatalError_)
            return enterErrorState<WorkStatus>(*fatalError_);
        if (!scanPhase_)
            finishPreparing();
        return WorkStatus::MoreWork;
    }

    const auto fileSystem = openSession(fileSystem_);
    if (!fileSystem)
        return enterErrorState<WorkStatus>(channelClosedError());
    auto future = fileSystem->performPromise(
        [this]()
        {
            return workInStrand();
        }
    );
    if (future.wait_for(options_.futureTimeout) != std::future_status::ready)
        return enterErrorState<WorkStatus>({.type = ErrorType::FutureTimeout});
    return future.get();
}

std::expected<RemoteCopyOperation::WorkStatus, RemoteCopyOperation::Error> RemoteCopyOperation::workInStrand()
{
    using enum OperationState;

    switch (state_)
    {
        case NotStarted:
        case Preparing:
        case Prepared:
        case Running:
        {
            state_ = Running;
            const auto fileSystem = openSession(fileSystem_);
            if (!fileSystem)
                return enterErrorState<WorkStatus>(channelClosedError());
            return step(*fileSystem);
        }
        case Finalizing:
        {
            state_ = Completed;
            return WorkStatus::Complete;
        }
        case Completed:
        case PartialSuccess:
            return std::unexpected(Error{.type = ErrorType::CannotWorkCompletedOperation});
        case Failed:
            return std::unexpected(Error{.type = ErrorType::CannotWorkFailedOperation});
        case Canceled:
            return std::unexpected(Error{.type = ErrorType::CannotWorkCanceledOperation});
    }
    return enterErrorState<WorkStatus>({.type = ErrorType::UnknownWorkState});
}

std::expected<RemoteCopyOperation::WorkStatus, RemoteCopyOperation::Error>
RemoteCopyOperation::step(RemoteIo::IRemoteFileSystem& fileSystem)
{
    const auto deadline = std::chrono::steady_clock::now() + options_.stepBudget;
    bool progressed = true;
    switch (phase_)
    {
        case Phase::Prepare:
        {
            if (!options_.move && !fileSystem.capabilities().serverSideCopy)
                return enterErrorState<WorkStatus>(remoteErrorOf(
                    ErrorType::SftpError,
                    RemoteIo::RemoteError{
                        .kind = RemoteIo::RemoteErrorKind::Unsupported,
                        .message = "This server cannot copy files itself",
                    }
                ));
            while (entryIndex_ < options_.entries.size() && !fatalError_)
            {
                const auto failuresBefore = failureCount_;
                prepare(fileSystem, options_.entries[entryIndex_++]);
                // Nothing else counts what was refused.
                entriesTotal_ += failureCount_ - failuresBefore;
                if (std::chrono::steady_clock::now() >= deadline)
                    break;
            }
            if (entryIndex_ == options_.entries.size() && !fatalError_)
            {
                if (unscanned_.empty())
                    finishPreparing();
                else
                    scanTrees();
            }
            break;
        }
        case Phase::Copy:
        {
            const bool collected = collectFinished(fileSystem, deadline);
            const bool startedAwaited = startAwaited(fileSystem, deadline);
            const bool startedNext = startNext(fileSystem, deadline);
            progressed = collected || startedAwaited || startedNext;
            if (startedAll() && copying_.empty() && waiting_.empty())
            {
                phase_ = Phase::DirectoryPermissions;
                progressed = true;
            }
            break;
        }
        case Phase::DirectoryPermissions:
        {
            if (!setDirectoryPermissions(fileSystem, deadline))
                break;
            phase_ = options_.move ? Phase::RemoveSources : Phase::Done;
            // Of what is there now.
            lookup_ = {};
            beginRemoving(0u);
            break;
        }
        case Phase::RemoveSources:
        {
            if (removeSources(fileSystem, deadline))
                phase_ = Phase::Done;
            break;
        }
        case Phase::Done:
            break;
    }

    if (fatalError_)
        return enterErrorState<WorkStatus>(*fatalError_);
    if (phase_ == Phase::Done)
        return finish();
    reportProgress(false);
    return progressed ? WorkStatus::MoreWork : WorkStatus::Waiting;
}

void RemoteCopyOperation::prepare(RemoteIo::IRemoteFileSystem& fileSystem, SharedData::RemoteCopyEntry const& entry)
{
    auto const& source = entry.source;
    for (auto const* const path : {&source, &entry.destination})
    {
        if (path->empty() || path->isRoot())
            return recordFailure(path->value(), Error{.type = ErrorType::InvalidPath, .extraInfo = path->value()});
    }

    auto information = lookup_.find(fileSystem, source);
    if (!information)
        return recordFailure(
            source.value(),
            RemoteIo::isMissing(information.error())
                ? Error{.type = ErrorType::FileNotFound}
                : remoteErrorOf(ErrorType::FileStatFailed, std::move(information).error())
        );

    const auto canonicalSource = canonicalPath(fileSystem, source);
    if (!canonicalSource)
        return recordFailure(source.value(), canonicalSource.error());
    const auto canonicalDestination = canonicalPath(fileSystem, entry.destination);
    if (!canonicalDestination)
        return recordFailure(entry.destination.value(), canonicalDestination.error());

    if (options_.move)
    {
        if (auto refusal = refusalToMove(fileSystem, source, *canonicalSource))
            return recordFailure(source.value(), *std::move(refusal));
        if (*canonicalSource == *canonicalDestination)
        {
            ++entriesTotal_;
            ++entriesDone_;
            return;
        }
    }

    auto tree = Tree{.source = source, .destination = entry.destination, .mayOverwrite = entry.mayOverwrite};
    // Told apart by case alone it may be one item or two, a move must not find out by losing it.
    if (!options_.move && isSame(*canonicalSource, *canonicalDestination))
    {
        auto duplicate = freeDuplicate(fileSystem, source, information->isDirectory(), 1);
        if (!duplicate)
            return recordFailure(source.value(), std::move(duplicate).error());
        tree.destination = std::move(duplicate->path);
        tree.duplicateNumber = duplicate->number;
        tree.mayOverwrite = false;
    }
    else if (information->isDirectory() && isSameOrBelow(*canonicalDestination, *canonicalSource))
        return recordFailure(source.value(), Error{.type = ErrorType::CopyIntoItself});
    // Merged with the directory it lies in, a copy would replace its own files. What is moved up leaves its place.
    else if (
        isSameOrBelow(*canonicalSource, *canonicalDestination) &&
        (!options_.move || !information->isDirectory() ||
            containsItsOwnPlace(fileSystem, *canonicalSource, *canonicalDestination))
    )
        return recordFailure(
            source.value(),
            Error{.type = ErrorType::CopyIntoItself, .extraInfo = "the destination is a directory it lies in"}
        );

    if (!tree.duplicateNumber)
    {
        const auto key = lookalikeKey(canonicalDestination->view());
        const auto [first, last] = places_.equal_range(key);
        for (auto const& earlier : std::ranges::subrange(first, last) | std::views::values)
        {
            if (auto distinct = requireTwoPlaces(fileSystem, earlier, *canonicalDestination); !distinct)
                return recordFailure(source.value(), std::move(distinct).error());
        }
        places_.emplace(key, *canonicalDestination);
    }

    if (information->isDirectory())
    {
        const auto renamed = options_.move ? renameDirectory(fileSystem, source, entry.destination, entry.mayOverwrite)
                                           : std::expected<bool, Error>{false};
        if (!renamed)
            return recordFailure(source.value(), renamed.error());
        if (*renamed)
        {
            ++entriesTotal_;
            ++entriesDone_;
            return;
        }
        unscanned_.push_back(trees_.size());
    }
    information->parent.reset();
    tree.entries.push_back(*std::move(information));
    trees_.push_back(std::move(tree));
}

std::optional<RemoteCopyOperation::Error> RemoteCopyOperation::refusalToMove(
    RemoteIo::IRemoteFileSystem& fileSystem,
    Paths::RemotePath const& source,
    Paths::RemotePath const& canonicalSource
)
{
    if (!home_)
    {
        home_ = fileSystem.inStrand(RemoteIo::CanonicalHomeDirectory{});
        if (!*home_)
            Log::warn(
                "RemoteCopyOperation: The home directory is unknown and not protected: {}", home_->error().toString()
            );
    }
    if (!*home_)
    {
        auto error = remoteErrorOf(ErrorType::SftpError, home_->error());
        if (concernsEveryItem(error))
            return error;
    }
    const auto home = *home_ ? std::optional{**home_} : std::nullopt;
    for (auto const* const path : {&source, &canonicalSource})
    {
        if (const auto refusal = RemoteDeleteGuardDetail::refusalByText(*path, home))
            return Error{.type = ErrorType::InvalidPath, .extraInfo = refusal->toString()};
    }
    return std::nullopt;
}

std::expected<bool, RemoteCopyOperation::Error> RemoteCopyOperation::renameDirectory(
    RemoteIo::IRemoteFileSystem& fileSystem,
    Paths::RemotePath const& source,
    Paths::RemotePath const& destination,
    bool mayMerge
)
{
    const auto existing = fileSystem.inStrand(RemoteIo::Lstat{.path = destination});
    if (existing && !mayMerge)
        return std::unexpected(Error{.type = ErrorType::FileExists});
    if (existing && !existing->isDirectory())
        return std::unexpected(cannotReplaceError());
    if (existing)
        return false;
    if (!RemoteIo::isMissing(existing.error()))
        return std::unexpected(remoteErrorOf(ErrorType::FileStatFailed, existing.error()));
    if (auto renamed = fileSystem.inStrand(RemoteIo::Rename{.source = source, .destination = destination}); !renamed)
        return notRenamed(fileSystem, std::move(renamed).error());
    return true;
}

std::expected<bool, RemoteCopyOperation::Error>
RemoteCopyOperation::renameItem(RemoteIo::IRemoteFileSystem& fileSystem, Item const& item)
{
    if (!item.mayReplace)
        return renameToFreePlace(fileSystem, item);
    // Only a link can lose what it replaces, any other goes without the lookup.
    if (item.type == SharedData::FileType::Symlink)
    {
        const auto existing = fileSystem.inStrand(RemoteIo::Lstat{.path = item.destination});
        if (!existing && !RemoteIo::isMissing(existing.error()))
            return std::unexpected(remoteErrorOf(ErrorType::FileStatFailed, existing.error()));
        if (existing)
        {
            const auto target = fileSystem.inStrand(RemoteIo::ReadLink{.path = item.source});
            if (!target)
                return std::unexpected(remoteErrorOf(ErrorType::SftpError, target.error()));
            if (auto refusal = refusalToReplace(fileSystem, item, *target, *existing))
                return std::unexpected(*std::move(refusal));
        }
    }
    const auto renamed = RemoteIo::renameReplaceInStrand(
        fileSystem, item.source, item.destination, Persistence::asideFileSuffix(options_.temporarySuffix)
    );
    if (renamed)
        return true;
    if (const auto existing = fileSystem.inStrand(RemoteIo::Lstat{.path = item.destination});
        existing && existing->isDirectory())
        return std::unexpected(cannotReplaceError());
    return notRenamed(fileSystem, renamed.error());
}

std::expected<bool, RemoteCopyOperation::Error>
RemoteCopyOperation::renameToFreePlace(RemoteIo::IRemoteFileSystem& fileSystem, Item const& item)
{
    const auto renamed = RemoteIo::renameNoReplaceInStrand(fileSystem, item.source, item.destination, item.type);
    if (!renamed && renamed.error().kind == RemoteIo::RemoteErrorKind::AlreadyExists)
        return std::unexpected(Error{.type = ErrorType::FileExists});
    if (!renamed)
        return notRenamed(fileSystem, renamed.error());
    if (item.type != SharedData::FileType::Regular || !fileSystem.capabilities().hardLinks)
        return true;
    // It was linked to its new place, and that does not tell when its old name could not be removed.
    const auto left = fileSystem.inStrand(RemoteIo::Lstat{.path = item.source});
    if (left)
        return std::unexpected(
            Error{.type = ErrorType::DeleteFailed, .extraInfo = "it is at its destination as well now"}
        );
    if (!RemoteIo::isMissing(left.error()))
        return std::unexpected(remoteErrorOf(ErrorType::FileStatFailed, left.error()));
    return true;
}

std::expected<Paths::RemotePath, RemoteCopyOperation::Error>
RemoteCopyOperation::canonicalPath(RemoteIo::IRemoteFileSystem& fileSystem, Paths::RemotePath const& path)
{
    if (!fileSystem.capabilities().canonicalPath)
        return path;
    const auto parent = *path.parent();
    auto known = canonicalDirectories_.find(parent.value());
    if (known == canonicalDirectories_.end())
    {
        auto resolved = fileSystem.inStrand(RemoteIo::CanonicalPath{.path = parent}) >>= gimo::or_map_error(
            [](RemoteIo::RemoteError error)
            {
                return remoteErrorOf(ErrorType::SftpError, std::move(error));
            }
        );
        known = canonicalDirectories_.emplace(parent.value(), std::move(resolved)).first;
    }
    return known->second >>=
        gimo::and_map(
            [&path](Paths::RemotePath const& directory)
            {
                return directory / *path.filename();
            }
        );
}

std::expected<RemoteCopyOperation::Duplicate, RemoteCopyOperation::Error> RemoteCopyOperation::freeDuplicate(
    RemoteIo::IRemoteFileSystem& fileSystem,
    Paths::RemotePath const& source,
    bool isDirectory,
    int firstNumber
)
{
    constexpr int lastNumber = 1000;
    const auto parent = *source.parent();
    const auto name = *source.filename();
    for (int number = firstNumber; number <= lastNumber; ++number)
    {
        const auto segment = Paths::PathSegment::make(duplicateName(name.view(), isDirectory, number));
        if (!segment)
            break;
        auto candidate = parent / *segment;
        auto isFree = lookup_.isFree(fileSystem, candidate);
        if (!isFree)
            return std::unexpected(remoteErrorOf(ErrorType::FileStatFailed, std::move(isFree).error()));
        if (*isFree)
            return Duplicate{.path = std::move(candidate), .number = number};
    }
    return std::unexpected(Error{.type = ErrorType::FileExists, .extraInfo = "no free name is left"});
}

void RemoteCopyOperation::scanTrees()
{
    const auto takeScanned = [this]() -> Tree&
    {
        auto& tree = trees_[unscanned_.front()];
        unscanned_.pop_front();
        return tree;
    };
    scanPhase_ = std::make_unique<ScanPhase<ScanOperation>>(
        [this, takeScanned](ScanOperation& scan)
        {
            auto& tree = takeScanned();
            bytesTotal_ += scan.totalBytes();
            for (auto const& path : scan.rejectedPaths())
                tree.unread.emplace_back(path, Error{.type = ErrorType::InvalidName});
            for (auto const& [path, error] : scan.unlistedDirectories())
                tree.unread.emplace_back(path.value(), error);
            auto entries = scan.ejectEntries();
            entries.front() = std::move(tree.entries.front());
            tree.entries = std::move(entries);
            entriesTotal_ += tree.entries.size();
        },
        [this, takeScanned](ScanOperation& scan, Error const& error)
        {
            takeScanned().entries.clear();
            ++entriesTotal_;
            recordFailure(scan.remotePath().value(), error);
        }
    );
    for (const auto treeIndex : unscanned_)
    {
        scanPhase_->addRoot(
            std::make_unique<ScanOperation>(
                fileSystem_,
                ScanOperation::ScanOperationOptions{
                    .progressCallback =
                        [this](std::uint64_t bytes, std::uint64_t, std::uint64_t scanned)
                    {
                        reportScanProgress(bytesTotal_ + bytes, entriesTotal_ + scanned);
                    },
                    .remotePath = trees_[treeIndex].source,
                    .futureTimeout = std::chrono::ceil<std::chrono::seconds>(options_.futureTimeout),
                    .resolveLinks = false,
                    .skipUnreadable = true,
                }
            )
        );
    }
}

void RemoteCopyOperation::finishPreparing()
{
    for (auto& tree : trees_)
    {
        tree.outcomes.resize(tree.entries.size());
        std::unordered_map<std::string, std::vector<std::size_t>> sameNames{};
        for (std::size_t index = 1u; index < tree.entries.size(); ++index)
        {
            auto const& entry = tree.entries[index];
            auto& same = sameNames[fmt::format("{}/{}", entry.parent.value_or(0u), lookalikeKey(entry.name))];
            if (!same.empty())
                tree.lookalikes.emplace(index, same);
            same.push_back(index);
        }
        // The scan counted the others.
        if (tree.entries.size() != 1u || tree.entries.front().isDirectory())
            continue;
        ++entriesTotal_;
        if (tree.entries.front().isRegularFile())
            bytesTotal_ += tree.entries.front().size;
    }
    options_.scanProgress(bytesTotal_, entriesTotal_);
    entryIndex_ = 0u;
    phase_ = Phase::Copy;
}

bool RemoteCopyOperation::startedAll() const
{
    return treeIndex_ == trees_.size();
}

bool RemoteCopyOperation::collectFinished(
    RemoteIo::IRemoteFileSystem& fileSystem,
    std::chrono::steady_clock::time_point deadline
)
{
    const auto takeSettled = [this]()
    {
        return takeFirst(
            copying_,
            [](Item const& item)
            {
                return item.context->settled();
            }
        );
    };
    bool finishedAny = false;
    for (auto item = takeSettled(); item; item = isTimeLeft(deadline) ? takeSettled() : std::nullopt)
    {
        finishItem(fileSystem, *std::move(item));
        finishedAny = true;
    }
    return finishedAny;
}

void RemoteCopyOperation::finishItem(RemoteIo::IRemoteFileSystem& fileSystem, Item item)
{
    if (item.context->outcome() == Outcome::Completed)
    {
        const auto moved = item.movedHere ? moveIntoPlace(fileSystem, item) : std::expected<void, Error>{};
        if (moved)
            return arrive(fileSystem, item);
        return failItem(fileSystem, std::move(item), moved.error());
    }
    auto error = copyErrorOf(*item.context);
    if (!item.context->begun() && item.attempts < maximumAttempts && !concernsEveryItem(error))
        return startFile(fileSystem, std::move(item));
    failItem(fileSystem, std::move(item), std::move(error));
}

bool RemoteCopyOperation::startAwaited(
    RemoteIo::IRemoteFileSystem& fileSystem,
    std::chrono::steady_clock::time_point deadline
)
{
    const auto takeDue = [this]()
    {
        return takeFirst(
            waiting_,
            [](Item const& item)
            {
                return item.turn->hasCome();
            }
        );
    };
    bool startedAny = false;
    for (auto item = takeDue(); item; item = isTimeLeft(deadline) ? takeDue() : std::nullopt)
    {
        start(fileSystem, *std::move(item));
        startedAny = true;
    }
    return startedAny;
}

bool RemoteCopyOperation::startNext(
    RemoteIo::IRemoteFileSystem& fileSystem,
    std::chrono::steady_clock::time_point deadline
)
{
    bool startedAny = false;
    while (!startedAll() && copying_.size() < maximumCopiesGiven && !fatalError_)
    {
        auto& tree = trees_[treeIndex_];
        if (entryIndex_ == tree.entries.size())
        {
            // The scan did not count them, nor what is in them.
            entriesTotal_ += tree.unread.size();
            for (auto const& [path, error] : tree.unread)
                recordFailure(path, error);
            // Its entries may be many.
            if (!options_.move)
                tree = {};
            ++treeIndex_;
            entryIndex_ = 0u;
            continue;
        }
        copyEntry(fileSystem, tree, entryIndex_++);
        ++entriesSeen_;
        startedAny = true;
        if (std::chrono::steady_clock::now() >= deadline)
            break;
    }
    return startedAny;
}

void RemoteCopyOperation::copyEntry(RemoteIo::IRemoteFileSystem& fileSystem, Tree& tree, std::size_t index)
{
    auto const& entry = tree.entries[index];
    const auto parentState = entry.parent ? tree.outcomes[*entry.parent].state : EntryState::Merged;
    if (entry.parent)
        tree.outcomes[*entry.parent].isEmpty = false;
    if (parentState == EntryState::Unavailable)
    {
        // The failure of the directory stands for everything in it.
        tree.outcomes[index].state = EntryState::Unavailable;
        return;
    }
    if (parentState == EntryState::Moved)
    {
        tree.outcomes[index].state = EntryState::Moved;
        ++entriesDone_;
        bytesDone_ += entry.isRegularFile() ? entry.size : 0u;
        return;
    }

    const auto relative = SharedData::relativePath(tree.entries, entry);
    if (!relative)
        return recordFailure(tree.source.value(), Error{.type = ErrorType::InvalidName, .extraInfo = entry.name});
    auto source = tree.source / *relative;
    if (auto distinct = requirePlaceOfItsOwn(fileSystem, tree, index); !distinct)
    {
        tree.outcomes[index].state = EntryState::Unavailable;
        return recordFailure(source.value(), std::move(distinct).error());
    }
    auto destination = tree.destination / *relative;
    // Nothing can be in a directory that did not exist before.
    const bool mayReplace = tree.mayOverwrite && parentState == EntryState::Merged;

    switch (entry.type)
    {
        case SharedData::FileType::Directory:
            return copyDirectory(fileSystem, tree, index, source, std::move(destination));
        default:
        {
            const bool isSpecial = !entry.isRegularFile() && !entry.isSymlink();
            if (isSpecial && !options_.move)
                return recordFailure(source.value(), cannotCopyError());
            return lineUp(
                fileSystem,
                Item{
                    .treeIndex = treeIndex_,
                    .entryIndex = index,
                    .source = std::move(source),
                    .destination = std::move(destination),
                    .number = entriesSeen_,
                    .type = entry.type,
                    .mayReplace = mayReplace,
                    .size = entry.isRegularFile() ? entry.size : 0u,
                    .permissions = entry.permissions,
                    .modificationTime = entry.mtime,
                    .duplicateNumber = tree.duplicateNumber,
                }
            );
        }
    }
}

void RemoteCopyOperation::copyDirectory(
    RemoteIo::IRemoteFileSystem& fileSystem,
    Tree& tree,
    std::size_t index,
    Paths::RemotePath const& source,
    Paths::RemotePath destination
)
{
    using std::filesystem::perms;

    auto const& entry = tree.entries[index];
    const bool isRoot = !entry.parent;
    const auto handsOnGroup = [&fileSystem](Paths::RemotePath const& directory)
    {
        const auto information = fileSystem.inStrand(RemoteIo::Stat{.path = directory});
        const auto permissions = information ? knownPermissions(information->permissions) : std::nullopt;
        return (permissions.value_or(perms::none) & perms::set_gid) != perms::none;
    };
    const auto parent = isRoot
        ? EntryOutcome{.state = EntryState::Merged, .handsOnGroup = handsOnGroup(*destination.parent())}
        : tree.outcomes[*entry.parent];
    const bool mayMerge = tree.mayOverwrite && parent.state == EntryState::Merged;

    // The entry itself was tried before the scan.
    if (options_.move && !isRoot && !parent.isElsewhere)
    {
        const auto renamed = renameDirectory(fileSystem, source, destination, mayMerge);
        if (!renamed)
        {
            tree.outcomes[index].state = EntryState::Unavailable;
            return recordFailure(source.value(), renamed.error());
        }
        if (*renamed)
        {
            ++entriesDone_;
            tree.outcomes[index].state = EntryState::Moved;
            std::erase_if(
                tree.unread,
                [&source](auto const& unread)
                {
                    return unread.first == source.value() || unread.first.starts_with(source.value() + "/");
                }
            );
            return;
        }
    }

    auto created = createDirectory(fileSystem, destination, entry.permissions, mayMerge, parent.handsOnGroup);
    while (!created && created.error().type == ErrorType::FileExists && isRoot && tree.duplicateNumber)
    {
        auto next = freeDuplicate(fileSystem, tree.source, true, *tree.duplicateNumber + 1);
        if (!next)
        {
            created = std::unexpected(std::move(next).error());
            break;
        }
        tree.duplicateNumber = next->number;
        tree.destination = std::move(next->path);
        created = createDirectory(fileSystem, tree.destination, entry.permissions, mayMerge, parent.handsOnGroup);
    }
    if (created)
    {
        ++entriesDone_;
        if (created->state == EntryState::Merged)
            ++entriesMerged_;
        tree.outcomes[index] = *created;
        // It was created because it could not be renamed.
        tree.outcomes[index].isElsewhere = created->state == EntryState::Created;
        // Only the root has a name to choose.
        if (isRoot)
            tree.duplicateNumber.reset();
        return;
    }
    tree.outcomes[index].state = EntryState::Unavailable;
    recordFailure(source.value(), std::move(created).error());
}

std::expected<RemoteCopyOperation::EntryOutcome, RemoteCopyOperation::Error> RemoteCopyOperation::createDirectory(
    RemoteIo::IRemoteFileSystem& fileSystem,
    Paths::RemotePath const& destination,
    std::filesystem::perms permissions,
    bool mayMerge,
    bool inheritsGroup
)
{
    using std::filesystem::perms;

    const auto known = knownPermissions(permissions);
    auto created = fileSystem.inStrand(
        RemoteIo::CreateNewDirectory{
            .path = destination,
            .permissions = (known.value_or(perms::none) & perms::all) | perms::owner_all,
        }
    );
    if (created)
    {
        // The server set the bit, the permissions of the source would take it away again.
        if (known)
            createdDirectories_.emplace_back(destination, *known | (inheritsGroup ? perms::set_gid : perms::none));
        return EntryOutcome{.state = EntryState::Created, .handsOnGroup = inheritsGroup};
    }
    const auto existing = fileSystem.inStrand(RemoteIo::Lstat{.path = destination});
    if (!existing)
        return std::unexpected(remoteErrorOf(ErrorType::CannotCreateDirectory, std::move(created).error()));
    if (!mayMerge)
        return std::unexpected(Error{.type = ErrorType::FileExists});
    if (!existing->isDirectory())
        return std::unexpected(cannotReplaceError());
    const auto existingPermissions = knownPermissions(existing->permissions).value_or(perms::none);
    return EntryOutcome{
        .state = EntryState::Merged,
        .handsOnGroup = (existingPermissions & perms::set_gid) != perms::none,
    };
}

std::expected<Paths::PathSegment, RemoteCopyOperation::Error>
RemoteCopyOperation::markerName(std::string_view inner, std::uint64_t number) const
{
    return Paths::PathSegment::make(
               fmt::format(
                   "{}{}-{}{}{}", SharedData::temporaryCopyMark, token_, number, options_.temporarySuffix, inner
               )
           ) >>=
        gimo::or_map_error(
            [](Paths::PathError const& error)
            {
                return Error{.type = ErrorType::InvalidName, .extraInfo = error.toString()};
            }
        );
}

Paths::PathSegment RemoteCopyOperation::temporaryName()
{
    // Without the name of the file, which may be as long as a name can be.
    return markerName({}, ++temporaryNames_).value();
}

void RemoteCopyOperation::lineUp(RemoteIo::IRemoteFileSystem& fileSystem, Item item)
{
    item.temporary = *item.destination.parent() / temporaryName();
    if (auto const& line = fileLine(); line.files)
    {
        item.turn = line.files->queue({
            .destination = {.server = line.server, .path = item.destination.value()},
            .partialFile = item.temporary.value(),
            .source = {.server = line.server, .path = item.source.value()},
        });
        item.turn->lineUp(wake_);
        if (!item.turn->hasCome())
            return item.duplicateNumber ? copyUnderNextName(fileSystem, std::move(item))
                                        : waiting_.push_back(std::move(item));
    }
    start(fileSystem, std::move(item));
}

void RemoteCopyOperation::start(RemoteIo::IRemoteFileSystem& fileSystem, Item item)
{
    if (options_.move)
    {
        auto& tree = trees_[item.treeIndex];
        const auto parent = tree.entries[item.entryIndex].parent;
        if (!parent || !tree.outcomes[*parent].isElsewhere)
        {
            const auto renamed = renameItem(fileSystem, item);
            if (!renamed)
                return failItem(fileSystem, std::move(item), renamed.error());
            if (*renamed)
                return arrive(fileSystem, item, EntryState::Moved);
            // The others next to it need not try.
            if (parent)
                tree.outcomes[*parent].isElsewhere = true;
        }
        if (item.type != SharedData::FileType::Regular && item.type != SharedData::FileType::Symlink)
            return failItem(fileSystem, std::move(item), cannotCopyError());
    }
    if (item.type != SharedData::FileType::Symlink)
        return startFile(fileSystem, std::move(item));
    if (auto copied = copyLink(fileSystem, item); !copied)
        return failItem(fileSystem, std::move(item), std::move(copied).error());
    arrive(fileSystem, item);
}

void RemoteCopyOperation::failItem(RemoteIo::IRemoteFileSystem& fileSystem, Item item, Error error)
{
    if (item.duplicateNumber && error.type == ErrorType::FileExists)
        return copyUnderNextName(fileSystem, std::move(item));
    if (concernsEveryItem(error))
        cutOff_.push_back(std::move(item.temporary));
    recordFailure(item.source.value(), std::move(error));
}

void RemoteCopyOperation::copyUnderNextName(RemoteIo::IRemoteFileSystem& fileSystem, Item item)
{
    auto next = freeDuplicate(fileSystem, item.source, false, *item.duplicateNumber + 1);
    if (!next)
        return recordFailure(item.source.value(), std::move(next).error());
    item.destination = std::move(next->path);
    item.duplicateNumber = next->number;
    item.attempts = 0;
    lineUp(fileSystem, std::move(item));
}

void RemoteCopyOperation::startFile(RemoteIo::IRemoteFileSystem& fileSystem, Item item)
{
    using std::filesystem::perms;

    ++item.attempts;
    item.movedHere =
        item.mayReplace && fileSystem.capabilities().renameSemantics != RemoteIo::RenameSemantics::Replaces;
    auto operation = RemoteIo::CopyRemoteFile{.source = item.source, .destination = item.temporary};
    // Without the bits that let a program run as its owner, who is another one for the copy.
    if (const auto known = knownPermissions(item.permissions))
        operation.permissions = *known & perms::all;
    if (item.modificationTime != 0u)
        operation.modificationTime = std::chrono::system_clock::time_point{std::chrono::seconds{item.modificationTime}};
    if (!item.movedHere)
        operation.finalPlace = {.path = item.destination, .mayReplace = item.mayReplace};

    auto context = fileSystem.inStrand(std::move(operation));
    if (!context)
        return recordFailure(item.source.value(), remoteErrorOf(ErrorType::SftpError, std::move(context).error()));
    item.context = *std::move(context);
    // The temporary file is one of its own, so a partial file that waits here stays good. The turn lasts as long as the
    // server works for the copy, also after a cancel, when nobody else is left to look after the copy.
    item.context->observe(
        [wake = wake_,
            turn = item.turn,
            fileSystem = fileSystem_,
            weakContext = std::weak_ptr{item.context},
            destination = item.destination,
            temporary = item.temporary,
            size = item.size,
            lateArrivals = lateArrivals_,
            isHandled = std::make_shared<std::atomic_bool>(false)]()
        {
            const auto context = weakContext.lock();
            if (context && context->settled() && !isHandled->exchange(true))
            {
                if (context->leftBehind())
                    removeLater(fileSystem, turn, temporary);
                if (context->arrived() && context->outcome() == Outcome::Canceled)
                {
                    lateArrivals->add(size);
                    tellArrived(fileSystem, turn, destination);
                }
            }
            if (wake)
                wake();
        }
    );
    if (paused_)
        item.context->pause(true);
    copying_.push_back(std::move(item));
}

std::expected<void, RemoteCopyOperation::Error>
RemoteCopyOperation::copyLink(RemoteIo::IRemoteFileSystem& fileSystem, Item const& item)
{
    const auto target = fileSystem.inStrand(RemoteIo::ReadLink{.path = item.source});
    if (!target)
        return std::unexpected(remoteErrorOf(ErrorType::SftpError, target.error()));
    const auto create = [&fileSystem, &target](Paths::RemotePath const& path)
    {
        return fileSystem.inStrand(RemoteIo::CreateSymLink{.target = *target, .linkPath = path}) >>=
            gimo::or_map_error(
                [](RemoteIo::RemoteError error)
                {
                    return remoteErrorOf(ErrorType::CannotCreateSymlink, std::move(error));
                }
            );
    };

    const auto created = create(item.destination);
    if (created)
        return {};
    const auto existing = fileSystem.inStrand(RemoteIo::Lstat{.path = item.destination});
    if (!existing)
        return created;
    if (!item.mayReplace)
        return std::unexpected(Error{.type = ErrorType::FileExists});
    if (auto refusal = refusalToReplace(fileSystem, item, *target, *existing))
        return std::unexpected(*std::move(refusal));
    return create(item.temporary) >>=
        gimo::and_then(
            [this, &fileSystem, &item]()
            {
                return moveIntoPlace(fileSystem, item);
            }
        );
}

std::optional<RemoteCopyOperation::Error> RemoteCopyOperation::refusalToReplace(
    RemoteIo::IRemoteFileSystem& fileSystem,
    Item const& item,
    std::string const& target,
    RemoteIo::FileInformation const& existing
)
{
    if (existing.isDirectory())
        return cannotReplaceError();
    if (!leadsToDestination(fileSystem, item, target, existing))
        return std::nullopt;
    return Error{
        .type = ErrorType::OperationNotPossibleOnFileType,
        .extraInfo = "the link leads to the file it would replace",
    };
}

bool RemoteCopyOperation::leadsToDestination(
    RemoteIo::IRemoteFileSystem& fileSystem,
    Item const& item,
    std::string const& target,
    RemoteIo::FileInformation const& existing
)
{
    const auto replaced = canonicalPath(fileSystem, item.destination);
    // From the place of the copy a relative link may lead elsewhere.
    for (auto const& link : {item.source, item.destination})
    {
        if (replaced && leadsThrough(fileSystem, link, target, *replaced))
            return true;
    }
    // Two links to the same file may replace each other. Any other file is lost when the link gets there in the end.
    if (existing.isSymlink())
        return false;
    const auto end = fileSystem.inStrand(RemoteIo::CanonicalPath{.path = item.source});
    const auto destination = fileSystem.inStrand(RemoteIo::CanonicalPath{.path = item.destination});
    return end && destination && isSame(*end, *destination);
}

std::expected<void, RemoteCopyOperation::Error>
RemoteCopyOperation::moveIntoPlace(RemoteIo::IRemoteFileSystem& fileSystem, Item const& item)
{
    return RemoteIo::renameReplaceInStrand(
               fileSystem, item.temporary, item.destination, Persistence::asideFileSuffix(options_.temporarySuffix)
           ) >>=
        gimo::or_map_error(
            [&fileSystem, &item](RemoteIo::RemoteError error)
            {
                std::ignore = fileSystem.inStrand(RemoteIo::RemoveFile{.path = item.temporary});
                return remoteMoveError(std::move(error));
            }
        );
}

void RemoteCopyOperation::arrive(RemoteIo::IRemoteFileSystem& fileSystem, Item const& item, EntryState state)
{
    // A copy is done with its tree already.
    if (options_.move)
        trees_[item.treeIndex].outcomes[item.entryIndex].state = state;
    ++entriesDone_;
    bytesDone_ += item.size;
    if (item.turn && !item.turn->leaveUnnoticed())
        item.turn->arrived(ComparedStateCheck::knownRemoteStateInStrand(fileSystem, item.destination));
}

bool RemoteCopyOperation::setDirectoryPermissions(
    RemoteIo::IRemoteFileSystem& fileSystem,
    std::chrono::steady_clock::time_point deadline
)
{
    while (!createdDirectories_.empty())
    {
        const auto [path, permissions] = std::move(createdDirectories_.back());
        createdDirectories_.pop_back();
        const auto set = fileSystem.inStrand(RemoteIo::SetPermissions{.path = path, .permissions = permissions});
        if (!set)
            Log::warn(
                "RemoteCopyOperation: Cannot set the permissions of '{}': {}", path.value(), set.error().toString()
            );
        if (std::chrono::steady_clock::now() >= deadline)
            break;
    }
    return createdDirectories_.empty();
}

void RemoteCopyOperation::beginRemoving(std::size_t treeIndex)
{
    treeIndex_ = treeIndex;
    if (treeIndex_ >= trees_.size())
        return;
    auto& tree = trees_[treeIndex_];
    entryIndex_ = tree.entries.size();
    tree.isComplete = tree.unread.empty() &&
        std::ranges::none_of(
            tree.outcomes,
            [](EntryOutcome const& outcome)
            {
                return outcome.state == EntryState::Pending || outcome.state == EntryState::Unavailable;
            }
        );
}

bool RemoteCopyOperation::removeSources(
    RemoteIo::IRemoteFileSystem& fileSystem,
    std::chrono::steady_clock::time_point deadline
)
{
    while (treeIndex_ < trees_.size() && !fatalError_)
    {
        if (entryIndex_ == 0u)
        {
            trees_[treeIndex_] = {};
            beginRemoving(treeIndex_ + 1u);
            continue;
        }
        removeSource(fileSystem, trees_[treeIndex_], --entryIndex_);
        if (!isTimeLeft(deadline))
            break;
    }
    return treeIndex_ == trees_.size();
}

void RemoteCopyOperation::removeSource(RemoteIo::IRemoteFileSystem& fileSystem, Tree& tree, std::size_t index)
{
    auto const& entry = tree.entries[index];
    auto const& outcome = tree.outcomes[index];
    if (outcome.state == EntryState::Moved)
        return;
    const auto relative = SharedData::relativePath(tree.entries, entry);
    // Even of an entry that failed in part a directory is done with whose content was renamed.
    if (relative && !outcome.keepsContent && (tree.isComplete || outcome.state == EntryState::Merged))
    {
        const auto source = tree.source / *relative;
        const auto destination = tree.destination / *relative;
        if (outcome.state == EntryState::Created)
        {
            if (const auto copy = lookup_.find(fileSystem, destination))
                keepOwner(fileSystem, entry, *copy, source, destination);
        }
        const auto removed = entry.isDirectory() ? removeDirectory(fileSystem, outcome, source, destination)
                                                 : removeCopied(fileSystem, tree, index, source, destination);
        if (removed)
            return;
        // Why something in it stays is listed already.
        if (tree.isComplete || concernsEveryItem(removed.error()))
        {
            ++sourcesLeft_;
            recordFailure(source.value(), removed.error());
        }
    }
    if (entry.parent)
        tree.outcomes[*entry.parent].keepsContent = true;
}

std::expected<void, RemoteCopyOperation::Error> RemoteCopyOperation::removeDirectory(
    RemoteIo::IRemoteFileSystem& fileSystem,
    EntryOutcome const& outcome,
    Paths::RemotePath const& source,
    Paths::RemotePath const& destination
)
{
    // Of any other what was in it told.
    const bool mayBeItsDestination = outcome.state == EntryState::Merged && outcome.isEmpty;
    return (mayBeItsDestination ? requireTwoDirectories(fileSystem, source, destination)
                                : std::expected<void, Error>{}) >>=
        gimo::and_then(
            [&fileSystem, &source]()
            {
                return removedOrGone(fileSystem.inStrand(RemoteIo::RemoveEmptyDirectory{.path = source}));
            }
        );
}

std::expected<void, RemoteCopyOperation::Error> RemoteCopyOperation::removeCopied(
    RemoteIo::IRemoteFileSystem& fileSystem,
    Tree& tree,
    std::size_t index,
    Paths::RemotePath const& source,
    Paths::RemotePath const& destination
)
{
    auto const& entry = tree.entries[index];
    const auto copy = lookup_.find(fileSystem, destination);
    if (!copy)
        return std::unexpected(remoteErrorOf(ErrorType::FileStatFailed, copy.error()));
    // Another transfer may have replaced the copy since, or the source changed before it was copied.
    if (copy->type != entry.type || (entry.isRegularFile() && copy->size != entry.size))
        return std::unexpected(
            Error{.type = ErrorType::ChangedSinceCompare, .extraInfo = "it or its copy changed while it was moved"}
        );

    // In a new directory nothing was replaced.
    if (tree.mayOverwrite && (!entry.parent || tree.outcomes[*entry.parent].state == EntryState::Merged))
    {
        auto& known = tree.outcomes[entry.parent.value_or(index)].isNotItsDestination;
        if (!known)
            known = requireTwoDirectories(fileSystem, *source.parent(), *destination.parent());
        if (!*known)
            return *known;
    }
    keepOwner(fileSystem, entry, *copy, source, destination);
    // Asked now, others may write to it as long as it is there.
    const auto current = fileSystem.inStrand(RemoteIo::Lstat{.path = source});
    if (!current)
        return removedOrGone(std::unexpected(current.error()));
    if (current->type != entry.type || current->size != entry.size || current->mtime != entry.mtime)
        return std::unexpected(
            Error{.type = ErrorType::ChangedSinceCompare, .extraInfo = "it changed while it was moved"}
        );
    return removedOrGone(fileSystem.inStrand(RemoteIo::RemoveFile{.path = source}));
}

void RemoteCopyOperation::keepOwner(
    RemoteIo::IRemoteFileSystem& fileSystem,
    SharedData::DirectoryEntry const& entry,
    SharedData::DirectoryEntry const& copy,
    Paths::RemotePath const& source,
    Paths::RemotePath const& destination
)
{
    const auto owner = std::pair{entry.uid, entry.gid};
    // The server would give the file a link leads to away.
    if (entry.isSymlink() || owner == std::pair{copy.uid, copy.gid} || refusedOwners_.contains(owner))
        return;
    const auto kept = fileSystem.inStrand(RemoteIo::CopyOwner{.source = source, .destination = destination});
    if (kept)
        return;
    refusedOwners_.insert(owner);
    Log::warn(
        "RemoteCopyOperation: Cannot keep the owner {} and group {} of '{}' and others: {}",
        entry.uid,
        entry.gid,
        destination.value(),
        kept.error().toString()
    );
}

std::expected<void, RemoteCopyOperation::Error> RemoteCopyOperation::requireTwoDirectories(
    RemoteIo::IRemoteFileSystem& fileSystem,
    Paths::RemotePath const& source,
    Paths::RemotePath const& destination
)
{
    const auto name = temporaryName();
    return showsUpAt(fileSystem, destination / name, source / name) >>=
        gimo::and_then(
            [](bool isSame) -> std::expected<void, Error>
            {
                if (!isSame)
                    return {};
                return std::unexpected(
                    Error{.type = ErrorType::CopyIntoItself, .extraInfo = "the destination is the item itself"}
                );
            }
        );
}

std::expected<void, RemoteCopyOperation::Error>
RemoteCopyOperation::requirePlaceOfItsOwn(RemoteIo::IRemoteFileSystem& fileSystem, Tree const& tree, std::size_t index)
{
    const auto lookalikes = tree.lookalikes.find(index);
    if (lookalikes == tree.lookalikes.end())
        return {};
    const auto destinationOf = [&tree](std::size_t of)
    {
        return SharedData::relativePath(tree.entries, tree.entries[of]) >>=
            gimo::and_map(
                [&tree](Paths::RelativePath const& relative)
                {
                    return tree.destination / relative;
                }
            );
    };
    const auto destination = destinationOf(index);
    for (const auto earlierIndex : lookalikes->second)
    {
        const auto earlier = destinationOf(earlierIndex);
        // One with an invalid name went nowhere.
        if (!earlier || !destination)
            continue;
        if (auto distinct = requireTwoPlaces(fileSystem, *earlier, *destination); !distinct)
            return distinct;
    }
    return {};
}

std::expected<void, RemoteCopyOperation::Error> RemoteCopyOperation::requireTwoPlaces(
    RemoteIo::IRemoteFileSystem& fileSystem,
    Paths::RemotePath const& earlier,
    Paths::RemotePath const& destination
)
{
    const auto number = ++temporaryNames_;
    const auto marker = markerName(earlier.filename()->view(), number);
    const auto other = markerName(destination.filename()->view(), number);
    if (!marker || !other)
        return std::unexpected(marker ? other.error() : marker.error());
    return showsUpAt(fileSystem, *earlier.parent() / *marker, *destination.parent() / *other) >>=
        gimo::or_else_error(
            [&](Error error) -> std::expected<bool, Error>
            {
                // Without the right to create something there only what exists already can be merged with.
                if (areBothListed(fileSystem, earlier, destination))
                    return false;
                return std::unexpected(std::move(error));
            }
        ) |
        gimo::and_then(
            [&earlier](bool isSame) -> std::expected<void, Error>
            {
                if (!isSame)
                    return {};
                return std::unexpected(
                    Error{
                        .type = ErrorType::FileExists,
                        .extraInfo = fmt::format("'{}' is the same place on this server", earlier.value()),
                    }
                );
            }
        );
}

bool RemoteCopyOperation::areBothListed(
    RemoteIo::IRemoteFileSystem& fileSystem,
    Paths::RemotePath const& path,
    Paths::RemotePath const& other
)
{
    if (path == other || path.parent() != other.parent())
        return false;
    const auto listed = fileSystem.inStrand(RemoteIo::ListDirectory{.path = *path.parent(), .resolveLinks = false});
    const auto isListed = [&listed](Paths::RemotePath const& wanted)
    {
        return std::ranges::contains(*listed, wanted.filename()->view(), &SharedData::DirectoryEntry::name);
    };
    return listed && isListed(path) && isListed(other);
}

std::expected<bool, RemoteCopyOperation::Error> RemoteCopyOperation::showsUpAt(
    RemoteIo::IRemoteFileSystem& fileSystem,
    Paths::RemotePath const& marker,
    Paths::RemotePath const& other
)
{
    const auto created = fileSystem.inStrand(
        RemoteIo::CreateNewDirectory{.path = marker, .permissions = std::filesystem::perms::owner_all}
    );
    if (!created)
        return std::unexpected(remoteErrorOf(ErrorType::CannotCreateDirectory, created.error()));
    const auto found = fileSystem.inStrand(RemoteIo::Lstat{.path = other});
    if (const auto removed = fileSystem.inStrand(RemoteIo::RemoveEmptyDirectory{.path = marker}); !removed)
        Log::warn("RemoteCopyOperation: Cannot remove '{}': {}", marker.value(), removed.error().toString());
    if (!found && !RemoteIo::isMissing(found.error()))
        return std::unexpected(remoteErrorOf(ErrorType::FileStatFailed, found.error()));
    return found.has_value();
}

std::expected<RemoteCopyOperation::WorkStatus, RemoteCopyOperation::Error> RemoteCopyOperation::finish()
{
    reportProgress(true);
    if (failureCount_ != 0u && entriesDone_ == entriesMerged_)
    {
        // Why one of the items themselves failed says more than what a scan found in them before.
        const auto ofItem = std::ranges::find_first_of(
            failedEntries_,
            options_.entries,
            [](std::string const& path, Paths::RemotePath const& source)
            {
                return path == source.value();
            },
            &std::pair<std::string, Error>::first,
            &SharedData::RemoteCopyEntry::source
        );
        auto const& [path, error] = ofItem == failedEntries_.end() ? failedEntries_.front() : *ofItem;
        const auto reason =
            error.type == ErrorType::CannotMoveWithoutCopy && error.extraInfo ? *error.extraInfo : error.toString();
        return enterErrorState<WorkStatus>(Error{
            .type = ErrorType::CopyFailed,
            .extraInfo = fmt::format("{}: {}", path, reason),
        });
    }
    state_ = OperationState::Completed;
    return WorkStatus::Complete;
}

void RemoteCopyOperation::recordFailure(std::string const& path, Error error)
{
    if (fatalError_)
        return;
    if (concernsEveryItem(error))
    {
        fatalError_ = std::move(error);
        return;
    }
    ++failureCount_;
    if (failedEntries_.size() >= maximumListedFailures)
        return;
    Log::error(Log::Toast::Skip, "RemoteCopyOperation: '{}' failed: {}", path, error.toString());
    failedEntries_.emplace_back(path, std::move(error));
    if (failedEntries_.size() == maximumListedFailures)
        Log::error(Log::Toast::Skip, "RemoteCopyOperation: Further failures are counted, not listed.");
}

bool RemoteCopyOperation::isProgressDue(bool final)
{
    const auto now = std::chrono::steady_clock::now();
    if (!final && now - lastProgress_ < options_.progressInterval)
        return false;
    lastProgress_ = now;
    return true;
}

void RemoteCopyOperation::reportScanProgress(std::uint64_t bytes, std::uint64_t entries)
{
    if (isProgressDue(false))
        options_.scanProgress(bytes, entries);
}

void RemoteCopyOperation::reportProgress(bool final)
{
    if (phase_ == Phase::Prepare || !isProgressDue(final))
        return;
    auto progress = currentProgress();
    progress.bytesPerSecond = rate_.sample(progress.bytesCurrent, std::chrono::steady_clock::now());
    options_.progress(std::move(progress));
}

SharedData::BulkProgress RemoteCopyOperation::currentProgress() const
{
    // The scan counts what is left of the others.
    const auto left = phase_ == Phase::Prepare ? options_.entries.size() - entryIndex_ : 0u;
    SharedData::BulkProgress progress{
        .operationId = {},
        .fileCurrentIndex = entriesDone_,
        .fileCount = std::max<std::uint64_t>(entriesTotal_ + left, entriesDone_),
        .bytesCurrent = bytesDone_,
        .bytesTotal = bytesTotal_,
        .bytesPerSecond = 0,
        .inFlight = {},
        .failedEntryIndices = {},
    };
    for (auto const& item : copying_)
    {
        const auto bytes = static_cast<std::uint64_t>(item.context->bytesTransferred());
        progress.bytesCurrent += bytes;
        // Most are small and done with their only piece.
        if (bytes != 0u && bytes < item.size)
            progress.inFlight.push_back({
                .file = item.destination.value(),
                .entryIndex = item.number,
                .bytes = bytes,
                .totalBytes = item.size,
            });
    }
    // A file may have grown since the scan.
    progress.bytesTotal = std::max(progress.bytesTotal, progress.bytesCurrent);
    return progress;
}

bool RemoteCopyOperation::waitsForFile() const
{
    return phase_ == Phase::Copy && !waiting_.empty() && copying_.empty() && startedAll() &&
        std::ranges::all_of(
            waiting_,
            [](Item const& item)
            {
                return item.turn->waits();
            }
        );
}

std::string RemoteCopyOperation::awaitedSource() const
{
    return waiting_.empty() ? std::string{} : waiting_.front().turn->currentSource();
}

void RemoteCopyOperation::pause(bool doPause)
{
    paused_ = doPause;
    if (!doPause)
        rate_.restart();
    for (auto const& item : copying_)
        item.context->pause(doPause);
}

std::expected<void, RemoteCopyOperation::Error> RemoteCopyOperation::cancel(bool adoptCancelState)
{
    if (scanPhase_)
        scanPhase_->cancel(adoptCancelState);

    const auto fileSystem = openSession(fileSystem_);
    // Only the processing thread touches the copies while it may still work on them.
    const auto cancelAndReport = [this, adoptCancelState, hasFailed = state_ == OperationState::Failed]()
    {
        cancelCopies(hasFailed);
        if (adoptCancelState)
            reportWhatArrived();
    };
    if (!copying_.empty() && fileSystem && !fileSystem->strand()->withinProcessingThread())
    {
        const auto isCanceled = std::make_shared<std::atomic_bool>(false);
        // Only wait, never get(): a strand that is closed hands back an exceptional future.
        auto canceled = fileSystem->performPromise(
            [cancelAndReport, isCanceled]() -> bool
            {
                cancelAndReport();
                isCanceled->store(true);
                return true;
            }
        );
        if (canceled.wait_for(options_.futureTimeout) != std::future_status::ready)
            Log::error("RemoteCopyOperation: The processing thread did not cancel the copies in time.");
        else if (!isCanceled->load())
            cancelAndReport();
    }
    else
        cancelAndReport();

    if (adoptCancelState)
    {
        scanPhase_.reset();
        state_ = OperationState::Canceled;
    }
    return {};
}

void RemoteCopyOperation::reportWhatArrived()
{
    if (phase_ == Phase::Prepare && entriesDone_ == 0u)
        return;
    // What is in a renamed directory arrived with it.
    if (phase_ == Phase::Copy && treeIndex_ < trees_.size())
    {
        auto& tree = trees_[treeIndex_];
        for (auto index = entryIndex_; index < tree.outcomes.size(); ++index)
        {
            auto const& entry = tree.entries[index];
            if (!entry.parent || tree.outcomes[*entry.parent].state != EntryState::Moved)
                continue;
            tree.outcomes[index].state = EntryState::Moved;
            ++entriesDone_;
            bytesDone_ += entry.isRegularFile() ? entry.size : 0u;
        }
    }
    // What arrived since the last progress counts too, and what the server still finishes.
    lateArrivals_->countOnFrom(currentProgress());
}

void RemoteCopyOperation::cancelCopies(bool hasFailed)
{
    for (auto& item : std::exchange(copying_, {}))
    {
        item.context->cancel();
        const bool isComplete = item.context->outcome() == Outcome::Completed;
        if (isComplete && !item.movedHere)
        {
            ++entriesDone_;
            bytesDone_ += item.size;
            tellArrived(fileSystem_, item.turn, item.destination);
            continue;
        }
        // Any other is looked after once it settled, see startFile.
        if (isComplete)
            removeLater(fileSystem_, item.turn, item.temporary);
        // The connection may be what failed, then neither removes anything.
        if (hasFailed)
            cutOff_.push_back(std::move(item.temporary));
    }
    waiting_.clear();
}

Operation::KeptPartialFiles RemoteCopyOperation::partialFilesAfterLoss() const
{
    KeptPartialFiles left{.remote = cutOff_};
    std::ranges::transform(copying_, std::back_inserter(left.remote), &Item::temporary);
    return left;
}

PathClaims::Uses RemoteCopyOperation::uses() const
{
    using enum PathClaims::Purpose;
    PathClaims::Uses uses{};
    uses.reserve(2u * options_.entries.size());
    for (auto const& entry : options_.entries)
    {
        uses.push_back(use(entry.source, options_.move ? Move : Read, true));
        // The other copy next to the source gets a name of its own.
        if (entry.destination.value() != entry.source.value())
            uses.push_back(use(entry.destination, Write, true));
    }
    return uses;
}
