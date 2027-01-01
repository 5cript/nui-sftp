#pragma once

#include <backend/sftp/operation.hpp>
#include <backend/sftp/unsafe_fast_mode.hpp>
#include <backend/sftp/upload_source.hpp>
#include <log/toast.hpp>
#include <remote_io/async/buffer_provider.hpp>
#include <remote_io/remote_file_system.hpp>
#include <nui/utility/move_detector.hpp>
#include <paths/local_path.hpp>
#include <paths/remote_path.hpp>
#include <persistence/state/sftp_options.hpp>
#include <shared_data/file_operations/compared_state.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <utility>

class UploadOperation : public Operation
{
  public:
    /**
     * @brief The local state of a regular file an upload sent: it had it from before it was opened until the upload
     *        ended, so the server's copy holds the content it has in that state.
     */
    struct SentSource
    {
        std::uint64_t size{0};
        std::filesystem::file_time_type modified{};

        friend bool operator==(SentSource const&, SentSource const&) = default;
    };

    /**
     * @brief Hears of the regular file @p source once it replaced the destination, with the state it was sent in
     *        when it stayed unchanged (see SentSource). A continued upload and a file that changed meanwhile come
     *        without one. Called on the strand of the transfer.
     */
    using OnSent = std::function<void(Paths::LocalPath const& source, std::optional<SentSource> const& unchanged)>;

    /**
     * @brief What a cancelled upload does with the temporary file it wrote to.
     */
    enum class PartialFile
    {
        /** @brief It stays, a later upload of the same source continues it. */
        Kept,
        Discarded,
    };

    struct UploadOperationOptions
    {
        std::function<void(
            std::uint64_t min,
            std::uint64_t max,
            std::uint64_t current,
            std::make_signed_t<std::size_t> bytesPerSecond
        )>
            progressCallback = [](auto, auto, auto, auto) {};
        Paths::RemotePath remotePath{};
        Paths::LocalPath localPath{};
        /**
         * @brief Uploaded instead of a local file, localPath stays empty then. Always the safe mode, never continued
         *        (tryContinue, adoptPartialOf and unsafeFastMode are ignored, a cancel or a failure keeps no partial
         *        file), never skipped as vanished (sourceMayVanish), no state told (onSent), and the server's own
         *        modification time. It replaces a regular file only, never a link. It keeps the file's group, and its
         *        mode where the part would be open to more users, or fails; the owner where the server lets it. A new
         *        file gets filePermissions (inheritPermissions is ignored). Its part is <file>.save<tempFileSuffix>.
         */
        UploadSource::Content content{};
        /**
         * @brief Content only: hears what the part is, right before it replaces the destination, which keeps its size
         *        and modification time. Called on the file system's strand.
         */
        std::function<void(RemoteIo::FileInformation const& written)> onReplacing{};
        std::string tempFileSuffix{".filepart"};
        bool mayOverwrite{false};
        /**
         * @brief Files of at most this many bytes skip the check of their destination before the upload. It only saves
         *        the upload of a file the rename then refuses, which pays off while such refusals are rare. Nothing
         *        checks every file. An upload that may overwrite never checks before.
         */
        std::optional<std::uint64_t> uncheckedUpToBytes{4u * 1024u};
        bool tryContinue{Persistence::defaultTryContinue};
        bool inheritPermissions{Persistence::defaultInheritPermissions};
        bool bigFileOptimized{false};
        std::optional<std::filesystem::perms> filePermissions{std::nullopt};
        std::optional<std::filesystem::perms> directoryPermissions{std::nullopt};
        std::chrono::seconds futureTimeout{5};
        Persistence::SymlinkHandling symlinkHandling{Persistence::SymlinkHandling::AsSymlink};
        /** @brief Create every missing parent directory of @ref remotePath before opening the
         *         file.  Adds one lstat (+ one mkdir per missing level) per upload, so it is
         *         off by default — enable for sync/priority flows that target freshly-diffed
         *         subtrees whose remote structure may not exist yet.
         */
        bool createMissingDirectories{false};
        /**
         * @brief What a sync compare saw at the destination. The transfer then fails with ChangedSinceCompare
         *        instead of replacing a destination that no longer holds it. A source that changed since is still
         *        transferred as it is now. Unset outside of sync.
         */
        std::optional<SharedData::ComparedState> comparedDestination{std::nullopt};
        /**
         * @brief A source that is gone when the upload starts is nothing to upload, it completes without a transfer.
         *        For uploads that mirror local files whose deletions are handled apart, see FileTracking::Tracker.
         */
        bool sourceMayVanish{false};
        /**
         * @brief Hears of a regular file the upload wrote to the server, see OnSent. A link is not told.
         */
        OnSent onSent{};
        /**
         * @brief The destination of a cancelled upload of the same source under its old name: its temporary file
         *        becomes this upload's before it is continued, see tryContinue. Unless this upload has one already.
         */
        std::optional<Paths::RemotePath> adoptPartialOf{};
        /**
         * @brief Whether the errors this upload logs when it fails are shown as toasts. Skipped for an owner that
         *        lists the failures itself, see FileTracking::Tracker.
         */
        Log::Toast failureToast{Log::Toast::Show};
        /** @brief See UnsafeFastMode, a link is always uploaded safely. */
        UnsafeFastMode unsafeFastMode{};
    };

