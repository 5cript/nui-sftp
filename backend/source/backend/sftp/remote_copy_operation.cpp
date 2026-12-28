#include <backend/sftp/compared_state_check.hpp>
#include <backend/sftp/remote_copy_operation.hpp>
#include <backend/sftp/remote_delete_guard.hpp>
#include <persistence/state/sftp_options.hpp>
#include <remote_io/remote_file_system_helpers.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <future>
#include <iterator>
#include <random>
#include <tuple>
#include <utility>

namespace
{
    using Error = Operation::Error;
    using ErrorType = Operation::ErrorType;

    std::string makeToken()
    {
        std::random_device device{};
        return fmt::format("{:08x}{:08x}", device(), device());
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

    /**
     * @brief Whether every other item would fail the same way: without the connection, or when the server copies
     *        nothing for this session.
     */
    bool concernsEveryItem(Error const& error)
    {
        using enum RemoteIo::RemoteErrorKind;
        if (error.type == ErrorType::ChannelClosed)
            return true;
        const auto kind = error.remoteError ? error.remoteError->kind : None;
        return kind == ConnectionLost || kind == ConnectionLimit || kind == TimedOut || kind == ProtocolViolation;
    }

    Error copyErrorOf(RemoteIo::CopyContext const& context)
    {
        return Operation::remoteMoveError(
            context.error().value_or(RemoteIo::RemoteError{.message = "The copy ended before it was complete"})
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

RemoteCopyOperation::RemoteCopyOperation(
    std::weak_ptr<RemoteIo::IRemoteFileSystem> fileSystem,
    RemoteCopyOperationOptions options
)
    : fileSystem_{std::move(fileSystem)}
    , options_{std::move(options)}
    , token_{makeToken()}
{
    trees_.reserve(options_.entries.size());
}

RemoteCopyOperation::~RemoteCopyOperation()
{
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
            if (!fileSystem.capabilities().serverSideCopy)
                return enterErrorState<WorkStatus>(remoteErrorOf(
                    ErrorType::SftpError,
                    RemoteIo::RemoteError{
                        .kind = RemoteIo::RemoteErrorKind::Unsupported,
                        .message = "This server cannot copy files itself",
                    }
                ));
            while (entryIndex_ < options_.entries.size() && !fatalError_)
            {
                prepare(fileSystem, options_.entries[entryIndex_++]);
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
            const bool collected = collectFinished(fileSystem);
            const bool startedAwaited = startAwaited(fileSystem);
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
            if (setDirectoryPermissions(fileSystem, deadline))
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

    auto tree = Tree{.source = source, .destination = entry.destination, .mayOverwrite = entry.mayOverwrite};
    const bool isBelow = isSameOrBelow(*canonicalDestination, *canonicalSource);
    if (isBelow && isSameOrBelow(*canonicalSource, *canonicalDestination))
    {
        auto duplicate = freeDuplicate(fileSystem, source, information->isDirectory());
        if (!duplicate)
            return recordFailure(source.value(), std::move(duplicate).error());
        tree.destination = *std::move(duplicate);
        tree.mayOverwrite = false;
    }
    else if (isBelow && information->isDirectory())
        return recordFailure(source.value(), Error{.type = ErrorType::CopyIntoItself});

    if (information->isDirectory())
        unscanned_.push_back(trees_.size());
    information->parent.reset();
    tree.entries.push_back(*std::move(information));
    trees_.push_back(std::move(tree));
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
        auto resolved = fileSystem.inStrand(RemoteIo::CanonicalPath{.path = parent})
                            .transform_error(
                                [](RemoteIo::RemoteError error)
                                {
                                    return remoteErrorOf(ErrorType::SftpError, std::move(error));
                                }
                            );
        known = canonicalDirectories_.emplace(parent.value(), std::move(resolved)).first;
    }
    return known->second.transform(
        [&path](Paths::RemotePath const& directory)
        {
            return directory / *path.filename();
        }
    );
}

std::expected<Paths::RemotePath, RemoteCopyOperation::Error> RemoteCopyOperation::freeDuplicate(
    RemoteIo::IRemoteFileSystem& fileSystem,
    Paths::RemotePath const& source,
    bool isDirectory
)
{
    constexpr int maximumAttempts = 1000;
    const auto parent = *source.parent();
    const auto name = *source.filename();
    for (int number = 1; number <= maximumAttempts; ++number)
    {
        const auto segment = Paths::PathSegment::make(duplicateName(name.view(), isDirectory, number));
        if (!segment)
            break;
        auto candidate = parent / *segment;
        auto isFree = lookup_.isFree(fileSystem, candidate);
        if (!isFree)
            return std::unexpected(remoteErrorOf(ErrorType::FileStatFailed, std::move(isFree).error()));
        if (*isFree)
            return candidate;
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
                recordFailure(path, Error{.type = ErrorType::InvalidName});
            for (auto const& [path, error] : scan.unlistedDirectories())
                recordFailure(path.value(), error);
            auto entries = scan.ejectEntries();
            entries.front() = std::move(tree.entries.front());
            tree.entries = std::move(entries);
            entriesTotal_ += tree.entries.size();
        },
        [this, takeScanned](ScanOperation& scan, Error const& error)
        {
            takeScanned().entries.clear();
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
                    .futureTimeout = options_.futureTimeout,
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
        tree.directories.resize(tree.entries.size(), DirectoryState::Pending);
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

bool RemoteCopyOperation::collectFinished(RemoteIo::IRemoteFileSystem& fileSystem)
{
    const auto settled = std::ranges::stable_partition(
        copying_,
        [](Item const& item)
        {
            return !item.context->settled();
        }
    );
    std::vector<Item> finished{std::make_move_iterator(settled.begin()), std::make_move_iterator(settled.end())};
    copying_.erase(settled.begin(), settled.end());

    for (auto const& item : finished)
    {
        const bool isComplete = item.context->outcome() == RemoteIo::AsyncTransferContext::Outcome::Completed;
        const auto moved = !isComplete ? std::expected<void, Error>{std::unexpected(copyErrorOf(*item.context))}
            : item.movedHere           ? moveIntoPlace(fileSystem, item)
                                       : std::expected<void, Error>{};
        if (moved)
            arrive(fileSystem, item);
        else
            recordFailure(item.source.value(), moved.error());
    }
    return !finished.empty();
}

bool RemoteCopyOperation::startAwaited(RemoteIo::IRemoteFileSystem& fileSystem)
{
    const auto ready = std::ranges::stable_partition(
        waiting_,
        [](Item const& item)
        {
            return !item.turn->hasCome();
        }
    );
    std::vector<Item> due{std::make_move_iterator(ready.begin()), std::make_move_iterator(ready.end())};
    waiting_.erase(ready.begin(), ready.end());
    for (auto& item : due)
        start(fileSystem, std::move(item));
    return !due.empty();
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
            // The tree is done with, its entries may be many.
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
    using enum SharedData::FileType;

    auto const& entry = tree.entries[index];
    const auto parentState = entry.parent ? tree.directories[*entry.parent] : DirectoryState::Merged;
    if (parentState == DirectoryState::Unavailable)
    {
        // The failure of the directory stands for everything in it.
        tree.directories[index] = DirectoryState::Unavailable;
        return;
    }

    const auto relative = SharedData::relativePath(tree.entries, entry);
    if (!relative)
        return recordFailure(tree.source.value(), Error{.type = ErrorType::InvalidName, .extraInfo = entry.name});
    auto source = tree.source / *relative;
    auto destination = tree.destination / *relative;
    // Nothing can be in a directory that did not exist before.
    const bool mayReplace = tree.mayOverwrite && parentState == DirectoryState::Merged;

    switch (entry.type)
    {
        case Directory:
        {
            tree.directories[index] = createDirectory(fileSystem, source, destination, entry.permissions, mayReplace);
            return;
        }
        case Regular:
        case Symlink:
        {
            return lineUp(
                fileSystem,
                Item{
                    .source = std::move(source),
                    .destination = std::move(destination),
                    .number = entriesSeen_,
                    .isLink = entry.isSymlink(),
                    .mayReplace = mayReplace,
                    .size = entry.isRegularFile() ? entry.size : 0u,
                    .permissions = entry.permissions,
                    .modificationTime = entry.mtime,
                }
            );
        }
        default:
            return recordFailure(
                source.value(),
                Error{
                    .type = ErrorType::OperationNotPossibleOnFileType,
                    .extraInfo = "only files, directories and links are copied",
                }
            );
    }
}

RemoteCopyOperation::DirectoryState RemoteCopyOperation::createDirectory(
    RemoteIo::IRemoteFileSystem& fileSystem,
    Paths::RemotePath const& source,
    Paths::RemotePath const& destination,
    std::filesystem::perms permissions,
    bool mayMerge
)
{
    using std::filesystem::perms;
    const auto fail = [this, &source](Error error)
    {
        recordFailure(source.value(), std::move(error));
        return DirectoryState::Unavailable;
    };

    const auto known = knownPermissions(permissions);
    auto created = fileSystem.inStrand(
        RemoteIo::CreateNewDirectory{
            .path = destination,
            .permissions = (known.value_or(perms::none) & perms::all) | perms::owner_all,
        }
    );
    if (created)
    {
        if (known)
            createdDirectories_.emplace_back(destination, *known);
        ++entriesDone_;
        return DirectoryState::Created;
    }
    const auto existing = fileSystem.inStrand(RemoteIo::Lstat{.path = destination});
    if (!existing)
        return fail(remoteErrorOf(ErrorType::CannotCreateDirectory, std::move(created).error()));
    if (!mayMerge)
        return fail(Error{.type = ErrorType::FileExists});
    if (!existing->isDirectory())
        return fail(cannotReplaceError());
    ++entriesDone_;
    return DirectoryState::Merged;
}

Paths::RemotePath RemoteCopyOperation::temporaryNextTo(Paths::RemotePath const& destination)
{
    // Without the name of the file, which may be as long as a name can be.
    const auto name = fmt::format(".nui-sftp-copy-{}-{}{}", token_, ++temporaryNames_, options_.temporarySuffix);
    return *destination.parent() / Paths::PathSegment::make(name).value();
}

void RemoteCopyOperation::lineUp(RemoteIo::IRemoteFileSystem& fileSystem, Item item)
{
    item.temporary = temporaryNextTo(item.destination);
    if (auto const& line = fileLine(); line.files)
    {
        item.turn = line.files->queue({
            .destination = {.server = line.server, .path = item.destination.value()},
            .partialFile = item.temporary.value(),
            .source = {.server = line.server, .path = item.source.value()},
        });
        item.turn->lineUp(wake_);
        if (!item.turn->hasCome())
            return waiting_.push_back(std::move(item));
    }
    start(fileSystem, std::move(item));
}

void RemoteCopyOperation::start(RemoteIo::IRemoteFileSystem& fileSystem, Item item)
{
    if (!item.isLink)
        return startFile(fileSystem, std::move(item));
    if (auto copied = copyLink(fileSystem, item); !copied)
        return recordFailure(item.source.value(), std::move(copied).error());
    arrive(fileSystem, item);
}

void RemoteCopyOperation::startFile(RemoteIo::IRemoteFileSystem& fileSystem, Item item)
{
    using std::filesystem::perms;

    item.movedHere =
        item.mayReplace && fileSystem.capabilities().renameSemantics != RemoteIo::RenameSemantics::Replaces;
    auto operation = RemoteIo::CopyFile{.source = item.source, .destination = item.temporary};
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
    // server works for the copy, also after a cancel.
    item.context->observe(
        [wake = wake_, turn = item.turn]()
        {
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
        return fileSystem.inStrand(RemoteIo::CreateSymLink{.target = *target, .linkPath = path})
            .transform_error(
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
    if (existing->isDirectory())
        return std::unexpected(cannotReplaceError());
    return create(item.temporary)
        .and_then(
            [this, &fileSystem, &item]()
            {
                return moveIntoPlace(fileSystem, item);
            }
        );
}

std::expected<void, RemoteCopyOperation::Error>
RemoteCopyOperation::moveIntoPlace(RemoteIo::IRemoteFileSystem& fileSystem, Item const& item)
{
    return RemoteIo::renameReplaceInStrand(
        fileSystem, item.temporary, item.destination, Persistence::asideFileSuffix(options_.temporarySuffix)
    )
        .transform_error(
            [&fileSystem, &item](RemoteIo::RemoteError error)
            {
                std::ignore = fileSystem.inStrand(RemoteIo::RemoveFile{.path = item.temporary});
                return remoteMoveError(std::move(error));
            }
        );
}

void RemoteCopyOperation::arrive(RemoteIo::IRemoteFileSystem& fileSystem, Item const& item)
{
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

std::expected<RemoteCopyOperation::WorkStatus, RemoteCopyOperation::Error> RemoteCopyOperation::finish()
{
    reportProgress(true);
    if (failureCount_ != 0u && entriesDone_ == 0u)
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
        return enterErrorState<WorkStatus>(Error{
            .type = ErrorType::CopyFailed,
            .extraInfo = fmt::format("{}: {}", path, error.toString()),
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
    SharedData::BulkProgress progress{
        .operationId = {},
        .fileCurrentIndex = entriesDone_,
        .fileCount = entriesTotal_,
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
    progress.bytesPerSecond = rate_.sample(progress.bytesCurrent, std::chrono::steady_clock::now());
    options_.progress(std::move(progress));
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
    if (!copying_.empty() && fileSystem && !fileSystem->strand()->withinProcessingThread())
    {
        // Only wait, never get(): a strand that is closed hands back an exceptional future.
        auto canceled = fileSystem->performPromise(
            [this]() -> bool
            {
                cancelCopies(openSession(fileSystem_).get());
                return true;
            }
        );
        if (canceled.wait_for(options_.futureTimeout) != std::future_status::ready)
            Log::error("RemoteCopyOperation: The processing thread did not cancel the copies in time.");
    }
    else
        cancelCopies(fileSystem.get());

    if (adoptCancelState)
    {
        scanPhase_.reset();
        state_ = OperationState::Canceled;
    }
    return {};
}

void RemoteCopyOperation::cancelCopies(RemoteIo::IRemoteFileSystem* fileSystem)
{
    for (auto const& item : std::exchange(copying_, {}))
    {
        item.context->cancel();
        // It was complete already, so its temporary file is the operation's to remove.
        if (fileSystem != nullptr && item.movedHere &&
            item.context->outcome() == RemoteIo::AsyncTransferContext::Outcome::Completed)
            fileSystem->later(RemoteIo::RemoveFile{.path = item.temporary}, [turn = item.turn](auto const&) {});
    }
    waiting_.clear();
}
