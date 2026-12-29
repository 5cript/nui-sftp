#pragma once

#include <frontend/session_components/operation_queue/server_operations.hpp>

#include <ids/ids.hpp>
#include <paths/paths.hpp>
#include <shared_data/file_operations/archive_download_root.hpp>
#include <shared_data/file_operations/bulk_delete_request.hpp>
#include <shared_data/file_operations/bulk_transfer_request.hpp>
#include <shared_data/file_operations/remote_copy_request.hpp>
#include <shared_data/file_operations/operation_mode.hpp>
#include <shared_data/file_operations/resumed_operations.hpp>
#include <shared_data/file_operations/scan_progress.hpp>
#include <shared_data/sync/diff.hpp>
#include <shared_data/sync/diff_snapshot.hpp>
#include <shared_data/sync/diff_summary.hpp>
#include <shared_data/sync/diff_tree_node.hpp>
#include <shared_data/sync/sync_execution.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class FileEngine;
class OperationQueue;

/**
 * @brief The operations of a session on its server. It works for as long as the connection does: a session without a
 *        connection has none and cannot queue anything on a server. Its operations show as cards in an OperationQueue.
 */
class RemoteOperationQueue : public ServerOperations
{
  public:
    struct Params
    {
        /** @brief Shows the operations, outlives this. */
        OperationQueue* cards = nullptr;
        std::shared_ptr<FileEngine> fileEngine{};
        Ids::SessionId sessionId{};
        Ids::WorkspaceId workspaceId{};
    };

    /**
     * @brief Takes over the pause and the transfer limit the cards show.
     */
    explicit RemoteOperationQueue(Params params);
    ~RemoteOperationQueue() override;

    /**
     * @brief The connection is gone or the session ends: hears no more of the backend, and the cards show what did not
     *        end as interrupted.
     */
    void disconnect();

    std::shared_ptr<FileEngine> fileEngine() const;

    /**
     * @brief Goes on with the operations that the last connection left behind, with what they transferred already, and
     *        deletes the partial files that waited for a server. Once the file system channel is open, until then the
     *        cards say that it is not.
     */
    void resumeInterrupted();

    void enqueueDownload(
        Paths::RemotePath const& source,
        Paths::LocalPath const& destination,
        std::uint64_t sizeBytes,
        std::function<void(std::optional<Ids::OperationId> const&, std::string const& info)> onComplete,
        bool allowOverwrite,
        bool insertRefresh,
        bool createMissingDirectories = false,
        SharedData::OperationMode mode = SharedData::OperationMode::Queued
    );
    void enqueueUpload(
        Paths::LocalPath const& source,
        Paths::RemotePath const& destination,
        std::uint64_t sizeBytes,
        std::function<void(std::optional<Ids::OperationId> const&, std::string const& info)> onComplete,
        bool allowOverwrite,
        bool insertRefresh,
        bool createMissingDirectories = false,
        SharedData::OperationMode mode = SharedData::OperationMode::Queued
    );
    void enqueueRename(
        Paths::RemotePath const& oldPath,
        Paths::RemotePath const& newPath,
        std::function<void(std::optional<Ids::OperationId> const&, std::string const& info)> onComplete,
        SharedData::OperationMode mode = SharedData::OperationMode::Queued
    );
    void enqueueDelete(
        std::vector<Paths::RemotePath> const& paths,
        bool recursive,
        std::function<void(std::optional<std::vector<Ids::OperationId>> const&, std::string const& info)> onComplete,
        SharedData::OperationMode mode = SharedData::OperationMode::Queued
    );

    /**
     * @brief Bulk-add downloads from a pre-known entry list.  One RPC for the
     *        whole batch; backend skips the per-file lstat and amortizes the
     *        SSH thread-switch across all entries in a single strand dispatch.
     *
     * @param entries         Mixed file + directory entries (set isDirectory
     *                        + sizeBytes accordingly).
     * @param allowOverwrite  Applied to every entry.
     * @param insertRefresh   Applied to every entry.
     * @param mode            Queue vs. priority-queue for the batch.
     * @param onEachComplete  Called once per entry upon its completion; the
     *                        OperationId allows per-entry completion tracking.
     *                        May be empty if the caller only needs the bulk
     *                        acknowledgement.
     * @param onBulkAck       Called once when the backend acknowledges the
     *                        batch (before per-entry completions fire).
     * @param onEnqueued      Invoked synchronously with the pre-generated
     *                        per-entry OperationIds (same order as @p entries)
     *                        before the RPC dispatches.  Lets callers register
     *                        transfer-progress callbacks per entry.
     */
    void enqueueBulkDownload(
        std::vector<SharedData::BulkDownloadEntry> entries,
        bool allowOverwrite,
        bool insertRefresh,
        SharedData::OperationMode mode,
        std::function<void(Ids::OperationId const& opId, bool success)> onEachComplete,
        std::function<void(bool success, std::string const& info)> onBulkAck,
        std::function<void(std::vector<Ids::OperationId> const& opIds)> onEnqueued = {}
    );

    /**
     * @brief Enqueue an archive-download: pack a list of remote files into one
     *        local tar[.ext] archive. @p compressionCodec is the raw int value
     *        of TarArchive::Compression (None=1, Gzip=2, Bzip2=3, Zstd=4, Xz=5
     *        see the archive_transfer_dialog.hpp local enum); the frontend
     *        stays agnostic of codec specifics. @p compressionLevel is in the
     *        codec's own range and @p xzExtreme only applies to xz.
     */
    void enqueueArchiveDownload(
        std::vector<SharedData::ArchiveDownloadRoot> roots,
        Paths::LocalPath const& localArchivePath,
        int compressionCodec,
        int compressionLevel,
        bool xzExtreme,
        bool mayOverwrite,
        SharedData::OperationMode mode,
        std::function<void(std::optional<Ids::OperationId> const&, std::string const& info)> onOperationCreated
    );

