#pragma once

#include <backend/sftp/bulk_resume_entry.hpp>
#include <backend/sftp/operation.hpp>
#include <ids/ids.hpp>
#include <paths/local_path.hpp>
#include <paths/remote_path.hpp>
#include <shared_data/file_operations/operation_type.hpp>

#include <cstddef>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>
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
 * @brief What is left of a transfer the user canceled that kept its partial files, or of an operation that lost its
 *        connection.
 */
struct KeptTransfer
{
    Operation::KeptPartialFiles partialFiles{};
    /** @brief Nothing when it cannot continue, it can only be discarded then. */
    std::optional<KeptContinuation> continuation{};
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
 * @brief What is left of transfers, keyed by operation id. A Workspace has two that outlive its sessions, the transfers
 *        canceled keeping their partial files and the operations a lost connection interrupted, so the card of either
 *        can go on or be discarded with another session. Entries stay until something takes them. Thread-safe.
 */
class KeptTransferRegistry
{
  public:
    KeptTransferRegistry() = default;
    ~KeptTransferRegistry() = default;
    KeptTransferRegistry(KeptTransferRegistry const&) = delete;
    KeptTransferRegistry& operator=(KeptTransferRegistry const&) = delete;
    KeptTransferRegistry(KeptTransferRegistry&&) = delete;
    KeptTransferRegistry& operator=(KeptTransferRegistry&&) = delete;

    /**
     * @brief Stores or replaces the kept transfer @p operationId.
     */
    void store(Ids::OperationId const& operationId, KeptTransfer transfer);

    /**
     * @brief Takes the kept transfer @p operationId out, nothing when none is stored.
     */
    std::optional<KeptTransfer> take(Ids::OperationId const& operationId);

    /**
     * @brief Deletes the partial files of the kept transfer @p operationId and takes it out, for when no session is
     *        connected: one with partial files on a server stays as it is.
     * @return Whether nothing is kept under @p operationId anymore.
     */
    bool discardWithoutSession(Ids::OperationId const& operationId);

    std::size_t size() const;

  private:
    mutable std::mutex mutex_;
    std::unordered_map<Ids::OperationId, KeptTransfer, Ids::IdHash> transfers_;
};
