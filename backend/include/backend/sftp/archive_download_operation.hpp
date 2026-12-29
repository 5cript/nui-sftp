#pragma once

#include <backend/sftp/operation.hpp>
#include <backend/sftp/scan_operation.hpp>
#include <backend/sftp/scan_phase.hpp>
#include <paths/local_path.hpp>
#include <remote_io/async/buffer_provider.hpp>
#include <remote_io/async/transfer_context.hpp>
#include <remote_io/remote_file_system.hpp>
#include <tar_archive/archive.hpp>
#include <tar_archive/writer.hpp>
#include <tar_archive/entry_writer.hpp>
#include <tar_archive/compression.hpp>
#include <shared_data/directory_entry.hpp>
#include <shared_data/file_operations/archive_download_root.hpp>
#include <tar_archive/member_header.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

/**
 * @brief Packs a set of remote files into a single tar[.gz|.bz2|.zst|.xz] archive
 *        written to a local path.
 *
 * Each entry is streamed: we open the remote file, read it in fixed-size
 * chunks on the file system's strand, and feed each chunk to a TarArchive::EntryWriter
 * whose underlying sink writes to a local std::ofstream (plus a compression layer
 * when requested). Nothing is buffered whole — the largest resident buffer is the
 * per-chunk 64 KiB scratch buffer.
 *
 * V1 scope: only regular files. Directory entries in @p options.entries are
 * silently skipped; callers should flatten directories ahead of time.
 */
class ArchiveDownloadOperation : public Operation
{
  public:
    struct Options
    {
        /**
         * @brief Progress callback. @p current / @p max is the byte-count across the
         *        *entire* archive (sum of all entry payloads), so progress bars
         *        advance smoothly over multi-file archives.
         */
        std::function<void(
            std::uint64_t min,
            std::uint64_t max,
            std::uint64_t current,
            std::make_signed_t<std::size_t> bytesPerSecond
        )>
            progressCallback = [](auto, auto, auto, auto) {};

        /**
         * @brief Roots to archive. Each entry represents one item the user selected:
         *
         *  - If type == Regular, the file is added under its basename.
         *  - If type == Directory, a directory entry is added plus every
         *    recursively-listed file/subdirectory under it. Archive-relative
         *    paths are rooted at the selection's basename so e.g. selecting
         *    `/remote/foo/` produces tar entries `foo/`, `foo/bar.txt`,
         *    `foo/sub/`, `foo/sub/baz.txt`.
         *  - Other types (symlinks, devices, ...) are silently skipped.
         *
         * A root that is the remote root directory has no name and is refused.
         */
        std::vector<SharedData::ArchiveDownloadRoot> roots{};

        /** @brief Destination archive path on the local filesystem. */
        Paths::LocalPath localArchivePath{};

        /** @brief Compression codec. Use TarArchive::Compression::Auto to pick from the extension. */
        TarArchive::Compression compression{TarArchive::Compression::Auto};

        /** @brief Codec-specific tuning. */
        TarArchive::CompressionOptions compressionOptions{};

        /** @brief Archive suffix used during the transfer; rename-on-finalise. */
        std::string tempFileSuffix{".filepart"};

        /** @brief Refuse to overwrite a pre-existing final archive. */
        bool mayOverwrite{false};
        /** @brief Mark the archive as downloaded from the internet, see Utility::markAsDownloaded. */
        bool markAsDownloaded{true};

        /** @brief Create any missing parents of @ref localArchivePath. */
        bool createMissingDirectories{false};

        std::chrono::seconds futureTimeout{5};
    };

    ArchiveDownloadOperation(std::weak_ptr<RemoteIo::IRemoteFileSystem> fileSystem, Options options);
    ~ArchiveDownloadOperation() override;
    ArchiveDownloadOperation(ArchiveDownloadOperation const&) = delete;
    ArchiveDownloadOperation& operator=(ArchiveDownloadOperation const&) = delete;
    ArchiveDownloadOperation(ArchiveDownloadOperation&&) = delete;
    ArchiveDownloadOperation& operator=(ArchiveDownloadOperation&&) = delete;

    PathClaims::Uses uses() const override;
    bool leftSomethingOut() const noexcept override
    {
        return leftSomethingOut_;
    }
    std::expected<WorkStatus, Error> work() override;
    std::expected<WorkStatus, Error> workInStrand() override;

    // The scan phase blocks on file system futures, so it runs off the strand like a standalone scan.
    bool usesStrand() const noexcept override
    {
        return scanPhase_ == nullptr;
    }

    bool isBarrier() const noexcept override
    {
        return scanPhase_ != nullptr;
    }

    /**
     * @brief Scans the directory root of @p scan before packing; roots are scanned in the order added.
     */
    void addScanRoot(std::unique_ptr<ScanOperation> scan);

    bool scanning() const noexcept
    {
        return scanPhase_ != nullptr;
    }

    int parallelWorkDoable(int) const noexcept override
    {
        return 1;
    }

    SharedData::OperationType type() const override
    {
        return SharedData::OperationType::ArchiveDownload;
    }

    RemoteIo::ProcessingStrand* strand() const override
    {
        return strandOf(fileSystem_);
    }

