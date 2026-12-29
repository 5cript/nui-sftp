#include <backend/sftp/archive_download_operation.hpp>
#include <backend/sftp/resume_check.hpp>
#include <backend/sftp/compared_state_check.hpp>
#include <utility/error_message.hpp>
#include <utility/download_mark.hpp>
#include <paths/native.hpp>
#include <persistence/state/sftp_options.hpp>

#include <tar_archive/error.hpp>

#include <log/log.hpp>
#include <utility/rename.hpp>

#include <cstddef>
#include <cstring>
#include <fstream>
#include <memory>
#include <span>
#include <system_error>
#include <tuple>
#include <utility>

namespace
{
    /**
     * @brief ByteSink implementation that writes into a local std::ofstream owned
     *        by the sink. Used as the terminal sink of a TarArchive::Writer when we
     *        download straight to a local file.
     */
    class LocalFileByteSink final : public TarArchive::ByteSink
    {
      public:
        explicit LocalFileByteSink(std::filesystem::path const& targetPath)
        {
            output_.open(targetPath, std::ios::binary | std::ios::trunc);
        }

        bool isOpen() const
        {
            return output_.is_open();
        }

        std::expected<void, TarArchive::TarError> write(std::span<std::byte const> bytes) override
        {
            if (!output_.is_open())
                return std::unexpected(TarArchive::makeError(
                    TarArchive::TarErrorCode::IoError, "local archive file is not open"
                ));
            if (bytes.empty())
                return {};
            output_.write(
                reinterpret_cast<char const*>(bytes.data()),
                static_cast<std::streamsize>(bytes.size())
            );
            if (!output_)
                return std::unexpected(TarArchive::makeError(
                    TarArchive::TarErrorCode::IoError, "local archive write failed", errno
                ));
            return {};
        }

        std::expected<void, TarArchive::TarError> finish() override
        {
            output_.flush();
            if (!output_)
                return std::unexpected(TarArchive::makeError(
                    TarArchive::TarErrorCode::IoError, "local archive flush failed", errno
                ));
            output_.close();
            return {};
        }

      private:
        std::ofstream output_{};
    };

    /**
     * @brief Open a sink for the actual on-disk file.
     *
     * @p archivePath is where the bytes are written (e.g. the .filepart temp).
     * @p codecHintPath is the path consulted for codec auto-detection — must be
     * the user-facing final path so the .filepart suffix doesn't fool extension
     * parsing.
     */
    std::expected<std::unique_ptr<TarArchive::ByteSink>, TarArchive::TarError>
    openArchiveSink(
        std::filesystem::path const& archivePath,
        std::filesystem::path const& codecHintPath,
        TarArchive::Compression compression,
        TarArchive::CompressionOptions const& compressionOptions
    )
    {
        const TarArchive::Compression resolved =
            compression == TarArchive::Compression::Auto
                ? TarArchive::compressionFromExtension(codecHintPath)
                : compression;
        return TarArchive::makeSink(archivePath, resolved, compressionOptions);
    }

    SharedData::OperationError archiveErrorToOperationError(TarArchive::TarError const& tarError)
    {
        return SharedData::OperationError{
            .type = SharedData::OperationErrorType::UnknownError,
            .remoteError = std::nullopt,
            .extraInfo = tarError.toString(),
        };
    }

    /**
     * @brief True for entries whose payload streams from the server (regular
     *        files only; directories and other typeflags carry no payload).
     */
    bool isRegularFile(TarArchive::MemberHeader const& entry) noexcept
    {
        return entry.type == SharedData::FileType::Regular;
    }
}

bool ArchiveDownloadOperation::isPayloadEntry(ResolvedEntry const& entry) const noexcept
{
    return isRegularFile(entry.header);
}