    RemoteIo::ProcessingStrand* strand() const override;

    UploadOperation(std::weak_ptr<RemoteIo::IRemoteFileSystem> fileSystem, UploadOperationOptions options);
    ~UploadOperation() override;
    UploadOperation(UploadOperation const&) = delete;
    UploadOperation(UploadOperation&&) = delete;
    UploadOperation& operator=(UploadOperation const&) = delete;
    UploadOperation& operator=(UploadOperation&&) = delete;

    PathClaims::Uses uses() const override;
    std::expected<WorkStatus, Error> work() override;
    std::expected<WorkStatus, Error> workInStrand() override;

    bool isBarrier() const noexcept override
    {
        return false;
    }

    /**
     * @brief Content is a document's save.
     */
    bool queuesFirst() const noexcept override
    {
        return options_.content != nullptr;
    }

    /**
     * @brief How much parallel work does this operation do.
     *
     * @param parallel Maximum parallelism allowed.
     * @return The amount of parallel work that can be done maxed by parallel parameter.
     */
    int parallelWorkDoable(int) const noexcept override
    {
        return 1;
    }

    SharedData::OperationType type() const override
    {
        return SharedData::OperationType::Upload;
    }

    Paths::RemotePath const& remotePath() const
    {
        return options_.remotePath;
    }

    Paths::LocalPath const& localPath() const
    {
        return options_.localPath;
    }

    bool mayOverwrite() const
    {
        return options_.mayOverwrite;
    }

    bool createsMissingDirectories() const
    {
        return options_.createMissingDirectories;
    }

    std::size_t totalSize() const
    {
        return totalSize_;
    }

    std::expected<void, UploadOperation::Error> cancel(bool adoptCancelState) override;

    /**
     * @brief What a later cancel(true) does with the temporary file this upload wrote to, it is deleted unless told
     *        otherwise. A temporary file it did not open itself always stays.
     */
    void partialFileOnCancel(PartialFile partial);

    void pause(bool doPause) override;
    void keepPartialFiles() override;
    void deletePartialFiles() override;
    KeptPartialFiles partialFilesInUse() const override;
    std::optional<KeptPartialFiles> keptPartialFiles() const override;
    KeptPartialFiles partialFilesAfterLoss() const override;
    void inheritPartialFiles(KeptPartialFiles partialFiles) override;

    std::expected<void, Error> prepare();
    std::expected<void, Error> finalize();

    /**
     * @brief The CannotCheckDestination error of an upload to @p path refused by uploadPathOf(), logged.
     */
    static Error uncheckableDestination(Paths::RemotePath const& path, Log::Toast toast);

