#include <backend/sftp/compared_state_check.hpp>
#include <backend/sftp/local_file_problem.hpp>
#include <backend/sftp/upload_operation.hpp>
#include <backend/sftp/resume_check.hpp>
#include <paths/native.hpp>
#include <persistence/state/sftp_options.hpp>
#include <remote_io/remote_file_system_helpers.hpp>

#include <log/log.hpp>
#include <utility/checked_symlink_status.hpp>
#include <utility/error_message.hpp>
#include <utility/permissions.hpp>

#include <fmt/format.h>
#include <gimo.hpp>
#include <gimo_ext/std-expected.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <future>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <tuple>
#include <utility>

namespace
{
    /** @brief The longest file name most servers take, NAME_MAX. */
    constexpr std::size_t maxFileNameBytes{255u};

    /**
     * @brief What the regular file at @p path is like now, nothing when that cannot be read.
     */
    std::optional<UploadOperation::SentSource> sourceStateOf(std::filesystem::path const& path)
    {
        std::error_code sizeError{};
        const auto size = std::filesystem::file_size(path, sizeError);
        std::error_code timeError{};
        const auto modified = std::filesystem::last_write_time(path, timeError);
        if (sizeError || timeError)
            return std::nullopt;
        return UploadOperation::SentSource{.size = static_cast<std::uint64_t>(size), .modified = modified};
    }

    /**
     * @brief The error of a local file that could not be inspected, opened or read, with what @p cause says about it.
     *        Without a cause the problem is Other.
     */
    Operation::Error localFileError(SharedData::OperationErrorType type, std::error_code const& cause)
    {
        return Operation::Error{
            .type = type,
            .extraInfo = cause ? std::optional<std::string>{Utility::errorMessage(cause)} : std::nullopt,
            .localProblem = localFileProblemOf(cause),
        };
    }

    /**
     * @brief Whether @p error tells of the connection, not of the file: Busy, a lost, missing, refused or unsecured
     *        connection, a timeout, a cancel or a session that is gone.
     */
    bool isConnectionFailure(RemoteIo::RemoteError const& error)
    {
        using enum RemoteIo::RemoteErrorKind;
        constexpr std::array connectionKinds{
            Busy, NoConnection, NoSecureConnection, ConnectionLost, ConnectionLimit, TimedOut, Cancelled
        };
        return std::ranges::contains(connectionKinds, error.kind) ||
            error.wrapperError == RemoteIo::WrapperErrors::OwnerNull ||
            error.wrapperError == RemoteIo::WrapperErrors::SharedPtrDestroyed;
    }
}

UploadOperation::UploadOperation(std::weak_ptr<RemoteIo::IRemoteFileSystem> fileSystem, UploadOperationOptions options)
    : Operation{}
    , fileSystem_{std::move(fileSystem)}
    , fileStream_{}
    , options_{std::move(options)}
    , source_{}
{
    options_.tempFileSuffix = Persistence::effectiveTempFileSuffix(options_.tempFileSuffix);
    if (options_.content)
    {
        options_.tryContinue = false;
        options_.adoptPartialOf.reset();
        options_.unsafeFastMode = {};
        options_.onSent = {};
        options_.inheritPermissions = false;
        options_.sourceMayVanish = false;
        options_.tempFileSuffix = ".save" + options_.tempFileSuffix;
    }
    remotePath_ = options_.remotePath;
    if (!options_.localPath.empty())
        localNativePath_ = options_.localPath.native();
    tempPath_ = remotePath_.withFilenameSuffix(options_.tempFileSuffix).value_or(Paths::RemotePath{});
}

UploadOperation::~UploadOperation()
{
    std::ignore = cancel(false);
    waitForStrandTasks(strand());
}

RemoteIo::ProcessingStrand* UploadOperation::strand() const
{
    return strandOf(fileSystem_);
}

void UploadOperation::pause(bool doPause)
{
    if (asyncTransferContext_)
        asyncTransferContext_->pause(doPause);
}

std::expected<UploadOperation::WorkStatus, UploadOperation::Error> UploadOperation::work()
{
    const auto fileSystem = openSession(fileSystem_);
    if (!fileSystem)
        return enterErrorState<WorkStatus>(channelClosedError());
    auto fut = fileSystem->performPromise(
        [this]()
        {
            return workInStrand();
        }
    );
    if (fut.wait_for(options_.futureTimeout) != std::future_status::ready)
    {
        Log::error(options_.failureToast, "UploadOperation: work umbrella timed out.");
        return enterErrorState<WorkStatus>({.type = ErrorType::FutureTimeout});
    }
    return fut.get();
}