ArchiveDownloadOperation::ArchiveDownloadOperation(
    std::weak_ptr<RemoteIo::IRemoteFileSystem> fileSystem,
    Options options
)
    : Operation{}
    , fileSystem_{std::move(fileSystem)}
    , options_{std::move(options)}
{
    options_.tempFileSuffix = Persistence::effectiveTempFileSuffix(options_.tempFileSuffix);

    if (!options_.localArchivePath.empty())
    {
        localArchiveNativePath_ = options_.localArchivePath.native();
        tempPath_ = localArchiveNativePath_;
        tempPath_ += options_.tempFileSuffix;
    }
}

ArchiveDownloadOperation::~ArchiveDownloadOperation()
{
    std::ignore = cancel(false);
    waitForStrandTasks(strand());
}

std::expected<Operation::WorkStatus, Operation::Error> ArchiveDownloadOperation::work()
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
    auto future = fileSystem->performPromise(
        [this]()
        {
            return workInStrand();
        }
    );
    if (future.wait_for(options_.futureTimeout) != std::future_status::ready)
    {
        Log::error("ArchiveDownloadOperation: work umbrella timed out.");
        return enterErrorState<WorkStatus>({.type = ErrorType::FutureTimeout});
    }
    return future.get();
}

std::expected<Operation::WorkStatus, Operation::Error>
ArchiveDownloadOperation::workInStrand()
{
    using enum OperationState;

    if (scanPhase_)
    {
        Log::error("ArchiveDownloadOperation: The scan phase cannot run on the processing thread.");
        return enterErrorState<WorkStatus>(
            {.type = ErrorType::ImplementationError, .extraInfo = "Scan phase stepped on the processing thread."}
        );
    }

    const auto fileSystem = openSession(fileSystem_);
    if (!fileSystem && !hasEnded())
        return enterErrorState<WorkStatus>(channelClosedError());

    switch (state_)
    {
        case NotStarted:
        {
            state_ = Preparing;
            [[fallthrough]];
        }
        case Preparing:
        {
            if (options_.localArchivePath.empty())
                return enterErrorState<WorkStatus>({.type = ErrorType::InvalidPath});
            if (options_.roots.empty())
                return enterErrorState<WorkStatus>(
                    {.type = ErrorType::ImplementationError, .extraInfo = "archive has no roots"}
                );
            if (const auto waiting = awaitTurn(); waiting)
                return *waiting;
            const auto rule = replaceRule();
            if (std::error_code existsError{};
                !rule.mayReplace && std::filesystem::exists(localArchiveNativePath_, existsError))
                return enterErrorState<WorkStatus>({.type = ErrorType::FileExists});
            if (const auto unchanged =
                    ComparedStateCheck::requireUnchangedLocal(localArchiveNativePath_, rule.expected);
                !unchanged)
                return enterErrorState<WorkStatus>(rule.explain(unchanged.error()));

            const auto prepareResult = prepareInStrand(*fileSystem);
            if (!prepareResult.has_value())
                return enterErrorState<WorkStatus>(prepareResult.error());
            state_ = Prepared;
            [[fallthrough]];
        }
        case Prepared:
        {
            state_ = Running;
            [[fallthrough]];
        }
        case Running:
        {
            if (!currentEntry_)
            {
                if (currentEntryIndex_ >= resolvedEntries_.size())
                {
                    state_ = Finalizing;
                    throughputMeter_->calculateBytesPerSecond();
                    options_.progressCallback(
                        0u,
                        totalPayloadBytes_,
                        totalPayloadBytes_,
                        throughputMeter_->bytesPerSecond()
                    );
                    [[fallthrough]];
                }
                else
                {
                    if (awaitsConnection())
                        return WorkStatus::Waiting;
                    const auto openResult = openNextEntryInStrand(*fileSystem);
                    // The entry is opened again once a connection is free, nothing of it is written yet.
                    if (!openResult.has_value() && waitsForConnection(openResult.error()))
                        return awaitConnection();
                    if (!openResult.has_value())
                        return enterErrorState<WorkStatus>(openResult.error());
                    return WorkStatus::MoreWork;
                }
            }
            else
            {
                const auto permitted =
                    permittedContent(fileSystem_, RemoteIo::TransferDirection::Download, nextChunkBytes());
                if (!permitted)
                    return WorkStatus::Waiting;
                const auto readResult = readChunkInStrand(*permitted);
                if (!readResult.has_value())
                    return enterErrorState<WorkStatus>(readResult.error());
                return WorkStatus::MoreWork;
            }
        }
        case Finalizing:
        {
            const auto finaliseResult = finaliseArchiveInStrand();
            if (!finaliseResult.has_value())
                return enterErrorState<WorkStatus>(finaliseResult.error());
            leaveArrived(
                [this]()
                {
                    return ComparedStateCheck::knownLocalState(localArchiveNativePath_);
                }
            );
            state_ = Completed;
            return WorkStatus::Complete;
        }
        case Completed:
        {
            Log::warn("ArchiveDownloadOperation: already completed.");
            return std::unexpected(Error{.type = ErrorType::CannotWorkCompletedOperation});
        }
        case Failed:
        {
            return std::unexpected(Error{.type = ErrorType::CannotWorkFailedOperation});
        }
        case Canceled:
        {
            return std::unexpected(Error{.type = ErrorType::CannotWorkCanceledOperation});
        }
        case PartialSuccess:
        {
            return std::unexpected(Error{.type = ErrorType::CannotWorkCompletedOperation});
        }
    }
    return enterErrorState<WorkStatus>({.type = ErrorType::UnknownWorkState});
}

