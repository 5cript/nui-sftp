#include <backend/sftp/local_copy_operation.hpp>
#include <backend/sftp/lookalike_key.hpp>
#include <backend/sftp/temporary_token.hpp>
#include <paths/native.hpp>
#include <shared_data/file_operations/temporary_copy_name.hpp>
#include <utility/error_message.hpp>
#include <utility/extended_length_path.hpp>
#include <utility/flush_to_disk.hpp>
#include <utility/hard_link.hpp>
#include <utility/link_copy.hpp>
#include <utility/permissions.hpp>
#include <utility/rename.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <deque>
#include <ranges>
#include <system_error>
#include <utility>

namespace
{
    /** @brief A move has its copies written to the disk after this many bytes. */
    constexpr std::uint64_t flushInterval = 64u * 1024u * 1024u;

    /**
     * @brief Whether the file system cannot write a file or directory to the disk on demand, which is no failure.
     */
    bool isFlushUnsupported(std::error_code const& error)
    {
        return error == std::errc::invalid_argument || error == std::errc::function_not_supported ||
            error == std::errc::operation_not_supported || error == std::errc::not_supported;
    }

    /**
     * @brief A hidden name in the directory of @p destination that nothing has.
     */
    std::filesystem::path temporaryNextTo(std::filesystem::path const& destination)
    {
        // Not made of the name of the destination, which may be as long as the file system allows.
        static const auto token = temporaryToken();
        static std::atomic_uint64_t copies{0u};
        return Utility::directoryOf(destination) /
            fmt::format("{}{}-{}", SharedData::temporaryCopyMark, token, ++copies);
    }

    /**
     * @brief Whether what is created in @p directory shows up in @p other, so that both are one directory. Unlike a
     *        comparison this also tells where they have different devices, as a disk and a pool it belongs to. A pool
     *        that spreads its content may hide it, see CopiedSource::identity.
     */
    bool showsUpIn(std::filesystem::path const& other, std::filesystem::path const& directory)
    {
        const auto marker = temporaryNextTo(directory / "marker");
        std::error_code error{};
        if (!std::filesystem::create_directory(marker, error))
            return false;
        const bool shows =
            Utility::noFollowKindOf(other / marker.filename(), error) == Utility::NoFollowKind::Directory;
        std::filesystem::remove(marker, error);
        if (error)
            Log::warn("Cannot remove '{}': {}", Paths::nativeToUtf8(marker), Utility::errorMessage(error));
        return shows;
    }

    std::filesystem::path withoutTrailingSeparator(std::filesystem::path const& path)
    {
        // An extended-length path is normal already and must not be normalized again.
        auto normal = Utility::isExtendedLengthPath(path) ? path : path.lexically_normal();
        if (!normal.has_filename() && normal.has_relative_path())
            return normal.parent_path();
        return normal;
    }

    /**
     * @brief @p path as the user knows it, for progress, failures and logs.
     */
    std::string shownPath(std::filesystem::path const& path)
    {
        return Paths::nativeToUtf8(Utility::withoutExtendedLengthPrefix(path));
    }

    /**
     * @brief True when @p destination is the item @p source of @p kind reached by another path, a bind mount or a
     *        mapped drive. Links are never taken for their target. A file counts only when it lies in the same
     *        directory under the same name, a hard link elsewhere is another item of the same file.
     */
    bool isSameItem(
        std::filesystem::path const& source,
        Utility::NoFollowKind kind,
        std::filesystem::path const& destination
    )
    {
        if (kind == Utility::NoFollowKind::Link)
            return false;
        std::error_code error{};
        if (Utility::noFollowKindOf(destination, error) != kind || error)
            return false;
        if (kind == Utility::NoFollowKind::Directory)
            return std::filesystem::equivalent(source, destination, error) && !error;
        return source.filename() == destination.filename() &&
            std::filesystem::equivalent(Utility::directoryOf(source), Utility::directoryOf(destination), error) &&
            !error;
    }

    /**
     * @brief Whether @p path lies somewhere below @p directory, also when that is reached by a link or is mounted
     *        elsewhere. Something in it that is mounted elsewhere is not noticed.
     */
    bool liesBelow(std::filesystem::path const& path, std::filesystem::path const& directory)
    {
        const auto isAbove = [&directory](std::filesystem::path above)
        {
            for (; above.has_relative_path(); above = above.parent_path())
            {
                std::error_code error{};
                if (std::filesystem::equivalent(above, directory, error) && !error)
                    return true;
            }
            return false;
        };
        std::error_code error{};
        const auto real = std::filesystem::canonical(path.parent_path(), error);
        return isAbove(path.parent_path()) || (!error && isAbove(real));
    }

    /**
     * @brief Whether the directory @p source would land on itself or on a part of it when it is merged with
     *        @p destination, a directory it lies in: it contains the names that lead from there to it.
     */
    bool containsItsOwnPlace(std::filesystem::path const& source, std::filesystem::path const& destination)
    {
        std::error_code error{};
        const auto names = std::filesystem::relative(source, destination, error);
        if (error || names.empty() || *names.begin() == "..")
            return true;
        const auto kind = Utility::noFollowKindOf(source / names, error);
        return error || kind != Utility::NoFollowKind::Missing;
    }