std::expected<UploadOperation::WorkStatus, UploadOperation::Error> UploadOperation::workInStrand()
{
    using enum OperationState;

    const auto fileSystem = openSession(fileSystem_);
    if (!fileSystem && !hasEnded())
        return enterErrorState<WorkStatus>(channelClosedError());

    switch (state_)
    {
        case (NotStarted):
        {
            state_ = Preparing;
            [[fallthrough]];
        }
        case (Preparing):
        {
            if (awaitsConnection())
                return WorkStatus::Waiting;
            if (options_.sourceMayVanish && sourceIsGone())
            {
                Log::info("UploadOperation: '{}' is gone, nothing to upload.", options_.localPath.toUtf8());
                // Ends without a transfer, so its owner does not take the destination for uploaded.
                state_ = Canceled;
                options_.progressCallback(1, 1, 1, 0);
                return WorkStatus::Complete;
            }
            if (const auto waiting = awaitTurn(); waiting)
                return *waiting;
            if (const auto opened = openLocalSource(); !opened)
                return enterErrorState<WorkStatus>(opened.error());
            if (!isSymlink_)
            {
                const auto prepareResult = prepareInStrand(*fileSystem);
                // Prepared again from the start once a connection is free, without the buffer meanwhile.
                if (!prepareResult.has_value() && waitsForConnection(prepareResult.error()))
                {
                    buffer_ = {};
                    return awaitConnection();
                }
                if (!prepareResult.has_value())
                {
                    Log::log(
                        failureLevelOf(prepareResult.error()),
                        options_.failureToast,
                        "UploadOperation: Failed to prepare operation: {}",
                        prepareResult.error().toString()
                    );
                    return enterErrorState<WorkStatus>(prepareResult.error());
                }
            }
            state_ = Prepared;
            [[fallthrough]];
        }
        case (Prepared):
        {
            state_ = Running;
            if (isSymlink_ && options_.symlinkHandling != Persistence::SymlinkHandling::FollowSymlink)
            {
                const auto result = handleSymlinkInStrand(*fileSystem);
                if (!result.has_value())
                {
                    Log::error(
                        options_.failureToast,
                        "UploadOperation: Failed to handle symlink: {}",
                        result.error().toString()
                    );
                    return enterErrorState<WorkStatus>(result.error());
                }
                Log::info("UploadOperation: Symlink handled, no file to upload.");
                if (options_.symlinkHandling != Persistence::SymlinkHandling::SkipSymlink)
                    leaveArrivedInStrand(*fileSystem);
                state_ = Completed;
                // to show 100%
                options_.progressCallback(1, 1, 1, 0);
                return WorkStatus::Complete;
            }
            if (options_.bigFileOptimized)
            {
                auto stream = fileStream_.lock();
                if (!stream)
                {
                    Log::error(options_.failureToast, "UploadOperation: File stream expired.");
                    return enterErrorState<WorkStatus>({.type = ErrorType::FileStreamExpired});
                }
                const auto contextResult = stream->writeAsyncInStrand(
                    static_cast<RemoteIo::IRemoteFileStream::SignedSizeType>(leftToUpload_),
                    buffer_.data(),
                    buffer_.size(),
                    [this](RemoteIo::IRemoteFileStream::SignedSizeType bytesRead)
                    {
                        return commitFileToBuffer(bytesRead);
                    }
                );
                if (!contextResult.has_value())
                {
                    Log::error(
                        options_.failureToast,
                        "UploadOperation: Failed to start async read: {}",
                        contextResult.error().toString()
                    );
                    return enterErrorState<WorkStatus>(
                        {.type = ErrorType::SftpError, .remoteError = contextResult.error()}
                    );
                }
                asyncTransferContext_ = contextResult.value();
                observeTransfer(*asyncTransferContext_);
            }
            [[fallthrough]];
        }
        case (Running):
        {
            if (!options_.bigFileOptimized)
            {
                const auto permitted =
                    permittedContent(fileSystem_, RemoteIo::TransferDirection::Upload, nextWriteBytes());
                if (!permitted)
                    return WorkStatus::Waiting;
                const auto result = writeOnceInStrand(*permitted);
                if (!result.has_value())
                {
                    Log::error(
                        options_.failureToast, "UploadOperation: Failed to write file: {}", result.error().toString()
                    );
                    return enterErrorState<WorkStatus>(result.error());
                }
                if (result.value())
                {
                    return WorkStatus::MoreWork;
                }
                // No More to write?
                else
                {
                    state_ = Finalizing;
                    [[fallthrough]];
                }
            }
            else
            {
                if (asyncTransferContext_->hasEnded())
                {
                    if (asyncTransferContext_->outcome() != RemoteIo::AsyncTransferContext::Outcome::Completed)
                    {
                        auto error = readFailure_.value_or(asyncTransferError(*asyncTransferContext_));
                        partHasGaps_ =
                            error.remoteError && error.remoteError->kind == RemoteIo::RemoteErrorKind::Truncated;
                        return enterErrorState<WorkStatus>(std::move(error));
                    }
                    leftToUpload_ = 0;
                    options_.progressCallback(0ull, totalSize_, totalSize(), asyncTransferContext_->bytesPerSecond());
                    state_ = Finalizing;
                    [[fallthrough]];
                }
                else
                {
                    options_.progressCallback(
                        0ull,
                        totalSize_,
                        totalSize_ - leftToUpload_ +
                            static_cast<std::size_t>(asyncTransferContext_->bytesTransferred()),
                        asyncTransferContext_->bytesPerSecond()
                    );
                    return WorkStatus::Waiting;
                }
            }
        }
        case (Finalizing):
        {
            source_.close();
            const auto finalizeResult = finalizeInStrand(*fileSystem);
            if (!finalizeResult.has_value())
            {
                Log::log(
                    failureLevelOf(finalizeResult.error()),
                    options_.failureToast,
                    "UploadOperation: Failed to finalize operation: {}",
                    finalizeResult.error().toString()
                );
                return enterErrorState<WorkStatus>(finalizeResult.error());
            }
            leaveArrivedInStrand(*fileSystem);
            state_ = Completed;
            Log::debug("UploadOperation: Operation completed successfully.");
            return WorkStatus::Complete;
        }
        case (Completed):
        {
            Log::warn("UploadOperation: Operation already completed.");
            // Dont enter error state here, it would overwrite the success state.
            return std::unexpected(Error{.type = ErrorType::CannotWorkCompletedOperation});
        }
        case (Failed):
        {
            Log::warn("UploadOperation: Operation already failed.");
            // Do not enter error state here, it would overwrite the error state.
            return std::unexpected(Error{.type = ErrorType::CannotWorkFailedOperation});
        }
        case (Canceled):
        {
            Log::warn("UploadOperation: Operation was canceled.");
            // Do not enter error state here, it would overwrite the cancel state.
            return std::unexpected(Error{.type = ErrorType::CannotWorkCanceledOperation});
        }
        case (PartialSuccess):
        {
            Log::warn("UploadOperation: Operation completed with partial success.");
            // Do not enter error state here, it would overwrite the partial success state.
            return std::unexpected(Error{.type = ErrorType::CannotWorkCompletedOperation});
        }
    }
    Log::error(options_.failureToast, "UploadOperation: Unknown operation state: {}", static_cast<int>(state_));
    return enterErrorState<WorkStatus>({.type = ErrorType::UnknownWorkState});
}

RemoteIo::IRemoteFileStream::SignedSizeType
UploadOperation::commitFileToBuffer(RemoteIo::IRemoteFileStream::SignedSizeType bytes)
{
    const auto wanted = std::min(buffer_.size(), static_cast<std::size_t>(std::max<decltype(bytes)>(bytes, 0)));
    const auto readCount = source_.read(std::span{buffer_.data(), wanted});
    if (readCount != wanted)
    {
        Log::error(options_.failureToast, "UploadOperation write cycle stopped: the source ended early.");
        // Ends the transfer, the next work step fails with it. An error state entered here would not reach the owner.
        readFailure_ = localFileError(ErrorType::SourceFileNotGood, source_.lastError());
        return -1;
    }
    return static_cast<RemoteIo::IRemoteFileStream::SignedSizeType>(readCount);
}

std::expected<void, UploadOperation::Error> UploadOperation::handleSymlink()
{
    const auto fileSystem = openSession(fileSystem_);
    if (!fileSystem)
        return std::unexpected(channelClosedError());
    auto fut = fileSystem->performPromise(
        [this]() -> std::expected<void, Error>
        {
            const auto fileSystem = openSession(fileSystem_);
            if (!fileSystem)
                return std::unexpected(channelClosedError());
            return handleSymlinkInStrand(*fileSystem);
        }
    );
    if (fut.wait_for(options_.futureTimeout) != std::future_status::ready)
    {
        Log::error(options_.failureToast, "UploadOperation: handleSymlink umbrella timed out.");
        return std::unexpected(Error{.type = ErrorType::FutureTimeout});
    }
    return fut.get();
}