std::expected<void, Operation::Error> ArchiveDownloadOperation::prepareInStrand(RemoteIo::IRemoteFileSystem& fileSystem)
{
    if (options_.createMissingDirectories)
    {
        std::error_code mkErr{};
        std::filesystem::create_directories(tempPath_.parent_path(), mkErr);
        if (mkErr)
        {
            Log::error(
                "ArchiveDownloadOperation: cannot create parents of '{}': {}",
                Paths::nativeToUtf8(tempPath_),
                Utility::errorMessage(mkErr)
            );
            return std::unexpected(Error{.type = ErrorType::CannotCreateDirectory});
        }
    }

    const auto flattenResult = flattenRootsInStrand(fileSystem);
    if (!flattenResult.has_value())
        return std::unexpected(flattenResult.error());

    if (resolvedEntries_.empty())
        return std::unexpected(Error{
            .type = ErrorType::FileNotFound,
            .extraInfo = "no archivable entries under the selected roots",
        });

    // Opening for writing follows a symlink planted at the temp path, out of the target directory.
    if (std::error_code linkError{}; std::filesystem::is_symlink(std::filesystem::symlink_status(tempPath_, linkError)))
    {
        Log::error("ArchiveDownloadOperation: temp path '{}' is a symlink.", Paths::nativeToUtf8(tempPath_));
        return std::unexpected(Error{.type = ErrorType::OpenFailure, .extraInfo = "The temporary file path is a symlink"});
    }

    if (const auto refused = ResumeCheck::refuseSharedPartialFile(tempPath_); !refused)
        return refused;

    tempCreated_ = true;
    writesPartialFile();
    auto sinkOrError =
        openArchiveSink(tempPath_, localArchiveNativePath_, options_.compression, options_.compressionOptions);
    if (!sinkOrError.has_value())
    {
        Log::error(
            "ArchiveDownloadOperation: cannot open archive sink: {}",
            sinkOrError.error().toString()
        );
        return std::unexpected(archiveErrorToOperationError(sinkOrError.error()));
    }
    writer_ = TarArchive::Writer::makeFromSink(std::move(*sinkOrError));

    buffer_ = fileSystem.bufferProvider().lease(totalPayloadBytes_);
    if (buffer_.empty())
    {
        Log::error("ArchiveDownloadOperation: No transfer buffer available from pool.");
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

std::expected<void, Operation::Error>
ArchiveDownloadOperation::flattenRootsInStrand(RemoteIo::IRemoteFileSystem& fileSystem)
{
    for (auto const& root : options_.roots)
    {
        const auto name = root.path.filename();
        if (!name)
        {
            Log::error("ArchiveDownloadOperation: refusing root '{}', it has no name", root.path.value());
            return std::unexpected(Error{
                .type = ErrorType::InvalidPath,
                .extraInfo = fmt::format("'{}' cannot be archived under its own name", root.path.value()),
            });
        }
        const auto archivePrefix = Paths::RelativePath{} / *name;

        if (root.entry.type == SharedData::FileType::Regular)
        {
            // The listing the root came from may be old, the header must carry the size that is read.
            const auto current = fileSystem.inStrand(RemoteIo::Lstat{.path = root.path});
            if (!current)
            {
                Log::error(
                    "ArchiveDownloadOperation: cannot look up root '{}': {}",
                    root.path.value(),
                    current.error().toString()
                );
                return std::unexpected(
                    Error{
                        .type = ErrorType::FileStatFailed,
                        .remoteError = current.error(),
                        .extraInfo = root.path.value(),
                    }
                );
            }
            if (!current->isRegularFile())
            {
                Log::error("ArchiveDownloadOperation: root '{}' is no longer a regular file", root.path.value());
                return std::unexpected(Error{.type = ErrorType::NotAFile, .extraInfo = root.path.value()});
            }
            ResolvedEntry resolved{
                .header = TarArchive::memberHeaderOf(archivePrefix.value(), *current),
                .source = root.path,
            };
            totalPayloadBytes_ += resolved.header.size;
            resolvedEntries_.push_back(std::move(resolved));
        }
        else if (root.entry.type == SharedData::FileType::Directory)
        {
            ResolvedEntry dirEntry{.header = TarArchive::memberHeaderOf(archivePrefix.value(), root.entry)};
            dirEntry.header.size = 0u;
            resolvedEntries_.push_back(std::move(dirEntry));

            // Directory roots are expanded exclusively from a preceding
            // ScanOperation's results — there is no self-contained recurse
            // fallback, so a visible scan card is always the source of truth
            // for this op's entry list.
            const auto it = prescannedRoots_.find(root.path);
            if (it == prescannedRoots_.end())
            {
                Log::error(
                    "ArchiveDownloadOperation: missing pre-scanned entries for directory root '{}'", root.path.value()
                );
                return std::unexpected(Error{
                    .type = ErrorType::ImplementationError,
                    .extraInfo = fmt::format("no pre-scanned entries for directory root '{}'", root.path.value()),
                });
            }
            appendPrescannedInStrand(it->second.first, root.path, archivePrefix);
        }
        else
        {
            leftSomethingOut_ = true;
            Log::warn(
                "ArchiveDownloadOperation: skipping non-regular, non-directory root '{}' (type={})",
                root.path.value(),
                static_cast<int>(root.entry.type)
            );
        }
    }
    return {};
}

void ArchiveDownloadOperation::appendPrescannedInStrand(
    std::vector<SharedData::DirectoryEntry> const& entries,
    Paths::RemotePath const& remoteRoot,
    Paths::RelativePath const& archivePrefix
)
{
    // Index 0 is the synthetic scan root (the directory itself); the caller
    // emitted its tar header already, so we start at 1 and consume the
    // walker's flat depth-first entry list.
    for (std::size_t idx = 1u; idx < entries.size(); ++idx)
    {
        auto const& child = entries[idx];
        const auto relative = SharedData::relativePath(entries, child);
        if (!relative)
        {
            leftSomethingOut_ = true;
            Log::warn("ArchiveDownloadOperation: skipping pre-scanned child: {}", relative.error().toString());
            continue;
        }
        const auto memberPath = archivePrefix / *relative;
        const auto source = remoteRoot / *relative;

        if (child.type == SharedData::FileType::Regular)
        {
            ResolvedEntry resolved{
                .header = TarArchive::memberHeaderOf(memberPath.value(), child),
                .source = source,
            };
            totalPayloadBytes_ += resolved.header.size;
            resolvedEntries_.push_back(std::move(resolved));
        }
        else if (child.type == SharedData::FileType::Directory)
        {
            ResolvedEntry dirEntry{.header = TarArchive::memberHeaderOf(memberPath.value(), child)};
            dirEntry.header.size = 0u;
            resolvedEntries_.push_back(std::move(dirEntry));
        }
        else
        {
            leftSomethingOut_ = true;
            Log::warn(
                "ArchiveDownloadOperation: skipping non-regular pre-scanned child '{}' (type={})",
                source.value(),
                static_cast<int>(child.type)
            );
        }
    }
}

std::expected<void, Operation::Error>
ArchiveDownloadOperation::openNextEntryInStrand(RemoteIo::IRemoteFileSystem& fileSystem)
{
    if (!writer_)
        return std::unexpected(Error{
            .type = ErrorType::ImplementationError,
            .extraInfo = "archive writer is not open",
        });

    auto& resolved = resolvedEntries_[currentEntryIndex_];

    if (!isPayloadEntry(resolved))
    {
        // Directory (or other payload-less) entry — just emit the tar header
        // and move on without opening a remote stream.
        auto entryOrError = writer_->beginEntry(resolved.header);
        if (!entryOrError.has_value())
        {
            Log::error(
                "ArchiveDownloadOperation: cannot begin tar entry '{}': {}",
                resolved.header.path,
                entryOrError.error().toString()
            );
            return std::unexpected(archiveErrorToOperationError(entryOrError.error()));
        }
        const auto closeResult = std::move(*entryOrError).close();
        if (!closeResult.has_value())
            return std::unexpected(archiveErrorToOperationError(closeResult.error()));
        ++currentEntryIndex_;
        return {};
    }

    const auto streamOpenResult = fileSystem.inStrand(wakingOpen(resolved.source, RemoteIo::OpenMode::Read));
    if (!streamOpenResult.has_value())
    {
        return std::unexpected(loggedOpenFailure(
            {
                .type = ErrorType::SftpError,
                .remoteError = streamOpenResult.error(),
                .extraInfo = fmt::format("Opening remote file: {}", resolved.source.value()),
            },
            fmt::format("ArchiveDownloadOperation: cannot open remote '{}'", resolved.source.value())
        ));
    }
    currentStream_ = streamOpenResult.value();

    auto entryWriterOrError = writer_->beginEntry(resolved.header);
    if (!entryWriterOrError.has_value())
    {
        Log::error(
            "ArchiveDownloadOperation: cannot begin tar entry '{}': {}",
            resolved.header.path,
            entryWriterOrError.error().toString()
        );
        return std::unexpected(archiveErrorToOperationError(entryWriterOrError.error()));
    }
    currentEntry_.emplace(std::move(*entryWriterOrError));
    currentEntryBytesRead_ = 0u;
    return {};
}

std::size_t ArchiveDownloadOperation::nextChunkBytes() const
{
    if (currentEntryIndex_ >= resolvedEntries_.size())
        return 0u;
    const std::uint64_t remaining = resolvedEntries_[currentEntryIndex_].header.size - currentEntryBytesRead_;
    return static_cast<std::size_t>(std::min<std::uint64_t>(buffer_.size(), remaining));
}

std::expected<bool, Operation::Error> ArchiveDownloadOperation::readChunkInStrand(std::size_t bytes)
{
    auto stream = currentStream_.lock();
    if (!stream)
    {
        Log::error("ArchiveDownloadOperation: remote stream expired mid-entry.");
        return std::unexpected(Error{.type = ErrorType::FileStreamExpired});
    }
    if (!currentEntry_)
        return std::unexpected(Error{
            .type = ErrorType::ImplementationError,
            .extraInfo = "no active tar entry",
        });

    auto const& resolved = resolvedEntries_[currentEntryIndex_];
    const std::uint64_t remaining = resolved.header.size - currentEntryBytesRead_;
    if (remaining == 0u)
    {
        const auto closeResult = finaliseEntryInStrand();
        if (!closeResult.has_value())
            return std::unexpected(closeResult.error());
        return true;
    }

    const auto readResult = stream->readSomeInStrand(buffer_.data(), bytes);
    if (!readResult.has_value())
    {
        Log::error(
            "ArchiveDownloadOperation: read failure on '{}': {}",
            resolved.source.value(),
            readResult.error().message
        );
        return std::unexpected(
            Error{
                .type = ErrorType::SftpError,
                .remoteError = readResult.error(),
                .extraInfo = fmt::format("Reading remote file: {}", resolved.source.value()),
            }
        );
    }
    const auto bytesRead = readResult.value();
    if (bytesRead == 0)
    {
        Log::error(
            "ArchiveDownloadOperation: premature EOF on '{}' (expected {} more bytes)",
            resolved.source.value(),
            remaining
        );
        return std::unexpected(Error{
            .type = ErrorType::SizeMismatch,
            .extraInfo = fmt::format(
                "'{}' ended {} bytes early", resolved.source.value(), remaining
            ),
        });
    }

    const auto writeResult = currentEntry_->write(std::span<std::byte const>{
        reinterpret_cast<std::byte const*>(buffer_.data()),
        static_cast<std::size_t>(bytesRead),
    });
    if (!writeResult.has_value())
    {
        Log::error(
            "ArchiveDownloadOperation: tar write failure on '{}': {}",
            resolved.header.path,
            writeResult.error().toString()
        );
        return std::unexpected(archiveErrorToOperationError(writeResult.error()));
    }

    contentMoved(static_cast<std::size_t>(bytesRead));
    currentEntryBytesRead_ += static_cast<std::uint64_t>(bytesRead);
    totalBytesTransferred_ += static_cast<std::uint64_t>(bytesRead);
    throughputMeter_->addBytesTransferred(static_cast<RemoteIo::AsyncTransferContext::SignedSizeType>(bytesRead));
    throughputMeter_->calculateBytesPerSecond();
    options_.progressCallback(
        0u, totalPayloadBytes_, totalBytesTransferred_, throughputMeter_->bytesPerSecond()
    );

    if (currentEntryBytesRead_ >= resolved.header.size)
    {
        const auto closeResult = finaliseEntryInStrand();
        if (!closeResult.has_value())
            return std::unexpected(closeResult.error());
    }
    return true;
}

std::expected<void, Operation::Error> ArchiveDownloadOperation::finaliseEntryInStrand()
{
    if (!currentEntry_)
        return {};

    auto handle = std::move(*currentEntry_);
    currentEntry_.reset();

    auto const& resolved = resolvedEntries_[currentEntryIndex_];
    if (currentEntryBytesRead_ != resolved.header.size)
    {
        if (auto stream = currentStream_.lock(); stream)
            stream->close();
        currentStream_.reset();
        Log::error(
            "ArchiveDownloadOperation: entry '{}' is incomplete ({} of {} bytes)",
            resolved.header.path,
            currentEntryBytesRead_,
            resolved.header.size
        );
        return std::unexpected(Error{
            .type = ErrorType::SizeMismatch,
            .extraInfo = fmt::format(
                "'{}' holds {} of {} bytes",
                resolved.header.path,
                currentEntryBytesRead_,
                resolved.header.size
            ),
        });
    }

    // An entry counts once the server confirmed its transfer.
    const auto finished = finishTransferInStrand(currentStream_);
    currentStream_.reset();
    if (!finished)
    {
        Log::error(
            "ArchiveDownloadOperation: The server did not confirm '{}': {}",
            resolved.source.value(),
            finished.error().toString()
        );
        return finished;
    }

    const auto closeResult = std::move(handle).close();
    if (!closeResult.has_value())
    {
        Log::error(
            "ArchiveDownloadOperation: tar entry close failed for '{}': {}",
            resolved.header.path,
            closeResult.error().toString()
        );
        return std::unexpected(archiveErrorToOperationError(closeResult.error()));
    }
    ++currentEntryIndex_;
    return {};
}

std::expected<void, Operation::Error> ArchiveDownloadOperation::finaliseArchiveInStrand()
{
    if (!writer_)
        return std::unexpected(Error{
            .type = ErrorType::ImplementationError,
            .extraInfo = "archive writer is not open",
        });

    const auto finaliseResult = writer_->finalize();
    writer_.reset();
    if (!finaliseResult.has_value())
    {
        Log::error(
            "ArchiveDownloadOperation: writer finalize failed: {}",
            finaliseResult.error().toString()
        );
        return std::unexpected(archiveErrorToOperationError(finaliseResult.error()));
    }

    if (options_.markAsDownloaded)
    {
        if (const auto marked = Utility::markAsDownloaded(tempPath_); marked)
            Log::warn(
                "ArchiveDownloadOperation: Cannot mark the archive as downloaded: {}", Utility::errorMessage(marked)
            );
    }

    const auto rule = replaceRule();
    if (const auto moved = ComparedStateCheck::moveLocalIntoPlace(
            tempPath_, localArchiveNativePath_, rule.mayReplace, rule.expected
        );
        !moved)
        return std::unexpected(rule.explain(moved.error()));
    tempCreated_ = false;
    return {};
}

void ArchiveDownloadOperation::pause(bool doPause)
{
    if (!doPause)
        throughputMeter_->restartRateSample();
}

std::expected<void, Operation::Error> ArchiveDownloadOperation::cancel(bool adoptCancelState)
{
    if (scanPhase_)
        scanPhase_->cancel(adoptCancelState);
    if (adoptCancelState)
    {
        Log::info(
            "ArchiveDownloadOperation: cancelled ({} roots, {} bytes planned).",
            options_.roots.size(),
            totalPayloadBytes_
        );
        state_ = OperationState::Canceled;
    }
    cleanup();
    return {};
}

void ArchiveDownloadOperation::setScanResultForRoot(
    Paths::RemotePath const& remoteRootPath,
    std::vector<SharedData::DirectoryEntry> entries,
    std::uint64_t totalBytes
)
{
    prescannedRoots_.insert_or_assign(
        remoteRootPath, std::make_pair(std::move(entries), totalBytes)
    );
}

void ArchiveDownloadOperation::cleanup()
{
    // The temp file goes anyway: padding the open entry would compress and write its whole remainder.
    if (writer_)
        writer_->discard();
    currentEntry_.reset();
    if (auto stream = currentStream_.lock(); stream)
        stream->close();
    currentStream_.reset();
    writer_.reset();

    if (std::exchange(tempCreated_, false))
    {
        std::error_code removeError{};
        std::filesystem::remove(tempPath_, removeError);
        if (removeError)
            Log::warn(
                "ArchiveDownloadOperation: Cannot remove '{}': {}",
                Paths::nativeToUtf8(tempPath_),
                Utility::errorMessage(removeError)
            );
    }
    leaveLine();
}

std::optional<WrittenFiles::Writer> ArchiveDownloadOperation::writer() const
{
    return WrittenFiles::Writer{
        .destination = {.path = options_.localArchivePath.toUtf8()},
        .partialFile = Paths::nativeToUtf8(tempPath_),
        .source = {
            .server = fileLine().server,
            .path = options_.roots.size() == 1u ? options_.roots.front().path.value() : std::string{},
        },
    };
}

Operation::ReplaceRule ArchiveDownloadOperation::replaceRule() const
{
    return replaceRuleFor(options_.mayOverwrite, std::nullopt);
}

void ArchiveDownloadOperation::addScanRoot(std::unique_ptr<ScanOperation> scan)
{
    if (!scanPhase_)
    {
        scanPhase_ = std::make_unique<ScanPhase<ScanOperation>>(
            [this](ScanOperation& finished)
            {
                const auto scannedBytes = finished.totalBytes();
                leftSomethingOut_ = leftSomethingOut_ || !finished.rejectedPaths().empty();
                setScanResultForRoot(finished.remotePath(), finished.ejectEntries(), scannedBytes);
            }
        );
    }
    scanPhase_->addRoot(std::move(scan));
}

PathClaims::Uses ArchiveDownloadOperation::uses() const
{
    using enum PathClaims::Purpose;
    PathClaims::Uses uses{use(options_.localArchivePath, Write, false)};
    for (auto const& root : options_.roots)
        uses.push_back(use(root.path, Read, root.entry.isDirectory()));
    return uses;
}