    std::expected<void, Error> cancel(bool adoptCancelState) override;
    /**
     * @brief Restarts the rate sample on resume, a paused queue does not work on the archive.
     */
    void pause(bool doPause) override;

    /**
     * @brief Ingest a preceding ScanOperation's walk of @p remoteRootPath.
     *        Called by OperationQueue's scan-complete dispatcher before this
     *        operation runs; when prepareInStrand later flattens its roots it
     *        consults the stored map and reuses these entries instead of
     *        re-recursing, so the scan work is visible (as a separate card)
     *        rather than silently buried inside prepare.
     *
     *        Safe to call multiple times — one call per directory root in
     *        @ref Options::roots.  Matching is by @p remoteRootPath, the
     *        path of the root.
     *
     *        Threading: invoked on the queue's asio strand between processing
     *        strand work batches, so no extra synchronisation is required
     *        against prepareInStrand (which runs on the processing strand).
     */
    void setScanResultForRoot(
        Paths::RemotePath const& remoteRootPath,
        std::vector<SharedData::DirectoryEntry> entries,
        std::uint64_t totalBytes
    );

  private:
    /**
     * @brief Pairs an archive-relative metadata record (what goes into the tar
     *        header) with the full remote path the operation actually opens
     *        on the remote file system. Directory entries have an empty remote
     *        path since they carry no payload.
     */
    struct ResolvedEntry
    {
        TarArchive::MemberHeader header{};
        Paths::RemotePath source{};
    };

    std::optional<WrittenFiles::Writer> writer() const override;

    /** @brief When an existing archive is replaced, see Options::mayOverwrite. */
    ReplaceRule replaceRule() const;

    std::expected<void, Error> prepareInStrand(RemoteIo::IRemoteFileSystem& fileSystem);
    /**
     * @brief Resolves the roots into archive members: a file root by a fresh lstat, a directory root from its scan.
     */
    std::expected<void, Error> flattenRootsInStrand(RemoteIo::IRemoteFileSystem& fileSystem);
    /**
     * @brief Expand a preceding ScanOperation's flat entry vector into the
     *        op's ResolvedEntry list, prefixing each entry's tar path with
     *        @p archivePrefix and composing remote paths under
     *        @p remoteRoot. Index 0 (the synthetic scan root) is
     *        skipped because the root directory entry is emitted separately
     *        by flattenRootsInStrand.
     */
    void appendPrescannedInStrand(
        std::vector<SharedData::DirectoryEntry> const& entries,
        Paths::RemotePath const& remoteRoot,
        Paths::RelativePath const& archivePrefix
    );
    std::expected<void, Error> openNextEntryInStrand(RemoteIo::IRemoteFileSystem& fileSystem);

    /**
     * @brief Reads at most @p bytes of the entry, what the transfer rate limit permits of nextChunkBytes(). Ends
     *        an entry nothing is left of.
     */
    std::expected<bool, Error> readChunkInStrand(std::size_t bytes);

    /**
     * @brief How much content of the entry the next readChunkInStrand moves at most.
     */
    std::size_t nextChunkBytes() const;
    std::expected<void, Error> finaliseEntryInStrand();
    std::expected<void, Error> finaliseArchiveInStrand();
    bool isPayloadEntry(ResolvedEntry const& entry) const noexcept;

    void cleanup();

  private:
    std::weak_ptr<RemoteIo::IRemoteFileSystem> fileSystem_;
    Options options_;
    std::vector<ResolvedEntry> resolvedEntries_{};
    /** @brief Links and special files have no place in the archive. */
    bool leftSomethingOut_{false};
    std::optional<TarArchive::Writer> writer_{std::nullopt};
    std::optional<TarArchive::EntryWriter> currentEntry_{std::nullopt};
    std::weak_ptr<RemoteIo::IRemoteFileStream> currentStream_{};
    std::size_t currentEntryIndex_{0u};
    std::uint64_t currentEntryBytesRead_{0u};
    std::uint64_t totalBytesTransferred_{0u};
    std::uint64_t totalPayloadBytes_{0u};
    RemoteIo::BufferLease buffer_;
    /** @brief options_.localArchivePath for the filesystem calls, empty when none was given. */
    std::filesystem::path localArchiveNativePath_{};
    std::filesystem::path tempPath_{};
    /** @brief The download created tempPath_, which must go unless it is moved into place. */
    bool tempCreated_{false};
    /**
     * @brief Pre-scanned entry lists delivered by preceding ScanOperation(s),
     *        keyed by the directory root's remote full path. flattenRoots
     *        looks each directory root up here before falling back to a live
     *        recurseIntoDirectoryInStrand listing.
     */
    std::map<Paths::RemotePath, std::pair<std::vector<SharedData::DirectoryEntry>, std::uint64_t>>
        prescannedRoots_{};
    /**
     * @brief Reused purely for its bytes-transferred + B/s meter machinery;
     *        the async pause/cancel side of the class is unused here because
     *        archive download drives chunks via readSomeInStrand rather than
     *        the FileStream async path that normally owns this context.
     */
    std::shared_ptr<RemoteIo::AsyncTransferContext> throughputMeter_{
        std::make_shared<RemoteIo::AsyncTransferContext>()
    };
    std::unique_ptr<ScanPhase<ScanOperation>> scanPhase_{};
};