std::expected<void, UploadOperation::Error>
UploadOperation::handleSymlinkInStrand(RemoteIo::IRemoteFileSystem& fileSystem)
{
    if (options_.symlinkHandling == Persistence::SymlinkHandling::SkipSymlink)
    {
        Log::info("UploadOperation: Skipping symlink as per options: {}.", options_.localPath.toUtf8());
        leftSomethingOut_ = true;
        return {};
    }

    std::error_code readError{};
    const auto target = std::filesystem::read_symlink(localNativePath_, readError);
    if (readError)
    {
        Log::error(
            options_.failureToast,
            "UploadOperation: Cannot read the symlink '{}': {}.",
            options_.localPath.toUtf8(),
            Utility::errorMessage(readError)
        );
        return std::unexpected(localFileError(ErrorType::FileStatFailed, readError));
    }
    const auto targetText = Paths::checkedNativeToUtf8(target);
    if (!targetText)
    {
        Log::error(
            options_.failureToast,
            "UploadOperation: The symlink '{}' points to a name that is not UTF-8.",
            options_.localPath.toUtf8()
        );
        return std::unexpected(Error{.type = ErrorType::InvalidName, .extraInfo = targetText.error().toString()});
    }

    if (options_.createMissingDirectories)
    {
        if (auto res = ensureRemoteDirectoryExistsInStrand(fileSystem, *remotePath_.parent()); !res.has_value())
            return std::unexpected(res.error());
    }

    // The link is created under the temp name and renamed into place, so an existing destination is
    // never removed before its replacement exists.
    std::ignore = fileSystem.inStrand(RemoteIo::RemoveFile{.path = tempPath_});
    const auto result = fileSystem.inStrand(RemoteIo::CreateSymLink{.target = *targetText, .linkPath = tempPath_});
    if (!result.has_value())
    {
        Log::error(
            options_.failureToast,
            "UploadOperation: Failed to create symlink at '{}': {}.",
            tempPath_.value(),
            result.error().message
        );
        return std::unexpected(Error{.type = ErrorType::SftpError, .remoteError = result.error()});
    }

    auto moved = moveIntoPlaceInStrand(fileSystem, SharedData::FileType::Symlink);
    if (!moved.has_value())
    {
        std::ignore = fileSystem.inStrand(RemoteIo::RemoveFile{.path = tempPath_});
        return std::unexpected(std::move(moved).error());
    }
    return {};
}

std::expected<bool, UploadOperation::Error> UploadOperation::writeOnce()
{
    const auto fileSystem = openSession(fileSystem_);
    if (!fileSystem)
        return enterErrorState<bool>(channelClosedError());
    auto fut = fileSystem->performPromise(
        [this]()
        {
            return writeOnceInStrand(nextWriteBytes());
        }
    );
    if (fut.wait_for(options_.futureTimeout) != std::future_status::ready)
    {
        Log::error(options_.failureToast, "UploadOperation: writeOnce umbrella timed out.");
        return enterErrorState<bool>({.type = ErrorType::FutureTimeout});
    }
    return fut.get();
}

std::size_t UploadOperation::nextWriteBytes() const
{
    return std::min(buffer_.size(), leftToUpload_);
}

std::expected<bool, UploadOperation::Error> UploadOperation::writeOnceInStrand(std::size_t bytes)
{
    if (state_ < OperationState::Prepared)
    {
        Log::error(options_.failureToast, "UploadOperation: Operation not prepared.");
        return enterErrorState<bool>({.type = ErrorType::OperationNotPrepared});
    }

    if (!source_.isOpen())
    {
        Log::error(options_.failureToast, "UploadOperation: File is not open.");
        return enterErrorState<bool>({.type = ErrorType::OpenFailure});
    }

    auto stream = fileStream_.lock();
    if (!stream)
    {
        Log::error(options_.failureToast, "UploadOperation: File stream expired.");
        return enterErrorState<bool>({.type = ErrorType::FileStreamExpired});
    }

    const auto readCount = source_.read(std::span{buffer_.data(), std::min(bytes, nextWriteBytes())});
    if (readCount > leftToUpload_)
    {
        Log::error(options_.failureToast, "UploadOperation: Read more data than expected.");
        return enterErrorState<bool>({.type = ErrorType::ImplementationError});
    }
    if (readCount == 0 && leftToUpload_ > 0)
    {
        Log::error(options_.failureToast, "UploadOperation: The local file ended before its expected size was read.");
        return enterErrorState<bool>(localFileError(ErrorType::SourceFileNotGood, source_.lastError()));
    }
    leftToUpload_ -= readCount;

    const auto result = stream->writeInStrand(std::string_view{buffer_.data(), readCount});
    if (!result.has_value())
    {
        Log::error(
            options_.failureToast, "UploadOperation: Failed to write to remote file: {}", result.error().message
        );
        return enterErrorState<bool>({.type = ErrorType::SftpError, .remoteError = result.error()});
    }
    contentMoved(readCount);

    options_.progressCallback(0, totalSize_, totalSize_ - leftToUpload_, 0);

    return leftToUpload_ > 0;
}

std::expected<void, UploadOperation::Error>
UploadOperation::openOrAdoptFileInStrand(RemoteIo::IRemoteFileSystem& fileSystem)
{
    if (checksDestinationFirst())
    {
        if (const auto missing = requireMissingDestinationInStrand(fileSystem); !missing)
            return missing;
    }

    // Checked before anything is sent too, not only before the destination is replaced.
    if (const auto unchanged = requireExpectedDestinationInStrand(fileSystem); !unchanged)
        return unchanged;
    if (options_.adoptPartialOf)
        takeOverPartialFileInStrand(fileSystem);
    const auto tempResult = RemoteIo::probeEntryInStrand(fileSystem, tempPath_, RemoteIo::ProbeFor::File);

    const auto perms = remoteFilePerms();

    // Adoption mechanic for temp file parts:
    if (tempResult.has_value() && tempResult->size > static_cast<std::uint64_t>(leftToUpload_))
    {
        Log::debug("UploadOperation: Remote temp file is larger than local file, do not adopt file.");
    }
    else if (tempResult.has_value() && options_.tryContinue && !otherSourceWrotePartialFile())
    {
        const auto belongs = tempBelongsToSourceInStrand(fileSystem, *tempResult);
        if (!belongs)
            return std::unexpected(belongs.error());
        if (*belongs)
            return continueTemporaryFileInStrand(fileSystem, tempResult->size, perms);
        Log::info(
            "UploadOperation: Remote temp file '{}' is not a part of this source, starting over.", tempPath_.value()
        );
    }

    if (options_.createMissingDirectories)
    {
        if (auto res = ensureRemoteDirectoryExistsInStrand(fileSystem, *tempPath_.parent()); !res.has_value())
            return std::unexpected(res.error());
    }

    // Open temp file part regularly, freshly:
    Log::debug("UploadOperation: Starting new upload to '{}'.", tempPath_.value());
    const auto openResult = fileSystem.inStrand(wakingOpen(
        tempPath_, RemoteIo::OpenMode::Write | RemoteIo::OpenMode::Create | RemoteIo::OpenMode::Truncate, perms
    ));
    if (!openResult.has_value())
    {
        return std::unexpected(loggedOpenFailure(
            {.type = ErrorType::SftpError, .remoteError = openResult.error()},
            "UploadOperation: Failed to open remote file for upload",
            options_.failureToast
        ));
    }

    fileStream_ = openResult.value();
    openedTemporaryFile_ = true;
    writesPartialFile();

    return {};
}

