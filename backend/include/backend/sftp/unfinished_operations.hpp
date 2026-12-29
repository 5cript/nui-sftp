#pragma once

#include <backend/sftp/bulk_resume_entry.hpp>
#include <backend/sftp/operation.hpp>
#include <backend/sftp/path_claims.hpp>
#include <ids/ids.hpp>
#include <paths/local_path.hpp>
#include <paths/remote_path.hpp>
#include <shared_data/file_operations/operation_type.hpp>
#include <shared_data/file_operations/partial_files_on_cancel.hpp>
#include <shared_data/file_operations/unfinished_operations.hpp>

#include <cstddef>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

/**
 * @brief A single file transfer a continuation queues again under its id.
 */
struct KeptSingleTransfer
{
    /** @brief Download or Upload. */
    SharedData::OperationType type{SharedData::OperationType::Download};
    Paths::LocalPath localPath{};
    Paths::RemotePath remotePath{};
    bool allowOverwrite{false};
    bool createMissingDirectories{false};
};

struct InterruptedRename
{
    Paths::RemotePath source{};
    Paths::RemotePath destination{};
};

/**
 * @brief The delete of one remote item.
 */
struct InterruptedDelete
{
    Paths::RemotePath target{};
    bool recursive{false};
};

/**
 * @brief How an operation is queued again: a bulk from its backup, a single one anew.
 */
using KeptContinuation = std::variant<BulkResumeEntry, KeptSingleTransfer, InterruptedRename, InterruptedDelete>;

/**
 * @brief What is left of a transfer the user canceled, or of an operation that lost its connection.
 */
struct UnfinishedOperation
{
    Operation::KeptPartialFiles partialFiles{};
    /** @brief Nothing when it cannot continue. */
    std::optional<KeptContinuation> continuation{};
    /** @brief They hear what other transfers do to its files until it is queued again. */
    WrittenFiles::Turns turns{};
    /** @brief Holds up the operations that wait for it until it was queued again and ended, or was canceled. */
    std::shared_ptr<PathClaims::Claim> claim{};
};

/**
 * @brief Deletes the local partial files @p paths, one that cannot be removed is logged.
 */
void removeLocalPartialFiles(std::vector<std::filesystem::path> const& paths);

/**
 * @brief Deletes the partial files @p paths through @p fileSystem, without waiting for it.
 */
void removeRemotePartialFiles(
    std::shared_ptr<RemoteIo::IRemoteFileSystem> const& fileSystem,
    std::vector<Paths::RemotePath> paths
);

/**
 * @brief The operations of a Workspace that did not finish and what is to become of each, keyed by operation id. The
 *        sessions of the workspace share it, so the next connection goes on with what the last one left. It is the
 *        only place that decides, the cards of the frontend show it. Thread-safe.
 *
 * An entry stays until its operation is queued again, its partial files are deleted or it is forgotten. While a session
 * queues it, which waits for the server, the user may change their mind: that is remembered and holds afterwards.
 */
class UnfinishedOperations
{
  public:
    using State = SharedData::UnfinishedState;
    using PartialFilesOnCancel = SharedData::PartialFilesOnCancel;

    UnfinishedOperations() = default;
    ~UnfinishedOperations() = default;
    UnfinishedOperations(UnfinishedOperations const&) = delete;
    UnfinishedOperations& operator=(UnfinishedOperations const&) = delete;
    UnfinishedOperations(UnfinishedOperations&&) = delete;
    UnfinishedOperations& operator=(UnfinishedOperations&&) = delete;

    /**
     * @brief Stores or replaces the operation @p operationId. @p state is Interrupted or Kept.
     * @return What it is now: Stopped instead of Kept without partial files.
     */
    State store(Ids::OperationId const& operationId, UnfinishedOperation operation, State state);

    /** @brief None when nothing is left of @p operationId. */
    State state(Ids::OperationId const& operationId) const;

    std::optional<UnfinishedOperation> find(Ids::OperationId const& operationId) const;

    /**
     * @brief What to queue again for @p operationId, which is Resuming until resumed() or refused(). Nothing when it
     *        cannot continue, or is not @p expected any more because the user canceled it. Kept stands for Stopped
     *        too.
     */
    std::optional<UnfinishedOperation> beginResume(Ids::OperationId const& operationId, State expected);

    /**
     * @brief @p operationId is queued, it is no unfinished operation any more.
     * @return How the user canceled it since beginResume(). The caller has to cancel it then.
     */
    std::optional<PartialFilesOnCancel> resumed(Ids::OperationId const& operationId);

    /**
     * @brief @p operationId could not be queued. It is again what it was before, unless the user canceled it meanwhile.
     */
    State refused(Ids::OperationId const& operationId);

    /**
     * @brief Cancels @p operationId. A transfer is Kept or Stopped when @p partialFiles says so. Otherwise its local
     *        partial files are deleted at once, and it is ToDelete when others are on a server. Files that are
     *        @p inUse, or that another unfinished operation goes on with, stay and are not its own any more.
     * @return What it is now. Resuming when a session is queueing it: that session cancels it.
     */
    State cancel(
        Ids::OperationId const& operationId,
        PartialFilesOnCancel partialFiles,
        Operation::KeptPartialFiles const& inUse = {}
    );

    /**
     * @brief No connection can go on with @p operationId. As if canceled deleting its partial files, but whoever waits
     *        to delete what it did not get done stays held up.
     */
    void giveUp(Ids::OperationId const& operationId);

    /**
     * @brief Forgets @p operationId, its partial files stay.
     * @return Whether it was there.
     */
    bool forget(Ids::OperationId const& operationId);

    struct RemotePartialFiles
    {
        Ids::OperationId operationId{};
        std::vector<Paths::RemotePath> paths{};
    };
    /**
     * @brief The files of all operations that are ToDelete, without those that are @p inUse or that another unfinished
     *        operation goes on with. An operation may have none left then.
     */
    std::vector<RemotePartialFiles> toDelete(Operation::KeptPartialFiles const& inUse = {}) const;

    /**
     * @brief The partial files of @p operationId on the server are gone. Does nothing when it is not ToDelete any more.
     */
    void deleted(Ids::OperationId const& operationId);

    std::size_t size() const;

  private:
    struct Entry
    {
        UnfinishedOperation operation{};
        State state{State::Interrupted};
        /** @brief What it was before it was Resuming. */
        State before{State::Interrupted};
        /** @brief How the user canceled it while it was Resuming. */
        std::optional<PartialFilesOnCancel> canceled{};
    };

    /**
     * @brief Turns @p entry into what a cancel makes of it, None when it can go.
     * @return The local files to delete, and its claim to end without the lock.
     */
    std::pair<std::vector<std::filesystem::path>, std::shared_ptr<PathClaims::Claim>> cancelEntry(
        Ids::OperationId const& operationId,
        Entry& entry,
        PartialFilesOnCancel partialFiles,
        Operation::KeptPartialFiles const& inUse
    ) const;

    /**
     * @brief The partial files of @p entry that only it needs: not @p inUse, and no other entry goes on with them.
     */
    Operation::KeptPartialFiles
    ownFiles(Ids::OperationId const& operationId, Entry const& entry, Operation::KeptPartialFiles const& inUse) const;

    mutable std::mutex mutex_;
    std::unordered_map<Ids::OperationId, Entry, Ids::IdHash> operations_;
};