    bool leftSomethingOut() const noexcept override
    {
        return leftSomethingOut_;
    }

  private:
    /// Returns true if there is more data to write, false if the operation is complete.
    std::expected<bool, Error> writeOnce();

    /**
     * @brief Writes at most @p bytes, what the transfer rate limit permits of nextWriteBytes().
     *
     * @return Whether there is more to write.
     */
    std::expected<bool, Error> writeOnceInStrand(std::size_t bytes);

    /**
     * @brief How much content the next writeOnceInStrand moves at most: a buffer, or what is left of the file.
     */
    std::size_t nextWriteBytes() const;

    RemoteIo::IRemoteFileStream::SignedSizeType commitFileToBuffer(RemoteIo::IRemoteFileStream::SignedSizeType bytes);

    std::expected<void, Error> handleSymlink();
    std::expected<void, Error> handleSymlinkInStrand(RemoteIo::IRemoteFileSystem& fileSystem);

    /**
     * @brief Checks the local source and opens it, or for a link that is not followed only notes it is one: a
     *        regular file or a link, no other type, that exists.
     */
    std::expected<void, Error> openLocalSource();

    /**
     * @brief Whether the local source is not there at all, see UploadOperationOptions::sourceMayVanish. A source that
     *        cannot be checked is not gone, opening it fails the upload.
     */
    bool sourceIsGone() const;

    std::optional<WrittenFiles::Writer> writer() const override;

    /** @brief When an existing destination is replaced, see UploadOperationOptions::mayOverwrite. */
    ReplaceRule replaceRule() const;

    /** @brief Fails when the destination does not hold any more what replaceRule() expects there. */
    std::expected<void, Error> requireExpectedDestinationInStrand(RemoteIo::IRemoteFileSystem& fileSystem) const;

    /** @brief Moves the temporary file to the destination, as replaceRule() allows. */
    std::expected<void, Error>
    moveIntoPlaceInStrand(RemoteIo::IRemoteFileSystem& fileSystem, SharedData::FileType sourceType) const;

    void leaveArrivedInStrand(RemoteIo::IRemoteFileSystem& fileSystem);

    /** @brief Lines up for another destination, whose temporary file is @p partial. Nothing without a list. */
    std::shared_ptr<WrittenFiles::Turn>
    turnFor(Paths::RemotePath const& destination, Paths::RemotePath const& partial) const;

    std::expected<void, Error> openOrAdoptFileInStrand(RemoteIo::IRemoteFileSystem& fileSystem);

    /**
     * @brief The unsafe fast mode's open: the destination itself, created, or truncated when it may be overwritten.
     *        An existing destination that may not be overwritten fails the exclusive open, or the check before the
     *        open on a file system without an exclusive create.
     */
    std::expected<void, Error> openDestinationInStrand(RemoteIo::IRemoteFileSystem& fileSystem);

    /**
     * @brief Whether the destination is checked before a safe upload, see UploadOperationOptions::uncheckedUpToBytes.
     *        The rename refuses an existing destination by itself.
     */
    bool checksDestinationFirst() const;

    /**
     * @brief Fails with FileExists when the destination exists, with the error of the check when it cannot tell.
     */
    std::expected<void, Error> requireMissingDestinationInStrand(RemoteIo::IRemoteFileSystem& fileSystem) const;

    /**
     * @brief The FileExists error of a destination that may not be overwritten, logged.
     */
    Error destinationExists() const;

    /**
     * @brief Leases the transfer buffer for chunks of at most @p lengthLimit bytes.
     */
    std::expected<void, Error> leaseBufferInStrand(RemoteIo::IRemoteFileSystem& fileSystem, std::size_t lengthLimit);

    /**
     * @brief The remote file the upload writes to: the destination in the unsafe fast mode, else the temp file.
     */
    Paths::RemotePath const& writtenPath() const;