std::expected<void, UploadOperation::Error>
UploadOperation::openDestinationInStrand(RemoteIo::IRemoteFileSystem& fileSystem)
{
    if (options_.createMissingDirectories)
    {
        if (auto res = ensureRemoteDirectoryExistsInStrand(fileSystem, *remotePath_.parent()); !res.has_value())
            return std::unexpected(res.error());
    }

    // Without an exclusive create the destination is checked first, another writer may still create it in between. A
    // file system that cannot check takes uploads only in this mode and gets the destination overwritten.
    const auto capabilities = fileSystem.capabilities();
    const auto rule = replaceRule();
    if (rule.onlyAwaited)
    {
        if (const auto unchanged = requireExpectedDestinationInStrand(fileSystem); !unchanged)
            return unchanged;
    }
    const auto exclusive = !rule.mayReplace && capabilities.exclusiveCreate;
    if (!rule.mayReplace && !exclusive && capabilities.probeEntries)
    {
        if (const auto missing = requireMissingDestinationInStrand(fileSystem); !missing)
            return missing;
    }

    using enum RemoteIo::OpenMode;
    Log::debug("UploadOperation: Starting unsafe fast upload to '{}'.", remotePath_.value());
    const auto openResult = fileSystem.inStrand(
        wakingOpen(remotePath_, Write | Create | (exclusive ? Exclusive : Truncate), remoteFilePerms())
    );
    if (!openResult.has_value())
    {
        Error error{.type = ErrorType::SftpError, .remoteError = openResult.error()};
        // Servers of SFTP version 3 refuse an exclusive open of an existing file with a plain failure.
        if (!waitsForConnection(error) && exclusive &&
            fileSystem.inStrand(RemoteIo::Lstat{.path = remotePath_}).has_value())
            return std::unexpected(destinationExists());
        return std::unexpected(loggedOpenFailure(
            std::move(error), "UploadOperation: Failed to open remote file for upload", options_.failureToast
        ));
    }

    fileStream_ = openResult.value();
    openedDestination_ = true;
    return {};
}

bool UploadOperation::checksDestinationFirst() const
{
    if (replaceRule().mayReplace)
        return false;
    return !options_.uncheckedUpToBytes || totalSize_ > *options_.uncheckedUpToBytes;
}

std::expected<void, UploadOperation::Error>
UploadOperation::requireExpectedDestinationInStrand(RemoteIo::IRemoteFileSystem& fileSystem) const
{
    const auto rule = replaceRule();
    return ComparedStateCheck::requireUnchangedRemoteInStrand(fileSystem, remotePath_, rule.expected) >>=
        gimo::or_map_error(
            [&rule](Error error)
            {
                return rule.explain(std::move(error));
            }
        );
}

std::expected<void, UploadOperation::Error>
UploadOperation::moveIntoPlaceInStrand(RemoteIo::IRemoteFileSystem& fileSystem, SharedData::FileType sourceType) const
{
    const auto rule = replaceRule();
    return ComparedStateCheck::moveRemoteIntoPlaceInStrand(
               fileSystem,
               tempPath_,
               remotePath_,
               rule.mayReplace,
               Persistence::asideFileSuffix(options_.tempFileSuffix),
               sourceType,
               rule.expected,
               options_.failureToast
           ) >>=
        gimo::or_map_error(
            [&rule](Error error)
            {
                return rule.explain(std::move(error));
            }
        );
}

void UploadOperation::leaveArrivedInStrand(RemoteIo::IRemoteFileSystem& fileSystem)
{
    leaveArrived(
        [this, &fileSystem]()
        {
            return ComparedStateCheck::knownRemoteStateInStrand(fileSystem, remotePath_);
        }
    );
}

std::expected<void, UploadOperation::Error>
UploadOperation::requireMissingDestinationInStrand(RemoteIo::IRemoteFileSystem& fileSystem) const
{
    const auto existing = RemoteIo::probeEntryInStrand(fileSystem, remotePath_);
    if (existing.has_value())
        return std::unexpected(destinationExists());
    if (existing.error().kind == RemoteIo::RemoteErrorKind::NoSuchFile)
        return {};
    Log::error(
        options_.failureToast,
        "UploadOperation: Failed to check the remote file to upload to: {}",
        existing.error().message
    );
    return std::unexpected(Error{.type = ErrorType::SftpError, .remoteError = existing.error()});
}

UploadOperation::Error UploadOperation::uncheckableDestination(Paths::RemotePath const& path, Log::Toast toast)
{
    Log::error(toast, "UploadOperation: The server cannot check '{}' before an upload.", path.value());
    return Error{
        .type = ErrorType::CannotCheckDestination,
        .extraInfo =
            "The server has no command to check for an existing file, MLST or SIZE. Only the unsafe fast mode "
            "uploads to it, replacing existing files",
    };
}

UploadOperation::Error UploadOperation::destinationExists() const
{
    Log::warn("UploadOperation: Remote file '{}' already exists and may not be overwritten.", remotePath_.value());
    return Error{.type = ErrorType::FileExists};
}

std::filesystem::perms UploadOperation::remoteFilePerms() const
{
    // The part never has more than the file it replaces.
    if (options_.content)
        return contentPermissions_;
    // Permissions of what is uploaded: the target of a followed symlink, not the link.
    std::error_code statusError{};
    const auto status = std::filesystem::status(localNativePath_, statusError);
    return determinePerms(statusError ? std::filesystem::perms::unknown : Utility::localPermissions(status));
}

Paths::RemotePath const& UploadOperation::writtenPath() const
{
    return unsafeFast_ ? remotePath_ : tempPath_;
}

void UploadOperation::takeOverPartialFileInStrand(RemoteIo::IRemoteFileSystem& fileSystem)
{
    const auto partial = options_.adoptPartialOf->withFilenameSuffix(options_.tempFileSuffix);
    if (!partial || *partial == tempPath_ ||
        RemoteIo::probeEntryInStrand(fileSystem, tempPath_, RemoteIo::ProbeFor::File).has_value())
        return;
    // Another upload may write it by now. Nobody starts to while it is moved.
    const auto turn = turnFor(*options_.adoptPartialOf, *partial);
    if (turn && !turn->hasCome())
        return;
    if (options_.createMissingDirectories)
    {
        if (const auto created = ensureRemoteDirectoryExistsInStrand(fileSystem, *tempPath_.parent()); !created)
            return;
    }
    if (const auto renamed = RemoteIo::renameNoReplaceInStrand(fileSystem, *partial, tempPath_); renamed.has_value())
        Log::info("UploadOperation: continuing '{}' as '{}'.", partial->value(), tempPath_.value());
}

std::expected<void, UploadOperation::Error> UploadOperation::continueTemporaryFileInStrand(
    RemoteIo::IRemoteFileSystem& fileSystem,
    std::uint64_t tempSize,
    std::filesystem::perms permissions
)
{
    Log::debug("UploadOperation: Continuing upload to existing temp file.");

    const auto openResult = fileSystem.inStrand(wakingOpen(tempPath_, RemoteIo::OpenMode::Write, permissions));
    if (!openResult.has_value())
    {
        return std::unexpected(loggedOpenFailure(
            {.type = ErrorType::SftpError, .remoteError = openResult.error()},
            "UploadOperation: Failed to open remote file for continue",
            options_.failureToast
        ));
    }
    fileStream_ = openResult.value();
    openedTemporaryFile_ = true;
    writesPartialFile();

    auto stream = fileStream_.lock();
    if (!stream)
    {
        Log::error(options_.failureToast, "UploadOperation: File stream expired.");
        return std::unexpected(Error{.type = ErrorType::FileStreamExpired});
    }

    const auto seekResult = stream->seekInStrand(tempSize);
    if (!seekResult.has_value())
    {
        Log::error(
            options_.failureToast, "Failed to seek remote sftp file for continue: {}", seekResult.error().message
        );
        return std::unexpected(Error{.type = ErrorType::SftpError, .remoteError = seekResult.error()});
    }

    // Success! Continue upload from position.
    continued_ = true;
    leftToUpload_ -= static_cast<std::size_t>(tempSize);
    source_.seek(tempSize);
    return {};
}