    /**
     * @brief Whether the way along @p path goes through the entry @p other of a directory, by whatever links are on it.
     *        Links count as themselves.
     */
    bool leadsThrough(std::filesystem::path const& path, std::filesystem::path const& other)
    {
        // No system follows more.
        constexpr int maximumLinks = 64;
        int links = 0;
        auto place = path.root_path();
        const auto relative = path.relative_path();
        std::deque<std::filesystem::path> left{relative.begin(), relative.end()};
        while (!left.empty() && links <= maximumLinks)
        {
            const auto name = std::move(left.front());
            left.pop_front();
            if (name.empty() || name == ".")
                continue;
            if (name == "..")
            {
                place = place.parent_path();
                continue;
            }
            const auto directory = std::exchange(place, place / name);
            std::error_code error{};
            if (name == other.filename() &&
                std::filesystem::equivalent(
                    Utility::extendedLengthPath(directory), Utility::directoryOf(other), error
                ) &&
                !error)
                return true;
            const auto target = std::filesystem::read_symlink(Utility::extendedLengthPath(place), error);
            if (error)
                continue;
            ++links;
            const auto next = Utility::withoutExtendedLengthPrefix(target);
            place = next.has_root_directory() ? (directory / next).root_path() : directory;
            const auto names = next.relative_path();
            left.insert(left.begin(), names.begin(), names.end());
        }
        return false;
    }

    /**
     * @brief Whether the link @p source leads to @p destination, an existing file or link that it would replace, maybe
     *        by further links. The destination would be lost and the link would lead to itself.
     */
    bool leadsToDestination(
        std::filesystem::path const& source,
        std::filesystem::path const& destination,
        Utility::NoFollowKind destinationKind
    )
    {
        std::error_code error{};
        const auto target = Utility::withoutExtendedLengthPrefix(std::filesystem::read_symlink(source, error));
        if (error)
            return false;
        // From the place of the copy a relative link may lead elsewhere.
        for (auto const& link : {source, destination})
        {
            if (leadsThrough(Utility::withoutExtendedLengthPrefix(link.parent_path()) / target, destination))
                return true;
        }
        // Two links to the same file may replace each other.
        return destinationKind != Utility::NoFollowKind::Link &&
            std::filesystem::equivalent(source, destination, error) && !error;
    }

    std::string placeKey(std::filesystem::path const& path)
    {
        return lookalikeKey(Paths::nativeToUtf8(path.filename()));
    }

    /**
     * @brief Why the last stream operation failed, as far as errno tells.
     */
    std::string streamFailure()
    {
        return Utility::errorMessage(std::error_code{errno, std::generic_category()});
    }
}

std::optional<std::filesystem::path> LocalCopyOperation::freeCopyName(std::filesystem::path const& source)
{
    std::error_code error{};
    const auto isDirectory = Utility::noFollowKindOf(source, error) == Utility::NoFollowKind::Directory;
    if (error)
        return std::nullopt;
    const auto name = withoutTrailingSeparator(source).filename();
    const auto stem = isDirectory ? name : name.stem();
    const auto extension = isDirectory ? std::filesystem::path{} : name.extension();
    constexpr int maximumAttempts = 1000;
    for (int number = 1; number <= maximumAttempts; ++number)
    {
        auto candidateName = stem;
        candidateName += number == 1 ? std::string{" (copy)"} : fmt::format(" (copy {})", number);
        candidateName += extension;
        const auto candidate = withoutTrailingSeparator(source).parent_path() / candidateName;
        const auto kind = Utility::noFollowKindOf(candidate, error);
        if (error)
            return std::nullopt;
        if (kind == Utility::NoFollowKind::Missing)
            return candidate;
    }
    return std::nullopt;
}

bool LocalCopyOperation::isSameOrBelow(std::filesystem::path const& path, std::filesystem::path const& directory)
{
    const auto normalPath = withoutTrailingSeparator(path);
    const auto normalDirectory = withoutTrailingSeparator(directory);
    auto pathIterator = normalPath.begin();
    for (auto const& component : normalDirectory)
    {
        if (pathIterator == normalPath.end() || *pathIterator != component)
            return false;
        ++pathIterator;
    }
    return true;
}

LocalCopyOperation::LocalCopyOperation(LocalCopyOperationOptions options)
    : Operation{}
    , options_{std::move(options)}
{
    prepared_.reserve(options_.entries.size());
}

LocalCopyOperation::~LocalCopyOperation()
{
    discardFile();
}