    /**
     * @brief Moves the temporary file of UploadOperationOptions::adoptPartialOf to tempPath_ when this upload has none
     *        there. A failure leaves the upload to start anew.
     */
    void takeOverPartialFileInStrand(RemoteIo::IRemoteFileSystem& fileSystem);

    /// Remote-heavy portion of prepare() — runs under a single strand umbrella.
    std::expected<void, Error> prepareInStrand(RemoteIo::IRemoteFileSystem& fileSystem);

    /// Remote-heavy portion of finalize() — runs under a single strand umbrella.
    std::expected<void, Error> finalizeInStrand(RemoteIo::IRemoteFileSystem& fileSystem);

    /**
     * @brief Whether the existing remote temp file @p temp ends like the same range of the source. Fails when the
     *        connection let it not tell, a part thrown away for that would be lost; an open that waits for a
     *        connection, see waitsForConnection, is one of those. The verdict on the same part and source is kept, so
     *        preparing again after a wait opens no extra stream.
     */
    std::expected<bool, Error>
    tempBelongsToSourceInStrand(RemoteIo::IRemoteFileSystem& fileSystem, RemoteIo::FileInformation const& temp);

    /**
     * @brief Compares the tail of the remote temp file of @p tempSize bytes with the same range of the source, see
     *        tempBelongsToSourceInStrand.
     */
    std::expected<bool, Error> tailMatchesInStrand(RemoteIo::IRemoteFileSystem& fileSystem, std::uint64_t tempSize);

    /**
     * @brief Opens the remote temp file of @p tempSize bytes to write on at its end, the source from there.
     */
    std::expected<void, Error> continueTemporaryFileInStrand(
        RemoteIo::IRemoteFileSystem& fileSystem,
        std::uint64_t tempSize,
        std::filesystem::perms permissions
    );

    /** @brief Ensures every ancestor directory of @p dir exists on the remote, creating
     *         any missing ones.  Idempotent: existing directories are left alone.
     *
     *  Walks up the chain via lstat and recurses into the grandparent before mkdir'ing
     *  the parent, so deeply-nested missing paths are created in one pass.
     *  Must be called from within the processing thread.
     */
    std::expected<void, Error>
    ensureRemoteDirectoryExistsInStrand(RemoteIo::IRemoteFileSystem& fileSystem, Paths::RemotePath const& dir);

    /**
     * @brief The mode the remote file is created with, always with owner write: the sanitized @p localPerms when
     *        inheriting (0444 when unknown), otherwise the configured file mode or 0660. The server's umask applies
     *        to it like to any new file.
     */
    std::filesystem::perms determinePerms(std::filesystem::perms localPerms) const;

    /**
     * @brief The mode the remote file is created with, see determinePerms, from the local permissions of the source.
     */
    std::filesystem::perms remoteFilePerms() const;

    /**
     * @brief Gives the remote file it writes to, see writtenPath, the modification time of the local file. A failure
     *        is only logged.
     */
    void applyModificationTimeInStrand(RemoteIo::IRemoteFileSystem& fileSystem);

    /**
     * @brief Looks up what content replaces, see replacedFile_, and the mode it leaves in contentPermissions_: that of
     *        the file where the server tells it, else filePermissions or 0660. Fails for a link, a directory or another
     *        kind of entry, where the lookup fails other than for a missing file, and for a part name that is too long.
     */
    std::expected<void, Error> lookUpContentDestinationInStrand(RemoteIo::IRemoteFileSystem& fileSystem);

    /**
     * @brief Gives the just opened, still empty part of content the owner and group of the file it replaces. Fails
     *        where the server refuses and the group differs, before any content is written.
     */
    std::expected<void, Error> keepContentOwnerInStrand(RemoteIo::IRemoteFileSystem& fileSystem) const;