std::expected<bool, UploadOperation::Error> UploadOperation::tempBelongsToSourceInStrand(
    RemoteIo::IRemoteFileSystem& fileSystem,
    RemoteIo::FileInformation const& temp
)
{
    // Another program's partial file or a part of an older version of the source must not be continued.
    if (temp.size == 0)
        return false;
    const CheckedPart part{
        .size = temp.size,
        .modified = temp.mtime,
        .modifiedNanoseconds = temp.mtimeNsec,
        .source = sourceBeforeOpening_,
    };
    // The open after the check may wait for the connection the check just gave back, checking again would take it.
    if (tailCheck_ && tailCheck_->first == part)
        return tailCheck_->second;
    const auto belongs = tailMatchesInStrand(fileSystem, temp.size);
    if (belongs)
        tailCheck_.emplace(part, *belongs);
    return belongs;
}

std::expected<bool, UploadOperation::Error>
UploadOperation::tailMatchesInStrand(RemoteIo::IRemoteFileSystem& fileSystem, std::uint64_t tempSize)
{
    // A failed connection says nothing about the file, starting over would throw the part away.
    const auto opened = fileSystem.inStrand(wakingOpen(tempPath_, RemoteIo::OpenMode::Read));
    if (!opened && isConnectionFailure(opened.error()))
        return std::unexpected(Error{.type = ErrorType::SftpError, .remoteError = opened.error()});
    if (!opened)
        return false;
    auto stream = opened->lock();
    if (!stream)
        return std::unexpected(Error{.type = ErrorType::FileStreamExpired});
    const auto matches = ResumeCheck::tailsMatchInStrand(*stream, localNativePath_, tempSize);
    // A server on Windows refuses to write to the part until it is done with sending it, also when starting over.
    const auto finished = stream->finishInStrand();
    stream->closeInStrand();
    if (!matches && isConnectionFailure(matches.error()))
        return std::unexpected(Error{.type = ErrorType::SftpError, .remoteError = matches.error()});
    if (!finished && isConnectionFailure(finished.error()))
        return std::unexpected(Error{.type = ErrorType::SftpError, .remoteError = finished.error()});
    // Another failure of the end does not make the ends differ. A file still in use refuses the upload and stays.
    return matches.value_or(false);
}

std::expected<void, UploadOperation::Error> UploadOperation::ensureRemoteDirectoryExistsInStrand(
    RemoteIo::IRemoteFileSystem& fileSystem,
    Paths::RemotePath const& dir
)
{
    if (dir.isRoot())
        return {};

    const auto statResult = RemoteIo::probeEntryInStrand(fileSystem, dir);
    if (statResult.has_value())
    {
        if (statResult->type == SharedData::FileType::Directory)
            return {};
        Log::error(
            options_.failureToast,
            "UploadOperation: Cannot create parent '{}': path exists and is not a directory.",
            dir.value()
        );
        return std::unexpected(
            Error{
                .type = ErrorType::SftpError,
                .remoteError = RemoteIo::RemoteError{
                    .kind = RemoteIo::RemoteErrorKind::Failure,
                    .message = "Parent path exists but is not a directory",
                },
            }
        );
    }
    if (statResult.error().kind != RemoteIo::RemoteErrorKind::NoSuchFile)
        return std::unexpected(Error{.type = ErrorType::SftpError, .remoteError = statResult.error()});

    if (auto parent = ensureRemoteDirectoryExistsInStrand(fileSystem, dir.parent().value_or(Paths::RemotePath::root()));
        !parent.has_value())
        return parent;

    const auto dirPerms = options_.directoryPermissions.value_or(
        std::filesystem::perms::owner_all | std::filesystem::perms::group_read | std::filesystem::perms::group_exec |
        std::filesystem::perms::others_read | std::filesystem::perms::others_exec
    );
    const auto mkdirResult =
        fileSystem.inStrand(RemoteIo::CreateDirectoryIfItDoesntExist{.path = dir, .permissions = dirPerms});
    if (!mkdirResult.has_value())
    {
        Log::error(
            options_.failureToast,
            "UploadOperation: Failed to create parent dir '{}': {}.",
            dir.value(),
            mkdirResult.error().message
        );
        return std::unexpected(Error{.type = ErrorType::SftpError, .remoteError = mkdirResult.error()});
    }
    return {};
}

bool UploadOperation::sourceIsGone() const
{
    const auto status = Utility::checkedSymlinkStatus(localNativePath_);
    return status && !status->has_value();
}

std::expected<void, UploadOperation::Error> UploadOperation::openLocalSource()
{
    if (options_.content)
    {
        source_.openContent(options_.content);
        leftToUpload_ = options_.content->size();
        totalSize_ = leftToUpload_;
        return {};
    }
    if (options_.localPath.empty())
    {
        Log::error(options_.failureToast, "UploadOperation: Invalid local path.");
        return std::unexpected(Error{.type = ErrorType::InvalidPath});
    }
    std::error_code statusError{};
    const auto linkStatus = std::filesystem::symlink_status(localNativePath_, statusError);
    if (linkStatus.type() == std::filesystem::file_type::not_found)
    {
        Log::error(
            options_.failureToast, "UploadOperation: Local file '{}' does not exist.", options_.localPath.toUtf8()
        );
        return std::unexpected(
            Error{.type = ErrorType::FileNotFound, .localProblem = SharedData::LocalFileProblem::NotFound}
        );
    }
    if (statusError)
    {
        Log::error(
            options_.failureToast,
            "UploadOperation: Cannot inspect '{}': {}",
            options_.localPath.toUtf8(),
            Utility::errorMessage(statusError)
        );
        return std::unexpected(localFileError(ErrorType::FileStatFailed, statusError));
    }
    if (!std::filesystem::is_regular_file(linkStatus) && !std::filesystem::is_symlink(linkStatus))
    {
        Log::error(
            options_.failureToast,
            "UploadOperation: Local path '{}' is not a regular file or symlink.",
            options_.localPath.toUtf8()
        );
        return std::unexpected(Error{.type = ErrorType::NotAFile});
    }
    if (std::filesystem::is_symlink(linkStatus) &&
        options_.symlinkHandling != Persistence::SymlinkHandling::FollowSymlink)
    {
        isSymlink_ = true;
        return {};
    }

    // A followed link must point to an existing regular file.
    const auto status = std::filesystem::status(localNativePath_, statusError);
    if (status.type() == std::filesystem::file_type::not_found)
    {
        Log::error(
            options_.failureToast, "UploadOperation: Local file '{}' does not exist.", options_.localPath.toUtf8()
        );
        return std::unexpected(
            Error{.type = ErrorType::FileNotFound, .localProblem = SharedData::LocalFileProblem::NotFound}
        );
    }
    if (statusError || !std::filesystem::is_regular_file(status))
    {
        Log::error(
            options_.failureToast,
            "UploadOperation: Local path '{}' is not a regular file.",
            options_.localPath.toUtf8()
        );
        return std::unexpected(
            statusError ? localFileError(ErrorType::NotAFile, statusError) : Error{.type = ErrorType::NotAFile}
        );
    }

    // Taken before the file is opened, so a change while it is read differs from it.
    sourceBeforeOpening_ = sourceStateOf(localNativePath_);
    if (!source_.openFile(localNativePath_))
    {
        Log::error(
            options_.failureToast,
            "UploadOperation: Failed to open local file '{}': {}",
            options_.localPath.toUtf8(),
            Utility::errorMessage(source_.lastError())
        );
        return std::unexpected(localFileError(ErrorType::OpenFailure, source_.lastError()));
    }
    const auto size = source_.size();
    if (!size)
    {
        Log::error(
            options_.failureToast, "UploadOperation: Failed to seek in local file: {}", options_.localPath.toUtf8()
        );
        return std::unexpected(Error{.type = ErrorType::FileSeekFailure});
    }
    leftToUpload_ = static_cast<std::size_t>(*size);
    totalSize_ = leftToUpload_;
    return {};
}

