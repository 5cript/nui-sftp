#pragma once

#include <backend/local_operation_queue.hpp>
#include <backend/rpc_helper.hpp>
#include <backend/sftp/kept_transfer_registry.hpp>
#include <ids/ids.hpp>
#include <shared_data/file_operations/partial_files_on_cancel.hpp>

#include <nui/rpc.hpp>
#include <boost/asio/any_io_executor.hpp>

#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

/**
 * @brief What a tab of the frontend has in the backend apart from its connection: its local operations, and the
 *        transfers a lost connection or a cancel left for the next one.
 *
 * It lives from the opening of the tab to its close. The Session of each connection the tab makes in that time shares
 * it, see SessionManager::addSession().
 */
class Workspace
{
  public:
    Workspace(Ids::WorkspaceId id, std::shared_ptr<LocalOperationQueue> localOperations);
    ~Workspace() = default;
    Workspace(Workspace const&) = delete;
    Workspace& operator=(Workspace const&) = delete;
    Workspace(Workspace&&) = delete;
    Workspace& operator=(Workspace&&) = delete;

    Ids::WorkspaceId const& id() const;
    LocalOperationQueue& localOperations();

    /**
     * @brief The operations that a connection did not finish. The next one takes them out to go on with them.
     *        Thread-safe.
     */
    KeptTransferRegistry& interrupted();

    /**
     * @brief Cancels the operation @p operationId that lost its connection. A transfer goes over to keptTransfers()
     *        with @p partialFiles Kept, or when partial files of it are on a server, which only a connection can
     *        delete. The local ones are deleted at once. From any thread.
     * @return Whether it went over.
     */
    bool cancelInterrupted(Ids::OperationId const& operationId, SharedData::PartialFilesOnCancel partialFiles);

    /** @brief The transfers that were canceled keeping their partial files. Thread-safe, never nullptr. */
    std::shared_ptr<KeptTransferRegistry> const& keptTransfers() const;

  private:
    Ids::WorkspaceId id_;
    std::shared_ptr<LocalOperationQueue> localOperations_;
    KeptTransferRegistry interrupted_{};
    std::shared_ptr<KeptTransferRegistry> keptTransfers_{std::make_shared<KeptTransferRegistry>()};
};

/**
 * @brief The open workspaces and their RPC.
 *
 * They work on a strand of their own. The one of the sessions waits for servers, during a connect for one, and local
 * work goes on meanwhile.
 */
class Workspaces
    : public RpcHelper::StrandRpc
    , public std::enable_shared_from_this<Workspaces>
{
  public:
    /**
     * @param localDeletionPrevented Read by the local operations on each delete the explorer asks for.
     */
    Workspaces(
        boost::asio::any_io_executor executor,
        Nui::Window& wnd,
        Nui::RpcHub& hub,
        std::shared_ptr<std::atomic_bool const> localDeletionPrevented
    );
    ~Workspaces() override = default;
    Workspaces(Workspaces const&) = delete;
    Workspaces& operator=(Workspaces const&) = delete;
    Workspaces(Workspaces&&) = delete;
    Workspaces& operator=(Workspaces&&) = delete;

    /**
     * @brief Handles, each with the workspace id first:
     *        "Workspace::open" and "Workspace::close",
     *        "Workspace::discardInterrupted" (operation ids), forgets what is left of interrupted operations,
     *        "Workspace::cancelInterrupted" (operation ids, SharedData::PartialFilesOnCancel), see
     *        Workspace::cancelInterrupted(). Replies with {kept}, the ids that are kept transfers now,
     *        "Workspace::forgetKept" (operation ids), forgets kept transfers, whose partial files stay,
     *        "Workspace::discardKept" (operation ids), deletes the partial files of kept transfers that have none on a
     *        server and replies with {discarded}, the ids nothing is kept under anymore. The others stay for a session,
     *        "LocalOperationQueue::addDelete" (operation id, local paths), the delete of explorer items,
     *        "LocalOperationQueue::addCopy" (operation id, SharedData::LocalCopyRequest), their copy or move,
     *        "LocalOperationQueue::cancel" (operation id), "LocalOperationQueue::cancelAll" and
     *        "LocalOperationQueue::pause" (whether to pause).
     */
    void registerRpc();

    /**
     * @brief The new workspace @p id, or the one that is open under this id. From any thread.
     */
    std::shared_ptr<Workspace> open(Ids::WorkspaceId const& id);

    /**
     * @brief The open workspace @p id, nullptr without one. From any thread.
     */
    std::shared_ptr<Workspace> find(Ids::WorkspaceId const& id) const;

    /**
     * @brief Cancels the local operations of the workspace @p id and forgets it. What else it holds goes with the last
     *        session that uses it. Assumed in strand.
     */
    void close(Ids::WorkspaceId const& id);

    /**
     * @brief Tells @p onCounted how many local operations the workspaces hold. From any thread, the answer comes on the
     *        strand of the workspaces.
     */
    void countLocalOperations(std::function<void(std::size_t count)> onCounted) const;

    /**
     * @brief Cancels the local operations of every workspace, then calls @p onCanceled on the strand of the
     *        workspaces. From any thread.
     */
    void cancelLocalOperations(std::function<void()> onCanceled);

    /**
     * @brief Closes every workspace and waits until none works any more. Never from within the strand.
     */
    void shutdown();

  private:
    std::vector<std::shared_ptr<Workspace>> all() const;

    /**
     * @brief Registers @p name for calls that begin with a workspace id. @p handler gets the reply, the workspace and
     *        the other parameters, a call for a workspace that is not open is answered with an error.
     */
    template <typename... ArgumentsT, typename HandlerT>
    void onWorkspace(std::string const& name, HandlerT handler);

    std::shared_ptr<std::atomic_bool const> localDeletionPrevented_;
    mutable std::mutex mutex_{};
    std::unordered_map<Ids::WorkspaceId, std::shared_ptr<Workspace>, Ids::IdHash> workspaces_{};
};