    /** @brief Upload analogue of enqueueArchiveDownload, see its docs. */
    void enqueueArchiveUpload(
        std::vector<Paths::LocalPath> localPaths,
        Paths::RemotePath const& remoteArchivePath,
        int compressionCodec,
        int compressionLevel,
        bool xzExtreme,
        bool mayOverwrite,
        SharedData::OperationMode mode,
        std::function<void(std::optional<Ids::OperationId> const&, std::string const& info)> onOperationCreated
    );

    /** @brief Upload analogue of enqueueBulkDownload, see its docs. */
    void enqueueBulkUpload(
        std::vector<SharedData::BulkUploadEntry> entries,
        bool allowOverwrite,
        bool insertRefresh,
        SharedData::OperationMode mode,
        std::function<void(Ids::OperationId const& opId, bool success)> onEachComplete,
        std::function<void(bool success, std::string const& info)> onBulkAck,
        std::function<void(std::vector<Ids::OperationId> const& opIds)> onEnqueued = {}
    );

    /** @brief Bulk delete: one bulk-delete card for all file entries plus
     *         standard Scan+Delete pairs for any directory entries.
     *  @param onEnqueued  Invoked synchronously with the aggregate file-bulk
     *                     OperationId before the RPC dispatches. */
    void enqueueBulkDelete(
        std::vector<SharedData::BulkDeleteEntry> entries,
        bool insertRefresh,
        SharedData::OperationMode mode,
        std::function<void(bool success)> onBulkComplete,
        std::function<void(bool success, std::string const& info)> onBulkAck,
        std::function<void(Ids::OperationId const& bulkOpId)> onEnqueued = {}
    );

    /**
     * @brief Copies or moves the items of @p request within the server as one operation. @p onAck runs once with why
     *        it was not queued, or with nothing.
     */
    void enqueueCopy(
        SharedData::RemoteCopyRequest request,
        std::function<void(std::optional<std::string> const& error)> onAck
    );

    /**
     * @brief Opens a backend SyncSession and kicks both scans.  The two scans build
     *        sorted ScanNode trees on the backend; no entry payloads cross RPC.
     *
     *        The frontend learns when each side finishes via the per-side phase-done
     *        callback (separate from scan-progress events).  A backend
     *        @c onSyncDiffProgress stream — registered here too — is routed to the
     *        provider-level progress callback so the Comparing phase can animate.
     *
     * @param syncSessionId  Pre-allocated session id; reused across later RPCs.
     */
    void openSyncSession(
        Ids::SyncSessionId syncSessionId,
        std::filesystem::path localPath,
        std::filesystem::path remotePath,
        bool respectIgnoreFiles,
        bool recursive,
        bool ignoreHidden,
        std::function<void(SharedData::ScanProgress const&)> onRemoteProgress,
        std::function<void(SharedData::ScanProgress const&)> onLocalProgress,
        std::function<void(/*isLocal=*/bool)> onScanPhaseDone,
        std::function<void(std::string const& reason)> onScanFailed,
        std::function<void(std::uint64_t compared)> onDiffProgress
    );

    /**
     * @brief Clears per-session routing state installed by @ref openSyncSession.
     *        Called when the provider tears down (dialog close or session drop).
     */
    void clearSyncSessionRouting(Ids::SyncSessionId syncSessionId);

    void recomputeSyncDiff(
        Ids::SyncSessionId syncSessionId,
        SharedData::Sync::DiffOptions options,
        SharedData::Sync::LoadedParents loadedParents,
        std::function<void(SharedData::Sync::DiffSnapshot)> onSnapshot
    );

    void loadSyncDiffChildren(
        Ids::SyncSessionId syncSessionId,
        SharedData::Sync::DiffSection section,
        std::string const& parentRelKey,
        std::uint64_t generation,
        std::function<void(std::vector<SharedData::Sync::DiffTreeNode>)> onResolved,
        std::function<void(std::string const&)> onRejected
    );

    void executeSyncSelection(
        SharedData::Sync::SyncExecutionRequest request,
        std::function<void(SharedData::Sync::SyncExecutionResult)> onResolved,
        std::function<void(std::string const&)> onRejected
    );

    void cancelSyncDiff(Ids::SyncSessionId syncSessionId);
    void closeSyncSession(Ids::SyncSessionId syncSessionId);

    void cancel(
        Ids::OperationId const& operationId,
        bool keepPartialFiles,
        std::function<void()> onCanceled,
        std::function<void()> onLost
    ) override;
    void cancelAll(
        CancelAll::Variant variant,
        std::function<void()> onCanceled,
        std::function<void()> onLost
    ) override;
    void pause(bool doPause) override;
    void move(Ids::OperationId const& operationId, std::size_t newIndex) override;
    void limitTransfers(TransferLimit::Limits const& limits) override;
    void unsafeFast(bool enable, std::function<void()> onChanged) override;
    void resume(Ids::OperationId const& operationId) override;
    void continueKept(Ids::OperationId const& operationId) override;
    void forgetKept(std::vector<Ids::OperationId> operationIds) override;
    void discardKept(std::vector<Ids::OperationId> operationIds) override;

  private:
    void listenToQueue();
    void listenToSyncSessions();

    /**
     * @brief Asks the backend to go on with the interrupted operations @p operationIds and to delete the partial files
     *        that waited for a connection.
     *
     * @param isAskedFor Whether the user continues these, or a new connection goes on with all it can.
     */
    void askToResume(std::vector<Ids::OperationId> const& operationIds, bool isAskedFor);

  private:
    struct Implementation;
    std::unique_ptr<Implementation> impl_;
};