std::expected<void, Operation::Error> UploadOperation::prepare()
{
    if (options_.localPath.empty() && !options_.content)
    {
        Log::error(options_.failureToast, "UploadOperation: Invalid local path.");
        return enterErrorState({.type = ErrorType::InvalidPath});
    }
    if (remotePath_.empty() || remotePath_.isRoot() || tempPath_.empty())
    {
        Log::error(options_.failureToast, "UploadOperation: Invalid remote path '{}'.", options_.remotePath.value());
        return enterErrorState({.type = ErrorType::InvalidPath, .extraInfo = options_.remotePath.value()});
    }
    if (const auto opened = openLocalSource(); !opened)
        return enterErrorState(opened.error());
    if (isSymlink_)
        return {};

    const auto fileSystem = openSession(fileSystem_);
    if (!fileSystem)
        return enterErrorState(channelClosedError());
    auto umbrellaFut = fileSystem->performPromise(
        [this]() -> std::expected<void, Error>
        {
            const auto fileSystem = openSession(fileSystem_);
            if (!fileSystem)
                return std::unexpected(channelClosedError());
            return prepareInStrand(*fileSystem);
        }
    );
    if (umbrellaFut.wait_for(options_.futureTimeout) != std::future_status::ready)
    {
        Log::error(options_.failureToast, "UploadOperation: prepare umbrella timed out.");
        return enterErrorState({.type = ErrorType::FutureTimeout, .extraInfo = "Timeout preparing upload"});
    }
    auto openResult = umbrellaFut.get();
    if (!openResult.has_value())
    {
        Log::error(options_.failureToast, "UploadOperation: Failed to open file.");
        return enterErrorState(std::move(openResult).error());
    }

    Log::debug("UploadOperation: Prepared upload of '{}' to '{}'.", sourceText(), options_.remotePath.value());

    return {};
}

std::expected<void, UploadOperation::Error> UploadOperation::prepareInStrand(RemoteIo::IRemoteFileSystem& fileSystem)
{
    if (options_.content)
    {
        if (const auto looked = lookUpContentDestinationInStrand(fileSystem); !looked)
            return looked;
        // Without a lookup of one path content still goes, as part and rename, but replaces unchecked.
        if (!fileSystem.capabilities().probeEntries && options_.comparedDestination)
        {
            Log::warn("UploadOperation: The server cannot check '{}', the content replaces it.", remotePath_.value());
            options_.comparedDestination.reset();
        }
    }
    const auto path = options_.content
        ? UploadPath::Safe
        : uploadPathOf(options_.unsafeFastMode, totalSize_, fileSystem.capabilities().probeEntries);
    if (path == UploadPath::Refused)
        return std::unexpected(uncheckableDestination(remotePath_, options_.failureToast));
    unsafeFast_ = path == UploadPath::UnsafeFast;
    if (unsafeFast_)
    {
        // The buffer comes first: a bulk defers a file that finds none, its destination must still be untouched then.
        const auto limits = fileSystem.inStrand(RemoteIo::ReadTransferLimits{});
        if (!limits)
            return std::unexpected(Error{.type = ErrorType::SftpError, .remoteError = limits.error()});
        // 0 is no limit, the buffer keeps its size.
        const auto lengthLimit = limits->maxWriteLength == 0u ? std::numeric_limits<std::size_t>::max()
                                                              : static_cast<std::size_t>(limits->maxWriteLength);
        return leaseBufferInStrand(fileSystem, lengthLimit) >>=
            gimo::and_then(
                [this, &fileSystem]()
                {
                    return openDestinationInStrand(fileSystem);
                }
            );
    }

    if (auto result = openOrAdoptFileInStrand(fileSystem); !result.has_value())
        return std::unexpected(result.error());
    if (const auto kept = keepContentOwnerInStrand(fileSystem); !kept)
        return kept;

    auto stream = fileStream_.lock();
    if (!stream)
    {
        Log::error(options_.failureToast, "UploadOperation: File stream expired after open.");
        return std::unexpected(Error{.type = ErrorType::FileStreamExpired});
    }
    return leaseBufferInStrand(fileSystem, stream->writeLengthLimit());
}

std::expected<void, UploadOperation::Error>
UploadOperation::leaseBufferInStrand(RemoteIo::IRemoteFileSystem& fileSystem, std::size_t lengthLimit)
{
    buffer_ = fileSystem.bufferProvider().leaseForTransfer(totalSize_, lengthLimit);
    if (buffer_.empty())
    {
        Log::error(options_.failureToast, "UploadOperation: No transfer buffer available from pool.");
        return std::unexpected(
            Error{
                .type = ErrorType::SftpError,
                .remoteError = RemoteIo::RemoteError{
                    .message = "No buffer available from pool",
                    .wrapperError = RemoteIo::WrapperErrors::BufferUnavailable,
                },
            }
        );
    }
    return {};
}

std::expected<void, UploadOperation::Error> UploadOperation::cancel(bool adoptCancelState)
{
    if (adoptCancelState)
    {
        Log::info("UploadOperation: Upload of '{}' to '{}' canceled.", sourceText(), options_.remotePath.value());
    }

    // A transfer reads the local file on the processing thread, closing it from elsewhere cuts a read short.
    const auto fileSystem = openSession(fileSystem_);
    if (fileSystem && !fileSystem->strand()->withinProcessingThread())
    {
        // Only wait, never get(): a finalized strand hands back an exceptional future.
        auto cancelled = fileSystem->performPromise(
            [this, adoptCancelState]()
            {
                cancelInStrand(adoptCancelState);
                return true;
            }
        );
        if (cancelled.wait_for(options_.futureTimeout) != std::future_status::ready)
            Log::warn("UploadOperation: Cancelling the upload to '{}' timed out.", options_.remotePath.value());
    }
    else
    {
        cancelInStrand(adoptCancelState);
    }
    return {};
}

void UploadOperation::cancelInStrand(bool adoptCancelState)
{
    if (adoptCancelState)
        state_ = OperationState::Canceled;
    cleanup();
    const bool failed = state_ == OperationState::Failed;
    // Nothing continues the partial file of content, a failed one leaves none either.
    const bool removesPart = adoptCancelState || (options_.content && failed);
    const bool discardsPart = removesPart && partialFileOnCancel_ == PartialFile::Discarded;
    // One that failed still tells what it left, see partialFilesAfterLoss().
    const bool leavesPart = openedTemporaryFile_ && failed && !removesPart && !partHasGaps_;
    const bool openedTemporaryFile = std::exchange(openedTemporaryFile_, leavesPart);
    // Another upload may write the part that this one inherited and did not come to.
    if (openedTemporaryFile && (discardsPart || partHasGaps_) && ownsPartialFile())
        removeRemoteFile(tempPath_);
    // Nothing continues a partial destination, so a stopped or failed upload leaves none.
    if (std::exchange(openedDestination_, false) && (adoptCancelState || failed))
        removeRemoteFile(remotePath_);
    leaveLineBehindStrand(fileSystem_);
}