    /**
     * @brief Gives the part of content exactly the mode of lookUpContentDestinationInStrand and tells
     *        UploadOperationOptions::onReplacing. Fails where the part's group is not the replaced file's, and where
     *        the mode cannot be set and the part would leave a file whose mode is known open to more users.
     */
    std::expected<void, Error> finishContentPartInStrand(RemoteIo::IRemoteFileSystem& fileSystem) const;

    /** @brief The error of content whose part cannot have the replaced file's group, logged. */
    std::expected<void, Error> groupNotKept() const;

    /**
     * @brief Tells UploadOperationOptions::onSent of the source once it replaced the destination, with its state
     *        unless it changed since it was opened.
     */
    void reportSent() const;

    void cleanup();

    /** @brief What the upload sends, for the log: the local path, or how many bytes of content. */
    std::string sourceText() const;

    /**
     * @brief What cancel() does, on the processing thread unless the session is gone: the transfer reads the local
     *        file and writes the temporary one there.
     */
    void cancelInStrand(bool adoptCancelState);

    /**
     * @brief Queues the removal of @p path on the strand of the transfer, after the file was closed on the server. A
     *        failure is only logged.
     */
    void removeRemoteFile(Paths::RemotePath const& path);

  private:
    /**
     * @brief A remote temp file and the source its tail was compared with.
     */
    struct CheckedPart
    {
        std::uint64_t size{0};
        std::uint64_t modified{0};
        std::uint32_t modifiedNanoseconds{0};
        std::optional<SentSource> source{};

        friend bool operator==(CheckedPart const&, CheckedPart const&) = default;
    };

    std::weak_ptr<RemoteIo::IRemoteFileSystem> fileSystem_;
    std::weak_ptr<RemoteIo::IRemoteFileStream> fileStream_;
    UploadOperationOptions options_;
    /** @brief options_.remotePath, unset when none was given. */
    Paths::RemotePath remotePath_{};
    /** @brief options_.localPath for the filesystem calls, empty when none was given. */
    std::filesystem::path localNativePath_{};
    /** @brief Where the upload is written before it replaces remotePath_. */
    Paths::RemotePath tempPath_{};
    /** @brief Lets others rename or delete a local file while it uploads, which a std::ifstream refuses on Windows. */
    UploadSource source_;
    /** @brief See lookUpContentDestinationInStrand, only for content. */
    std::filesystem::perms contentPermissions_{std::filesystem::perms::none};
    /** @brief The file content replaces, nothing for a new file. */
    std::optional<RemoteIo::FileInformation> replacedFile_{};
    bool isSymlink_{false};
    /** @brief The link was skipped, as the options want it. */
    bool leftSomethingOut_{false};
    /** @brief Why the transfer could not read the local file, the error its next work step fails with. */
    std::optional<Error> readFailure_{};
    /** @brief The state of the source right before it was opened, nothing when it could not be read. */
    std::optional<SentSource> sourceBeforeOpening_{};
    /** @brief The latest tail check and whether the part belonged to the source, see tempBelongsToSourceInStrand. */
    std::optional<std::pair<CheckedPart, bool>> tailCheck_{};
    /** @brief The upload continued a temp file an earlier one left, whose content is not known to be the source's. */
    bool continued_{false};
    /** @brief The upload opened tempPath_ to write to it, created anew or continued, or inherited it. */
    bool openedTemporaryFile_{false};
    /** @brief The file is written in the unsafe fast mode, decided when it is opened. */
    bool unsafeFast_{false};
    /** @brief The unsafe fast mode opened the destination, which holds a partial file until the upload completes. */
    bool openedDestination_{false};
    PartialFile partialFileOnCancel_{PartialFile::Discarded};
    /** @brief Bytes were left out of the part, nobody knows where: continuing it could complete a corrupt file. */
    bool partHasGaps_{false};
    std::size_t leftToUpload_{0};
    std::size_t totalSize_{0};
    RemoteIo::BufferLease buffer_;
    std::shared_ptr<RemoteIo::AsyncTransferContext> asyncTransferContext_;
};