std::expected<LocalCopyOperation::WorkStatus, LocalCopyOperation::Error> LocalCopyOperation::work()
{
    using enum OperationState;

    switch (state_)
    {
        case NotStarted:
        case Preparing:
        case Prepared:
        {
            state_ = Running;
            [[fallthrough]];
        }
        case Running:
        {
            const auto deadline = std::chrono::steady_clock::now() + options_.stepBudget;
            do
            {
                switch (phase_)
                {
                    case Phase::Prepare:
                        workPrepare(deadline);
                        break;
                    case Phase::Scan:
                        workScan(deadline);
                        break;
                    case Phase::Copy:
                        workCopy(deadline);
                        break;
                    case Phase::RemoveSource:
                        workRemoveSource(deadline);
                        break;
                    case Phase::Done:
                        break;
                }
            } while (phase_ != Phase::Done && std::chrono::steady_clock::now() < deadline);

            reportProgress(phase_ == Phase::Done);
            if (phase_ != Phase::Done)
                return WorkStatus::MoreWork;
            if (failureCount_ > 0 && entriesDone_ == entriesMerged_)
            {
                auto const& [path, error] = failedEntries_.front();
                return enterErrorState<WorkStatus>(Error{
                    .type = ErrorType::CopyFailed,
                    .extraInfo = fmt::format("{}: {}", path, error.toString()),
                });
            }
            state_ = Completed;
            return WorkStatus::Complete;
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

bool LocalCopyOperation::workPrepare(std::chrono::steady_clock::time_point)
{
    if (entryIndex_ < options_.entries.size())
    {
        const auto failuresBefore = failureCount_;
        prepare(options_.entries[entryIndex_++]);
        // Nothing else counts what was refused.
        countedEntries_ += failureCount_ - failuresBefore;
    }
    if (entryIndex_ < options_.entries.size())
        return false;
    entryIndex_ = 0;
    phase_ = Phase::Scan;
    return true;
}

void LocalCopyOperation::prepare(SharedData::LocalCopyEntry const& entry)
{
    PreparedEntry prepared{
        // Past MAX_PATH only the extended-length form reaches the items on Windows.
        .source = Utility::extendedLengthPath(withoutTrailingSeparator(entry.source.native())),
        .destination = Utility::extendedLengthPath(withoutTrailingSeparator(entry.destination.native())),
        .mayOverwrite = entry.mayOverwrite,
    };
    const auto settle = [this, &prepared]()
    {
        prepared.settled = true;
        prepared_.push_back(std::move(prepared));
    };
    const auto arrive = [this, &settle]()
    {
        ++entriesDone_;
        ++countedEntries_;
        settle();
    };

    std::error_code error{};
    prepared.kind = Utility::noFollowKindOf(prepared.source, error);
    lastItem_ = shownPath(prepared.source);
    if (error)
    {
        recordFailure(prepared.source, ErrorType::FileStatFailed, error);
        return settle();
    }
    if (prepared.kind == Utility::NoFollowKind::Missing)
    {
        recordFailure(prepared.source, Error{.type = ErrorType::FileNotFound});
        return settle();
    }

    if (prepared.source == prepared.destination || isSameItem(prepared.source, prepared.kind, prepared.destination))
    {
        if (options_.move)
            return arrive();
        auto freeName = freeCopyName(prepared.source);
        if (!freeName)
        {
            recordFailure(prepared.source, Error{.type = ErrorType::FileExists, .extraInfo = "no free name is left"});
            return settle();
        }
        prepared.destination = *std::move(freeName);
    }
    else if (
        prepared.kind == Utility::NoFollowKind::Directory &&
        (isSameOrBelow(prepared.destination, prepared.source) || liesBelow(prepared.destination, prepared.source))
    )
    {
        recordFailure(prepared.source, Error{.type = ErrorType::CopyIntoItself});
        return settle();
    }

    if (meetsEarlierItem(prepared.source, prepared.destination, places_, listing_))
        return settle();
    const auto destinationKind = Utility::noFollowKindOf(prepared.destination, error);
    if (error)
    {
        recordFailure(prepared.destination, ErrorType::FileStatFailed, error);
        return settle();
    }
    // Merged with the directory it lies in, a copy would replace its own files. What is moved up leaves its place.
    if (prepared.kind == Utility::NoFollowKind::Directory && destinationKind == Utility::NoFollowKind::Directory &&
        liesBelow(prepared.source, prepared.destination) &&
        (!options_.move || containsItsOwnPlace(prepared.source, prepared.destination)))
    {
        recordFailure(
            prepared.source,
            Error{.type = ErrorType::CopyIntoItself, .extraInfo = "the destination is a directory it lies in"}
        );
        return settle();
    }
    if (destinationKind != Utility::NoFollowKind::Missing)
    {
        if (!prepared.mayOverwrite)
        {
            recordFailure(prepared.destination, Error{.type = ErrorType::FileExists});
            return settle();
        }
        if ((prepared.kind == Utility::NoFollowKind::Directory) != (destinationKind == Utility::NoFollowKind::Directory))
        {
            recordFailure(
                prepared.destination,
                Error{
                    .type = ErrorType::OperationNotPossibleOnFileType,
                    .extraInfo = "a directory and a file cannot replace each other",
                }
            );
            return settle();
        }
        if (refusesLink(prepared.source, prepared.kind, prepared.destination, destinationKind))
            return settle();
    }

    // A directory is merged into an existing one by copying, everything else can simply be renamed.
    prepared.onOtherVolume = options_.move &&
        Utility::lieOnDifferentVolumes(
            Utility::directoryOf(prepared.source), Utility::directoryOf(prepared.destination)
        );
    if (options_.move && !prepared.onOtherVolume &&
        (destinationKind == Utility::NoFollowKind::Missing || prepared.kind != Utility::NoFollowKind::Directory))
    {
        const auto renamed = renameOver(prepared.source, prepared.destination, destinationKind);
        if (renamed)
        {
            if (destinationKind != Utility::NoFollowKind::Missing && leftItsName(prepared.source, prepared.destination))
                return settle();
            places_.emplace(placeKey(prepared.destination), prepared.destination);
            return arrive();
        }
        if (renamed.error().error != std::errc::cross_device_link)
        {
            recordNotReplaced(prepared.source, prepared.destination, ErrorType::RenameFailure, renamed.error());
            return settle();
        }
    }
    prepared_.push_back(std::move(prepared));
}

bool LocalCopyOperation::workScan(std::chrono::steady_clock::time_point deadline)
{
    if (entryIndex_ >= prepared_.size())
    {
        options_.scanProgress(countedBytes_, countedEntries_);
        entryIndex_ = 0;
        phase_ = Phase::Copy;
        return true;
    }
    auto& entry = prepared_[entryIndex_];
    if (entry.settled)
    {
        ++entryIndex_;
        return false;
    }
    if (!walk_)
        walk_.emplace(entry.source, Utility::NoFollowTreeWalk::Mode::Count);
    if (!walk_->step(deadline))
        return false;
    entry.entries = walk_->entries();
    entry.bytes = walk_->bytes();
    countedEntries_ += entry.entries;
    countedBytes_ += entry.bytes;
    walk_.reset();
    ++entryIndex_;
    return false;
}

bool LocalCopyOperation::workCopy(std::chrono::steady_clock::time_point deadline)
{
    if (entryIndex_ >= prepared_.size())
    {
        // Without a failure everything arrived.
        if (failureCount_ > 0 && !countRenamed(deadline))
            return false;
        phase_ = Phase::Done;
        return true;
    }
    if (prepared_[entryIndex_].settled)
    {
        ++entryIndex_;
        return false;
    }
    if (!walkingEntry_)
    {
        startEntryCopy();
        return false;
    }
    if (file_)
        return continueFile(deadline);
    if (directories_.empty())
    {
        finishEntryCopy();
        return false;
    }

    auto& frame = directories_.back();
    if (frame.iterator == std::filesystem::directory_iterator{})
    {
        leaveDirectory();
        return false;
    }
    const auto source = frame.iterator->path();
    const auto destination = frame.destination / source.filename();
    std::error_code error{};
    frame.iterator.increment(error);
    if (error)
    {
        recordFailure(frame.source, ErrorType::DirectoryUnreadable, error);
        leaveDirectory();
        return false;
    }
    const auto kind = Utility::noFollowKindOf(source, error);
    if (error)
    {
        recordFailure(source, ErrorType::FileStatFailed, error);
        return false;
    }
    if (meetsEarlierItem(source, destination, frame.places, frame.listing))
        return false;
    frame.places.emplace(placeKey(destination), destination.filename());
    if (options_.move && renameItem(source, destination, kind))
        return false;
    copyItem(source, destination, kind, prepared_[entryIndex_].mayOverwrite);
    return false;
}

bool LocalCopyOperation::meetsEarlierItem(
    std::filesystem::path const& source,
    std::filesystem::path const& destination,
    Places const& places,
    Listing& listing
)
{
    // A whole path stays as it is.
    const auto directory = destination.parent_path();
    const auto [first, last] = places.equal_range(placeKey(destination));
    const auto earlier = std::ranges::find_if(
        first,
        last,
        [&destination, &directory, &listing](auto const& place)
        {
            return isSameEntry(directory / place.second, destination, listing);
        }
    );
    if (earlier == last)
        return false;
    recordFailure(
        source,
        Error{
            .type = ErrorType::FileExists,
            .extraInfo = fmt::format("'{}' is the same place", shownPath(directory / earlier->second)),
        }
    );
    return true;
}

bool LocalCopyOperation::isSameEntry(
    std::filesystem::path const& path,
    std::filesystem::path const& other,
    Listing& listing
)
{
    if (path == other)
        return true;
    const auto directory = Utility::directoryOf(path);
    const auto otherDirectory = Utility::directoryOf(other);
    std::error_code error{};
    if (directory != otherDirectory && !std::filesystem::equivalent(directory, otherDirectory, error))
        return false;
    if (path.filename() == other.filename())
        return true;
    for (auto const& candidate : {path, other})
    {
        if (Utility::noFollowKindOf(candidate, error) == Utility::NoFollowKind::Missing && !error)
            return false;
    }

    const auto areBothListed = [&]()
    {
        return listing.directory == directory && listing.names.contains(path.filename().native()) &&
            listing.names.contains(other.filename().native());
    };
    if (areBothListed())
        return false;
    listing = {.directory = directory};
    std::filesystem::directory_iterator iterator{directory, error};
    for (; !error && iterator != std::filesystem::directory_iterator{}; iterator.increment(error))
        listing.names.insert(iterator->path().filename().native());
    return !areBothListed();
}

std::expected<LocalCopyOperation::CopiedSource, std::error_code>
LocalCopyOperation::inspectSource(std::filesystem::path const& source, Utility::NoFollowKind kind, bool withIdentity)
{
    CopiedSource inspected{.kind = kind};
    std::error_code error{};
    if (kind == Utility::NoFollowKind::Link)
        inspected.linkTarget = std::filesystem::read_symlink(source, error);
    if (kind == Utility::NoFollowKind::Other)
        inspected.size = std::filesystem::file_size(source, error);
    if (kind == Utility::NoFollowKind::Other && !error)
        inspected.modified = std::filesystem::last_write_time(source, error);
    if (error)
        return std::unexpected(error);
    if (withIdentity)
    {
        const auto identity = Utility::identityNoFollow(source);
        if (!identity)
            return std::unexpected(identity.error());
        inspected.identity = *identity;
    }
    return inspected;
}

void LocalCopyOperation::rememberSource(std::filesystem::path const& source, Utility::NoFollowKind kind, bool replaces)
{
    if (!options_.move)
        return;
    copiedSources_.insert_or_assign(source.native(), inspectSource(source, kind, replaces));
}

bool LocalCopyOperation::mayRemoveSource(std::filesystem::path const& source, Utility::NoFollowKind kind)
{
    const auto list = [this, &source](std::string reason)
    {
        recordFailure(source, Error{.type = ErrorType::ChangedSinceCompare, .extraInfo = std::move(reason)});
        return false;
    };
    const auto keep = [this, &list](std::string reason)
    {
        ++entriesFailedLater_;
        return list(std::move(reason));
    };
    const auto copied = copiedSources_.find(source.native());
    if (copied == copiedSources_.end())
        return list("it was added while the others were moved");
    const bool withIdentity = copied->second && copied->second->identity;
    const auto current = inspectSource(source, kind, withIdentity);
    if (!copied->second || !current)
    {
        const auto error = copied->second ? current.error() : copied->second.error();
        return keep(fmt::format("cannot tell whether it changed: {}", Utility::errorMessage(error)));
    }
    if (*current != *copied->second)
        return keep("it changed while it was moved");
    const auto destination = destinationOf(source);
    std::error_code error{};
    const auto destinationKind = Utility::noFollowKindOf(destination, error);
    const bool isFile = !error && kind == Utility::NoFollowKind::Other && destinationKind == kind;
    const auto size = isFile ? std::filesystem::file_size(destination, error) : current->size;
    if (error)
        return keep(fmt::format("its copy cannot be read: {}", Utility::errorMessage(error)));
    return (destinationKind == kind && size == current->size) || keep("its copy is gone or not complete");
}

bool LocalCopyOperation::refusesLink(
    std::filesystem::path const& source,
    Utility::NoFollowKind kind,
    std::filesystem::path const& destination,
    Utility::NoFollowKind destinationKind
)
{
    if (kind != Utility::NoFollowKind::Link || destinationKind == Utility::NoFollowKind::Missing ||
        !leadsToDestination(source, destination, destinationKind))
        return false;
    recordFailure(
        source,
        Error{
            .type = ErrorType::OperationNotPossibleOnFileType,
            .extraInfo = "the link leads to the file it would replace",
        }
    );
    return true;
}

std::expected<void, Utility::ReplaceError> LocalCopyOperation::renameOver(
    std::filesystem::path const& source,
    std::filesystem::path const& destination,
    Utility::NoFollowKind destinationKind
)
{
    if (destinationKind == Utility::NoFollowKind::Link)
        return Utility::replaceLink(source, destination, temporaryNextTo(destination));
    std::error_code error{};
    std::filesystem::rename(source, destination, error);
    if (error)
        return std::unexpected(Utility::ReplaceError{.error = error});
    return {};
}

bool LocalCopyOperation::renameItem(
    std::filesystem::path const& source,
    std::filesystem::path const& destination,
    Utility::NoFollowKind kind
)
{
    using Utility::NoFollowKind;

    if (prepared_[entryIndex_].onOtherVolume)
        return false;
    std::error_code error{};
    const auto destinationKind = Utility::noFollowKindOf(destination, error);
    if (error ||
        (destinationKind != NoFollowKind::Missing &&
         (kind == NoFollowKind::Directory || destinationKind == NoFollowKind::Directory)))
        return false;
    if (refusesLink(source, kind, destination, destinationKind))
        return true;
    const auto size = kind == NoFollowKind::Other ? std::filesystem::file_size(source, error) : 0u;
    const auto bytes = error ? 0u : size;
    if (const auto renamed = renameOver(source, destination, destinationKind); !renamed)
    {
        if (!renamed.error().keptAs)
            return false;
        recordNotReplaced(source, destination, ErrorType::RenameFailure, renamed.error());
        return true;
    }
    if (destinationKind != NoFollowKind::Missing && leftItsName(source, destination))
        return true;
    lastItem_ = shownPath(source);
    ++entriesDone_;
    bytesDone_ += bytes;
    if (kind == NoFollowKind::Directory)
        renamedDirectories_.push_back(destination);
    return true;
}

bool LocalCopyOperation::countRenamed(std::chrono::steady_clock::time_point deadline)
{
    if (!walk_)
    {
        if (renamedDirectories_.empty())
            return true;
        walk_.emplace(std::move(renamedDirectories_.back()), Utility::NoFollowTreeWalk::Mode::Count);
        renamedDirectories_.pop_back();
    }
    if (!walk_->step(deadline))
        return false;
    // The directory itself is counted already.
    entriesDone_ += std::max<std::uint64_t>(walk_->entries(), 1u) - 1u;
    walk_.reset();
    return renamedDirectories_.empty();
}

SharedData::EntryCount LocalCopyOperation::entryCount() const noexcept
{
    const auto arrived = entriesDone_ - std::min(entriesDone_, entriesFailedLater_);
    // What appeared since the scan is listed at most.
    return {.arrived = arrived, .total = std::max<std::uint64_t>(countedEntries_, arrived + failureCount_)};
}

bool LocalCopyOperation::leftItsName(std::filesystem::path const& source, std::filesystem::path const& destination)
{
    // Anything else that is there now was put there since.
    if (!Utility::areHardLinksOfOneFile(source, destination).value_or(false))
        return false;
    recordFailure(
        source,
        Error{.type = ErrorType::RenameFailure, .extraInfo = "it and its destination are names of the same file"}
    );
    return true;
}

bool LocalCopyOperation::replacesItself(std::filesystem::path const& source, std::filesystem::path const& destination)
{
    const auto directory = Utility::directoryOf(source);
    if (!options_.move || !directories_.empty() || !showsUpIn(directory, Utility::directoryOf(destination)))
        return false;
    Listing listing{};
    if (!isSameEntry(source, directory / destination.filename(), listing))
        return false;
    recordFailure(source, Error{.type = ErrorType::CopyIntoItself, .extraInfo = "the destination is the item itself"});
    return true;
}

std::filesystem::path LocalCopyOperation::destinationOf(std::filesystem::path const& source) const
{
    auto const& entry = prepared_[entryIndex_];
    return source == entry.source ? entry.destination : entry.destination / source.lexically_relative(entry.source);
}

void LocalCopyOperation::noteCopied()
{
    if (directories_.empty())
        entryWasCopied_ = true;
    else
        directories_.back().holdsCopies = true;
}

void LocalCopyOperation::flushDirectory(std::filesystem::path const& directory)
{
    if (!options_.move)
        return;
    const auto flushed = Utility::flushDirectoryToDisk(directory);
    // One that may be written to but not listed cannot be opened for this.
    if (flushed || isFlushUnsupported(flushed.error()) || flushed.error() == std::errc::permission_denied)
        return;
    ++entriesFailedLater_;
    recordFailure(directory, ErrorType::CopyFailed, flushed.error());
}

bool LocalCopyOperation::flushFile()
{
    file_->unflushed = 0u;
    if (const auto flushed = Utility::flushToDisk(file_->partial); !flushed && !isFlushUnsupported(flushed.error()))
    {
        recordFailure(file_->destination, ErrorType::CopyFailed, flushed.error());
        discardFile();
        return false;
    }
    return true;
}

bool LocalCopyOperation::workRemoveSource(std::chrono::steady_clock::time_point deadline)
{
    if (!walk_->step(deadline))
        return false;
    entriesFailedLater_ += walk_->failures().size();
    for (auto const& failure : walk_->failures())
        recordFailure(failure.path, ErrorType::DeleteFailed, failure.error);
    walk_.reset();
    phase_ = Phase::Copy;
    ++entryIndex_;
    return true;
}

void LocalCopyOperation::startEntryCopy()
{
    auto const& entry = prepared_[entryIndex_];
    walkingEntry_ = true;
    entryHadFailure_ = false;
    entryWasCopied_ = false;
    copiedSources_.clear();
    if (meetsEarlierItem(entry.source, entry.destination, places_, listing_))
        return;
    places_.emplace(placeKey(entry.destination), entry.destination);
    copyItem(entry.source, entry.destination, entry.kind, entry.mayOverwrite);
}

void LocalCopyOperation::finishEntryCopy()
{
    walkingEntry_ = false;
    if (entryWasCopied_)
        flushDirectory(Utility::directoryOf(prepared_[entryIndex_].destination));
    if (entryHadFailure_)
    {
        if (options_.move)
            Log::warn(
                "LocalCopyOperation: '{}' is kept, not all of it could be moved.",
                shownPath(prepared_[entryIndex_].source)
            );
        ++entryIndex_;
        return;
    }
    if (!options_.move)
    {
        ++entryIndex_;
        return;
    }
    walk_.emplace(
        prepared_[entryIndex_].source,
        Utility::NoFollowTreeWalk::Mode::Remove,
        [this](std::filesystem::path const& path, Utility::NoFollowKind kind)
        {
            return mayRemoveSource(path, kind);
        }
    );
    phase_ = Phase::RemoveSource;
}

void LocalCopyOperation::copyItem(
    std::filesystem::path const& source,
    std::filesystem::path const& destination,
    Utility::NoFollowKind kind,
    bool replace
)
{
    using Utility::NoFollowKind;

    lastItem_ = shownPath(source);
    std::error_code error{};
    const auto destinationKind = Utility::noFollowKindOf(destination, error);
    if (error)
        return recordFailure(destination, ErrorType::FileStatFailed, error);
    if (destinationKind != NoFollowKind::Missing && !replace)
        return recordFailure(destination, Error{.type = ErrorType::FileExists});

    const auto refuseReplacing = [this, &destination]()
    {
        recordFailure(
            destination,
            Error{
                .type = ErrorType::OperationNotPossibleOnFileType,
                .extraInfo = "a directory and a file cannot replace each other",
            }
        );
    };

    switch (kind)
    {
        case NoFollowKind::Missing:
            return recordFailure(source, Error{.type = ErrorType::FileNotFound});
        case NoFollowKind::Link:
        {
            if (destinationKind == NoFollowKind::Directory)
                return refuseReplacing();
            if (refusesLink(source, kind, destination, destinationKind))
                return;
            if (destinationKind != NoFollowKind::Missing && replacesItself(source, destination))
                return;
            rememberSource(source, kind, destinationKind != NoFollowKind::Missing);
            if (destinationKind != NoFollowKind::Missing)
            {
                if (const auto replaced = Utility::replaceByLink(source, temporaryNextTo(destination), destination);
                    !replaced)
                    return recordNotReplaced(source, destination, ErrorType::CannotCreateSymlink, replaced.error());
            }
            else if (const auto copied = Utility::copyLink(source, destination); !copied)
                return recordFailure(source, ErrorType::CannotCreateSymlink, copied.error());
            noteCopied();
            ++entriesDone_;
            return;
        }
        case NoFollowKind::Directory:
        {
            if (destinationKind != NoFollowKind::Missing && destinationKind != NoFollowKind::Directory)
                return refuseReplacing();
            if (destinationKind == NoFollowKind::Missing && !std::filesystem::create_directory(destination, error) &&
                error)
                return recordFailure(destination, ErrorType::CannotCreateDirectory, error);
            // Mounted at both places. Its files would replace themselves and be removed then.
            const bool isItself = destinationKind == NoFollowKind::Directory &&
                (std::filesystem::equivalent(source, destination, error) ||
                    (!error && options_.move && showsUpIn(source, destination)));
            if (error)
                return recordFailure(source, ErrorType::FileStatFailed, error);
            if (isItself)
                return recordFailure(
                    source, Error{.type = ErrorType::CopyIntoItself, .extraInfo = "the destination is the item itself"}
                );
            rememberSource(source, kind, false);
            if (destinationKind == NoFollowKind::Missing)
                noteCopied();
            std::filesystem::directory_iterator iterator{source, error};
            if (error)
                return recordFailure(source, ErrorType::DirectoryUnreadable, error);
            directories_.push_back({
                .source = source,
                .destination = destination,
                .iterator = std::move(iterator),
                .created = destinationKind == NoFollowKind::Missing,
            });
            return;
        }
        case NoFollowKind::Other:
        {
            if (destinationKind == NoFollowKind::Directory)
                return refuseReplacing();
            if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(source, error)) || error)
                return recordFailure(
                    source,
                    Error{
                        .type = ErrorType::OperationNotPossibleOnFileType,
                        .extraInfo = "only files, directories and links are copied",
                    }
                );
            if (destinationKind != NoFollowKind::Missing && replacesItself(source, destination))
                return;
            rememberSource(source, kind, destinationKind != NoFollowKind::Missing);
            return startFile(source, destination, replace);
        }
    }
}

void LocalCopyOperation::startFile(
    std::filesystem::path const& source,
    std::filesystem::path const& destination,
    bool mayReplace
)
{
    std::error_code error{};
    const auto size = std::filesystem::file_size(source, error);
    file_.emplace(
        FileCopy{
            .source = source,
            .destination = destination,
            .partial = temporaryNextTo(destination),
            .mayReplace = mayReplace,
            .total = error ? 0u : size,
        }
    );
    file_->input.open(source, std::ios::binary);
    if (!file_->input)
    {
        recordFailure(source, Error{.type = ErrorType::OpenFailure, .extraInfo = streamFailure()});
        return discardFile();
    }
    file_->output.open(file_->partial, std::ios::binary | std::ios::trunc);
    if (!file_->output)
    {
        recordFailure(destination, Error{.type = ErrorType::OpenFailure, .extraInfo = streamFailure()});
        return discardFile();
    }
}

bool LocalCopyOperation::continueFile(std::chrono::steady_clock::time_point deadline)
{
    buffer_.resize(std::max<std::size_t>(options_.chunkSize, 1u));
    do
    {
        file_->input.read(buffer_.data(), static_cast<std::streamsize>(buffer_.size()));
        const auto read = file_->input.gcount();
        if (read > 0)
        {
            file_->output.write(buffer_.data(), read);
            if (!file_->output)
            {
                recordFailure(file_->destination, Error{.type = ErrorType::CopyFailed, .extraInfo = streamFailure()});
                discardFile();
                return true;
            }
            file_->copied += static_cast<std::uint64_t>(read);
            file_->unflushed += static_cast<std::uint64_t>(read);
            bytesDone_ += static_cast<std::uint64_t>(read);
        }
        // In parts, so that a slow drive does not hold up a cancel at the end of a large file.
        if (options_.move && file_->unflushed >= flushInterval && file_->output.flush() && !flushFile())
            return true;
        if (file_->input.eof())
        {
            // The standard library of macOS and Windows reports a read error as the end of the file.
            if (file_->copied < file_->total)
            {
                recordFailure(
                    file_->source,
                    Error{
                        .type = ErrorType::SourceFileNotGood,
                        .extraInfo = fmt::format("only {} of {} bytes could be read", file_->copied, file_->total),
                    }
                );
                discardFile();
                return true;
            }
            finishFile();
            return true;
        }
        if (!file_->input)
        {
            recordFailure(file_->source, Error{.type = ErrorType::SourceFileNotGood, .extraInfo = streamFailure()});
            discardFile();
            return true;
        }
    } while (std::chrono::steady_clock::now() < deadline);
    return false;
}

void LocalCopyOperation::finishFile()
{
    file_->input.close();
    file_->output.close();
    if (!file_->output)
    {
        recordFailure(file_->destination, Error{.type = ErrorType::CopyFailed, .extraInfo = streamFailure()});
        return discardFile();
    }
    // Before its permissions may forbid that.
    if (options_.move && !flushFile())
        return;

    std::error_code error{};
    const auto status = std::filesystem::status(file_->source, error);
    if (!error)
        std::filesystem::permissions(file_->partial, status.permissions(), error);
    if (error)
        Log::warn(
            "LocalCopyOperation: The permissions of '{}' were not copied: {}",
            shownPath(file_->destination),
            Utility::errorMessage(error)
        );
    const auto modified = std::filesystem::last_write_time(file_->source, error);
    if (!error)
        std::filesystem::last_write_time(file_->partial, modified, error);
    if (error)
        Log::warn(
            "LocalCopyOperation: The modification time of '{}' was not copied: {}",
            shownPath(file_->destination),
            Utility::errorMessage(error)
        );

    if (const auto kept = Utility::copyAttributes(file_->source, file_->partial, options_.move); !kept)
        Log::warn(
            "LocalCopyOperation: The attributes of '{}' were not copied: {}",
            shownPath(file_->destination),
            Utility::errorMessage(kept.error())
        );

    if (!file_->mayReplace)
    {
        // Another program may have written a file there meanwhile.
        if (const auto renamed = Utility::renameNoReplace(file_->partial, file_->destination); !renamed)
        {
            const bool exists = renamed.error() == std::errc::file_exists;
            recordFailure(
                file_->destination, exists ? ErrorType::FileExists : ErrorType::RenameFailure, renamed.error()
            );
            return discardFile();
        }
        noteCopied();
        ++entriesDone_;
        file_.reset();
        return;
    }
    const auto destinationKind = Utility::noFollowKindOf(file_->destination, error);
    if (const auto renamed = renameOver(file_->partial, file_->destination, destinationKind); !renamed)
    {
        recordNotReplaced(file_->destination, file_->destination, ErrorType::RenameFailure, renamed.error());
        return discardFile();
    }
    noteCopied();
    ++entriesDone_;
    file_.reset();
}

void LocalCopyOperation::discardFile()
{
    if (!file_)
        return;
    file_->input.close();
    file_->output.close();
    std::error_code error{};
    Utility::removeNoFollow(file_->partial, error);
    // The file is not copied, its bytes no longer count as done.
    bytesDone_ -= std::min(bytesDone_, file_->copied);
    file_.reset();
}

void LocalCopyOperation::leaveDirectory()
{
    const auto frame = std::move(directories_.back());
    directories_.pop_back();
    ++entriesDone_;
    if (!frame.created)
        ++entriesMerged_;
    if (frame.holdsCopies)
        flushDirectory(frame.destination);
    // An existing directory that was merged into keeps its own permissions.
    if (!frame.created)
        return;
    // A read only source directory is copied as such, once its content is written.
    std::error_code error{};
    const auto status = std::filesystem::status(frame.source, error);
    if (!error)
        std::filesystem::permissions(frame.destination, status.permissions(), error);
    if (error)
        Log::warn(
            "LocalCopyOperation: The permissions of '{}' were not copied: {}",
            shownPath(frame.destination),
            Utility::errorMessage(error)
        );
}

void LocalCopyOperation::recordFailure(std::filesystem::path const& path, ErrorType type, std::error_code const& error)
{
    recordFailure(path, Error{.type = type, .extraInfo = Utility::errorMessage(error)});
}

void LocalCopyOperation::recordNotReplaced(
    std::filesystem::path const& source,
    std::filesystem::path const& destination,
    ErrorType type,
    Utility::ReplaceError const& error
)
{
    auto reason = Utility::errorMessage(error.error);
    if (error.keptAs)
        reason += fmt::format(". The previous '{}' is kept as '{}'", shownPath(destination), shownPath(*error.keptAs));
    recordFailure(source, Error{.type = type, .extraInfo = std::move(reason)});
}

void LocalCopyOperation::recordFailure(std::filesystem::path const& path, Error error)
{
    entryHadFailure_ = true;
    ++failureCount_;
    if (failedEntries_.size() >= maximumListedFailures)
        return;
    const auto pathText = shownPath(path);
    // The card lists it.
    Log::error(Log::Toast::Skip, "LocalCopyOperation: '{}' failed: {}", pathText, error.toString());
    failedEntries_.emplace_back(pathText, std::move(error));
    if (failedEntries_.size() == maximumListedFailures)
        Log::error(Log::Toast::Skip, "LocalCopyOperation: Further failures are counted, not listed.");
}

void LocalCopyOperation::reportProgress(bool final)
{
    const auto now = std::chrono::steady_clock::now();
    if (!final && now - lastProgress_ < options_.progressInterval)
        return;
    lastProgress_ = now;
    if (phase_ == Phase::Scan)
    {
        const auto entries = countedEntries_ + (walk_ ? walk_->entries() : 0);
        const auto bytes = countedBytes_ + (walk_ ? walk_->bytes() : 0);
        return options_.scanProgress(bytes, entries);
    }
    options_.progress(currentProgress());
}

std::uint64_t LocalCopyOperation::entriesLeftToScan() const
{
    if (phase_ != Phase::Prepare && phase_ != Phase::Scan)
        return 0u;
    const auto isPreparing = phase_ == Phase::Prepare;
    const auto prepared = prepared_ | std::views::drop(isPreparing ? 0u : entryIndex_);
    const auto unprepared = isPreparing ? options_.entries.size() - entryIndex_ : 0u;
    return unprepared + static_cast<std::uint64_t>(std::ranges::count(prepared, false, &PreparedEntry::settled));
}

LocalCopyOperation::Progress LocalCopyOperation::currentProgress() const
{
    const auto left = entriesLeftToScan();
    return Progress{
        .currentItem = lastItem_,
        .entriesDone = entriesDone_,
        .entriesTotal = std::max<std::uint64_t>(countedEntries_ + left, entriesDone_),
        .bytesDone = bytesDone_,
        .bytesTotal = std::max(countedBytes_, bytesDone_),
        .currentFile = file_ ? std::optional{shownPath(file_->destination)} : std::nullopt,
        .fileBytesDone = file_ ? file_->copied : 0u,
        .fileBytesTotal = file_ ? file_->total : 0u,
    };
}

std::expected<void, LocalCopyOperation::Error> LocalCopyOperation::cancel(bool adoptCancelState)
{
    discardFile();
    directories_.clear();
    walk_.reset();
    if (!adoptCancelState)
        return {};
    state_ = OperationState::Canceled;
    const bool startedCopying = phase_ == Phase::Copy || phase_ == Phase::RemoveSource;
    if (!startedCopying && entriesDone_ == 0u)
        return {};
    // What arrived since the last progress counts too, and what is in the renamed directories.
    const auto deadline = std::chrono::steady_clock::now() + options_.cancelBudget;
    while (startedCopying && !countRenamed(deadline) && std::chrono::steady_clock::now() < deadline)
    {}
    walk_.reset();
    auto progress = currentProgress();
    progress.isWhatArrived = true;
    options_.progress(progress);
    return {};
}

PathClaims::Uses LocalCopyOperation::uses() const
{
    using enum PathClaims::Purpose;
    PathClaims::Uses uses{};
    uses.reserve(2u * options_.entries.size());
    for (auto const& entry : options_.entries)
    {
        std::error_code error{};
        const auto source = Utility::extendedLengthPath(withoutTrailingSeparator(entry.source.native()));
        const auto kind = Utility::noFollowKindOf(source, error);
        // A file is replaced in one step, its copy need not wait for who writes it.
        const bool withContent = error || kind == Utility::NoFollowKind::Directory;
        uses.push_back(use(entry.source, options_.move ? Move : Read, withContent));
        // The other copy next to the source gets a name of its own.
        if (entry.destination.toUtf8() != entry.source.toUtf8())
            uses.push_back(use(entry.destination, Write, withContent));
    }
    return uses;
}