std::shared_ptr<WrittenFiles::Turn>
UploadOperation::turnFor(Paths::RemotePath const& destination, Paths::RemotePath const& partial) const
{
    if (!fileLine().files)
        return nullptr;
    auto turn = fileLine().files->queue({
        .destination = {.server = fileLine().server, .path = destination.value()},
        .partialFile = partial.value(),
        .source = {.path = options_.localPath.toUtf8()},
    });
    turn->lineUp({});
    return turn;
}

std::optional<WrittenFiles::Writer> UploadOperation::writer() const
{
    // A save does not wait for a transfer to its document: it asks once the document changed.
    return WrittenFiles::Writer{
        .destination =
            {
                .server = fileLine().server,
                .path = (options_.content ? tempPath_ : remotePath_).value(),
            },
        .partialFile = tempPath_.value(),
        .source = {.path = options_.localPath.empty() ? std::string{} : options_.localPath.toUtf8()},
    };
}

Operation::ReplaceRule UploadOperation::replaceRule() const
{
    return replaceRuleFor(options_.mayOverwrite, options_.comparedDestination);
}

void UploadOperation::partialFileOnCancel(PartialFile partial)
{
    // Nothing continues the partial file of content.
    partialFileOnCancel_ = options_.content ? PartialFile::Discarded : partial;
}

void UploadOperation::keepPartialFiles()
{
    partialFileOnCancel(PartialFile::Kept);
}

void UploadOperation::deletePartialFiles()
{
    partialFileOnCancel_ = PartialFile::Discarded;
}

Operation::KeptPartialFiles UploadOperation::partialFilesInUse() const
{
    // The unsafe fast mode writes to the destination, which a cancel removes.
    if (unsafeFast_ || tempPath_.empty())
        return {};
    return {.remote = {tempPath_}};
}

std::optional<Operation::KeptPartialFiles> UploadOperation::keptPartialFiles() const
{
    if (partialFileOnCancel_ == PartialFile::Discarded)
        return std::nullopt;
    return partialFilesAfterLoss();
}

Operation::KeptPartialFiles UploadOperation::partialFilesAfterLoss() const
{
    if (!openedTemporaryFile_ || othersWrotePartialFile())
        return {};
    return {.remote = {tempPath_}};
}

void UploadOperation::inheritPartialFiles(KeptPartialFiles partialFiles)
{
    // The suffix of temporary files may have changed since.
    openedTemporaryFile_ = std::ranges::contains(partialFiles.remote, tempPath_);
}

void UploadOperation::removeRemoteFile(Paths::RemotePath const& path)
{
    const auto fileSystem = openSession(fileSystem_);
    if (!fileSystem)
        return;
    // Queued behind the close of the file on the server, which cleanup() queued.
    fileSystem->perform(
        [weak = fileSystem_, path]()
        {
            const auto session = openSession(weak);
            if (!session)
                return;
            if (const auto removed = session->inStrand(RemoteIo::RemoveFile{.path = path}); !removed.has_value())
                Log::warn("UploadOperation: Cannot remove '{}': {}", path.value(), removed.error().message);
        }
    );
}

std::string UploadOperation::sourceText() const
{
    if (options_.content)
        return fmt::format("{} bytes of content", options_.content->size());
    return options_.localPath.toUtf8();
}

void UploadOperation::cleanup()
{
    if (asyncTransferContext_)
        asyncTransferContext_->cancel();

    source_.close();

    if (auto stream = fileStream_.lock(); stream)
        stream->close();
}

std::expected<void, UploadOperation::Error> UploadOperation::finalize()
{
    if (state_ == OperationState::Running)
    {
        Log::error(options_.failureToast, "UploadOperation: Cannot finalize while reading.");
        return std::unexpected(Error{.type = ErrorType::CannotFinalizeDuringRead});
    }

    source_.close();

    const auto fileSystem = openSession(fileSystem_);
    if (!fileSystem)
        return std::unexpected(channelClosedError());
    auto fut = fileSystem->performPromise(
        [this]() -> std::expected<void, Error>
        {
            const auto fileSystem = openSession(fileSystem_);
            if (!fileSystem)
                return std::unexpected(channelClosedError());
            return finalizeInStrand(*fileSystem);
        }
    );
    // finalize has more work than a single call (stat + maybe removeFile + rename + setstat),
    // so allow a bit more slack than the per-call timeout.
    if (fut.wait_for(options_.futureTimeout * 4) != std::future_status::ready)
    {
        Log::error(options_.failureToast, "UploadOperation: finalize umbrella timed out.");
        return std::unexpected(Error{.type = ErrorType::FutureTimeout});
    }
    auto result = fut.get();
    if (!result.has_value())
        return result;

    Log::debug("UploadOperation: Finalized upload of '{}' to '{}'.", sourceText(), options_.remotePath.value());
    return {};
}

std::expected<void, UploadOperation::Error> UploadOperation::finalizeInStrand(RemoteIo::IRemoteFileSystem& fileSystem)
{
    // Every byte must have been written before the temp file may replace the destination.
    if (leftToUpload_ != 0)
    {
        Log::error(options_.failureToast, "UploadOperation: {} bytes were not uploaded.", leftToUpload_);
        return std::unexpected(
            Error{
                .type = ErrorType::SizeMismatch,
                .extraInfo =
                    fmt::format("Sent {} of {} bytes for {}", totalSize_ - leftToUpload_, totalSize_, sourceText()),
            }
        );
    }

    // Content's part goes with its failure, see cancelInStrand.
    const auto removeTempFile = [this, &fileSystem]()
    {
        if (options_.content)
            return;
        if (const auto removed = fileSystem.inStrand(RemoteIo::RemoveFile{.path = tempPath_}); !removed.has_value())
            Log::warn("UploadOperation: Cannot remove '{}': {}", tempPath_.value(), removed.error().message);
        else
            openedTemporaryFile_ = false;
    };

    if (const auto finished = finishTransferInStrand(fileStream_); !finished)
    {
        Log::error(
            options_.failureToast,
            "UploadOperation: The server did not confirm the upload to '{}': {}",
            writtenPath().value(),
            finished.error().toString()
        );
        // Continuing it later would put the bytes the server refused in place. The unsafe fast mode's destination
        // goes with the failure.
        if (!unsafeFast_)
            removeTempFile();
        return finished;
    }

    // The modification time goes on the temp file, so nothing can fail once the destination is replaced.
    applyModificationTimeInStrand(fileSystem);
    if (const auto finished = finishContentPartInStrand(fileSystem); !finished)
        return finished;
    if (unsafeFast_)
    {
        openedDestination_ = false;
        reportSent();
        return {};
    }

    auto moved = moveIntoPlaceInStrand(fileSystem, SharedData::FileType::Regular);
    if (!moved.has_value())
    {
        removeTempFile();
        return std::unexpected(std::move(moved).error());
    }
    reportSent();
    return {};
}

void UploadOperation::reportSent() const
{
    if (!options_.onSent || isSymlink_)
        return;
    const auto unchanged = [this]() -> std::optional<SentSource>
    {
        if (continued_ || !sourceBeforeOpening_)
            return std::nullopt;
        const auto now = sourceStateOf(localNativePath_);
        if (now != sourceBeforeOpening_ || now->size != totalSize_)
            return std::nullopt;
        return now;
    }();
    options_.onSent(options_.localPath, unchanged);
}

void UploadOperation::applyModificationTimeInStrand(RemoteIo::IRemoteFileSystem& fileSystem)
{
    // Content is new now, the server's time of the write says so.
    if (options_.content)
        return;
    // As it was when the source was opened: renamed or deleted since, its path has none.
    std::error_code timeError{};
    const auto localTime = sourceBeforeOpening_ ? sourceBeforeOpening_->modified
                                                : std::filesystem::last_write_time(localNativePath_, timeError);
    if (timeError)
    {
        Log::warn(
            "UploadOperation: Could not read local mtime for '{}': {}.",
            options_.localPath.toUtf8(),
            Utility::errorMessage(timeError)
        );
        return;
    }
    const auto modificationTime =
        std::chrono::floor<std::chrono::system_clock::duration>(std::chrono::file_clock::to_sys(localTime));
    if (const auto applied = fileSystem.inStrand(
            RemoteIo::SetModificationTime{.path = writtenPath(), .modificationTime = modificationTime}
        );
        !applied.has_value())
        Log::warn("UploadOperation: Failed to set mtime on '{}': {}.", writtenPath().value(), applied.error().message);
}

std::expected<void, UploadOperation::Error>
UploadOperation::lookUpContentDestinationInStrand(RemoteIo::IRemoteFileSystem& fileSystem)
{
    contentPermissions_ = determinePerms(std::filesystem::perms::unknown) & std::filesystem::perms::mask;
    if (const auto part = tempPath_.filename(); !part || part->view().size() > maxFileNameBytes)
    {
        Log::error(
            options_.failureToast,
            "UploadOperation: The name '{}' is too long to save through a part.",
            remotePath_.value()
        );
        return std::unexpected(Error{.type = ErrorType::InvalidPath, .extraInfo = "The name is too long to save it"});
    }
    // Not a probe: one may find the file without its mode.
    auto existing = fileSystem.inStrand(RemoteIo::Lstat{.path = remotePath_});
    if (!existing)
    {
        if (RemoteIo::isMissing(existing.error()))
            return {};
        Log::error(
            options_.failureToast,
            "UploadOperation: Cannot look up '{}': {}",
            remotePath_.value(),
            existing.error().message
        );
        return std::unexpected(Error{.type = ErrorType::SftpError, .remoteError = existing.error()});
    }
    // A link is resolved when its file is opened: what is a link now is not the file that was read.
    if (existing->type != SharedData::FileType::Regular && existing->type != SharedData::FileType::Unknown)
    {
        Log::error(
            options_.failureToast, "UploadOperation: '{}' is not a file, it is not replaced.", remotePath_.value()
        );
        return std::unexpected(Error{.type = ErrorType::NotAFile, .extraInfo = remotePath_.value()});
    }
    if (existing->permissions != std::filesystem::perms::unknown)
        contentPermissions_ = existing->permissions & std::filesystem::perms::mask;
    replacedFile_ = *std::move(existing);
    return {};
}

namespace
{
    bool sameGroup(RemoteIo::FileInformation const& one, RemoteIo::FileInformation const& other)
    {
        return one.gid == other.gid && one.group == other.group;
    }
}

std::expected<void, UploadOperation::Error> UploadOperation::groupNotKept() const
{
    Log::error(
        options_.failureToast, "UploadOperation: '{}' cannot keep its group, it is not replaced.", remotePath_.value()
    );
    return std::unexpected(
        Error{
            .type = ErrorType::CannotSetFilePermissions, .extraInfo = "The server does not let the file keep its group"
        }
    );
}

std::expected<void, UploadOperation::Error>
UploadOperation::keepContentOwnerInStrand(RemoteIo::IRemoteFileSystem& fileSystem) const
{
    if (!options_.content || !replacedFile_)
        return {};
    const auto copied = fileSystem.inStrand(RemoteIo::CopyOwner{.source = remotePath_, .destination = tempPath_});
    // A server without the command is checked before the rename, once the part exists there.
    if (copied || copied.error().kind == RemoteIo::RemoteErrorKind::Unsupported)
        return {};
    const auto part = fileSystem.inStrand(RemoteIo::Lstat{.path = tempPath_});
    if (part && sameGroup(*part, *replacedFile_))
        return {};
    return groupNotKept();
}

std::expected<void, UploadOperation::Error>
UploadOperation::finishContentPartInStrand(RemoteIo::IRemoteFileSystem& fileSystem) const
{
    if (!options_.content)
        return {};
    // Set apart from the open, after the owner whose change clears setuid and setgid: the server's umask cuts the
    // mode a file is created with.
    const auto applied =
        fileSystem.inStrand(RemoteIo::SetPermissions{.path = tempPath_, .permissions = contentPermissions_});
    if (!applied)
        Log::warn("UploadOperation: Failed to set the mode of '{}': {}.", tempPath_.value(), applied.error().message);
    const auto part = fileSystem.inStrand(RemoteIo::Lstat{.path = tempPath_});
    if (!part)
    {
        Log::warn("UploadOperation: Cannot look up '{}': {}", tempPath_.value(), part.error().message);
        if (!replacedFile_)
            return {};
        return std::unexpected(Error{.type = ErrorType::SftpError, .remoteError = part.error()});
    }
    if (replacedFile_)
    {
        if (!sameGroup(*part, *replacedFile_))
            return groupNotKept();
        if (part->uid != replacedFile_->uid || part->owner != replacedFile_->owner)
            Log::warn("UploadOperation: '{}' keeps its group, not its owner.", remotePath_.value());
        const bool modeKnown = replacedFile_->permissions != std::filesystem::perms::unknown;
        const bool wider = part->permissions == std::filesystem::perms::unknown ||
            (part->permissions & std::filesystem::perms::mask & ~contentPermissions_) != std::filesystem::perms::none;
        if (!applied && modeKnown && wider)
        {
            Log::error(
                options_.failureToast,
                "UploadOperation: Cannot keep the mode of '{}', it is not replaced: {}",
                remotePath_.value(),
                applied.error().message
            );
            return std::unexpected(Error{.type = ErrorType::CannotSetFilePermissions, .remoteError = applied.error()});
        }
    }
    if (options_.onReplacing)
        options_.onReplacing(*part);
    return {};
}

std::filesystem::perms UploadOperation::determinePerms(std::filesystem::perms localPerms) const
{
    const auto raw = [this, localPerms]()
    {
        if (options_.inheritPermissions)
        {
            return Utility::sanitizePermissions(localPerms).value_or(
                std::filesystem::perms::owner_read | std::filesystem::perms::group_read |
                std::filesystem::perms::others_read
            );
        }
        else
        {
            if (options_.filePermissions)
                return options_.filePermissions.value();
            // Without a configured mode: 0660, no execute bits, whatever the local file has.
            return (
                std::filesystem::perms::owner_read | std::filesystem::perms::owner_write |
                std::filesystem::perms::group_read | std::filesystem::perms::group_write
            );
        }
    }();

    // The upload writes the file as its owner.
    return raw | std::filesystem::perms::owner_write;
}

PathClaims::Uses UploadOperation::uses() const
{
    using enum PathClaims::Purpose;
    // A save waits for nobody, see writer().
    if (options_.content || options_.localPath.empty())
        return {};
    return {
        use(options_.localPath, Read, false),
        use(remotePath_, Write, false),
    };
}
