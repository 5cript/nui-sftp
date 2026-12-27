#include <backend/workspace.hpp>
#include <shared_data/error_or_success.hpp>
#include <shared_data/file_operations/local_copy_request.hpp>
#include <log/log.hpp>

#include <nui/utility/scope_exit.hpp>
#include <fmt/format.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <expected>
#include <future>
#include <iterator>
#include <ranges>
#include <string>
#include <tuple>
#include <utility>
#include <variant>

namespace
{
    void answer(RpcHelper::RpcOnce const& reply, std::expected<void, std::string> const& result)
    {
        if (!result)
            return reply.error(result.error());
        reply(SharedData::success());
    }

    /**
     * @brief Whether @p left can go on and transfers files.
     */
    bool isTransfer(KeptTransfer const& left)
    {
        if (!left.continuation)
            return false;
        if (auto const* const bulk = std::get_if<BulkResumeEntry>(&*left.continuation))
            return !std::holds_alternative<SharedData::BulkDeleteRequest>(bulk->request);
        return std::holds_alternative<KeptSingleTransfer>(*left.continuation);
    }
}

Workspace::Workspace(Ids::WorkspaceId id, std::shared_ptr<LocalOperationQueue> localOperations)
    : id_{std::move(id)}
    , localOperations_{std::move(localOperations)}
{}

Ids::WorkspaceId const& Workspace::id() const
{
    return id_;
}

LocalOperationQueue& Workspace::localOperations()
{
    return *localOperations_;
}

KeptTransferRegistry& Workspace::interrupted()
{
    return interrupted_;
}

bool Workspace::cancelInterrupted(Ids::OperationId const& operationId, SharedData::PartialFilesOnCancel partialFiles)
{
    auto left = interrupted_.take(operationId);
    if (!left)
        return false;
    if (partialFiles == SharedData::PartialFilesOnCancel::Kept && isTransfer(*left))
    {
        keptTransfers_->store(operationId, *std::move(left));
        return true;
    }
    removeLocalPartialFiles(std::exchange(left->partialFiles.local, {}));
    if (left->partialFiles.remote.empty())
        return false;
    keptTransfers_->store(operationId, *std::move(left));
    return true;
}

std::shared_ptr<KeptTransferRegistry> const& Workspace::keptTransfers() const
{
    return keptTransfers_;
}

Workspaces::Workspaces(
    boost::asio::any_io_executor executor,
    Nui::Window& wnd,
    Nui::RpcHub& hub,
    std::shared_ptr<std::atomic_bool const> localDeletionPrevented
)
    : RpcHelper::StrandRpc{executor, wnd, hub}
    , localDeletionPrevented_{std::move(localDeletionPrevented)}
{}

template <typename... ArgumentsT, typename HandlerT>
void Workspaces::onWorkspace(std::string const& name, HandlerT handler)
{
    on(name).perform(
        [weak = weak_from_this(), handler = std::move(handler)](
            RpcHelper::RpcOnce&& reply, Ids::WorkspaceId id, ArgumentsT... arguments
        )
        {
            const auto self = weak.lock();
            const auto workspace = self ? self->find(id) : nullptr;
            if (!workspace)
                return reply.error(fmt::format("There is no open workspace '{}'", id.value()));
            handler(std::move(reply), *workspace, std::move(arguments)...);
        }
    );
}

void Workspaces::registerRpc()
{
    using OperationIds = std::vector<Ids::OperationId>;

    // Not on the strand: a connect that follows finds the workspace, and it runs on the strand of the sessions.
    on("Workspace::open")
        .performOffStrand(
            [weak = weak_from_this()](RpcHelper::RpcOnce&& reply, Ids::WorkspaceId id)
            {
                if (const auto self = weak.lock(); self)
                    self->open(id);
                reply(SharedData::success());
            }
        );
    on("Workspace::close")
        .perform(
            [weak = weak_from_this()](RpcHelper::RpcOnce&& reply, Ids::WorkspaceId id)
            {
                if (const auto self = weak.lock(); self)
                    self->close(id);
                reply(SharedData::success());
            }
        );

    onWorkspace<OperationIds>(
        "Workspace::discardInterrupted",
        [](RpcHelper::RpcOnce&& reply, Workspace& workspace, OperationIds const& operationIds)
        {
            for (auto const& operationId : operationIds)
                std::ignore = workspace.interrupted().take(operationId);
            reply(SharedData::success());
        }
    );
    onWorkspace<OperationIds, SharedData::PartialFilesOnCancel>(
        "Workspace::cancelInterrupted",
        [](RpcHelper::RpcOnce&& reply,
            Workspace& workspace,
            OperationIds const& operationIds,
            SharedData::PartialFilesOnCancel partialFiles)
        {
            OperationIds kept{};
            std::ranges::copy_if(
                operationIds,
                std::back_inserter(kept),
                [&workspace, partialFiles](Ids::OperationId const& operationId)
                {
                    return workspace.cancelInterrupted(operationId, partialFiles);
                }
            );
            reply({{"success", true}, {"kept", kept}});
        }
    );
    onWorkspace<OperationIds>(
        "Workspace::forgetKept",
        [](RpcHelper::RpcOnce&& reply, Workspace& workspace, OperationIds const& operationIds)
        {
            for (auto const& operationId : operationIds)
                std::ignore = workspace.keptTransfers()->take(operationId);
            reply(SharedData::success());
        }
    );
    onWorkspace<OperationIds>(
        "Workspace::discardKept",
        [](RpcHelper::RpcOnce&& reply, Workspace& workspace, OperationIds const& operationIds)
        {
            OperationIds discarded{};
            std::ranges::copy_if(
                operationIds,
                std::back_inserter(discarded),
                [&workspace](Ids::OperationId const& operationId)
                {
                    return workspace.keptTransfers()->discardWithoutSession(operationId);
                }
            );
            reply({{"success", true}, {"discarded", discarded}});
        }
    );

    onWorkspace<Ids::OperationId, std::vector<std::string>>(
        "LocalOperationQueue::addDelete",
        [](RpcHelper::RpcOnce&& reply,
            Workspace& workspace,
            Ids::OperationId operationId,
            std::vector<std::string> const& paths)
        {
            answer(reply, workspace.localOperations().addExplorerDelete(std::move(operationId), paths));
        }
    );
    onWorkspace<Ids::OperationId, SharedData::LocalCopyRequest>(
        "LocalOperationQueue::addCopy",
        [](RpcHelper::RpcOnce&& reply,
            Workspace& workspace,
            Ids::OperationId operationId,
            SharedData::LocalCopyRequest request)
        {
            answer(
                reply,
                workspace.localOperations().addCopy({
                    .operationId = std::move(operationId),
                    .request = std::move(request),
                })
            );
        }
    );
    onWorkspace<Ids::OperationId>(
        "LocalOperationQueue::cancel",
        [](RpcHelper::RpcOnce&& reply, Workspace& workspace, Ids::OperationId const& operationId)
        {
            workspace.localOperations().cancel(operationId);
            reply(SharedData::success());
        }
    );
    onWorkspace<>(
        "LocalOperationQueue::cancelAll",
        [](RpcHelper::RpcOnce&& reply, Workspace& workspace)
        {
            workspace.localOperations().cancelAll();
            reply(SharedData::success());
        }
    );
    onWorkspace<bool>(
        "LocalOperationQueue::pause",
        [](RpcHelper::RpcOnce&& reply, Workspace& workspace, bool doPause)
        {
            workspace.localOperations().pause(doPause);
            reply(SharedData::success());
        }
    );
}

std::shared_ptr<Workspace> Workspaces::open(Ids::WorkspaceId const& id)
{
    const std::scoped_lock lock{mutex_};
    auto& workspace = workspaces_[id];
    if (!workspace)
    {
        workspace = std::make_shared<Workspace>(
            id, std::make_shared<LocalOperationQueue>(executor_, strand_, *wnd_, *hub_, localDeletionPrevented_)
        );
    }
    return workspace;
}

std::shared_ptr<Workspace> Workspaces::find(Ids::WorkspaceId const& id) const
{
    const std::scoped_lock lock{mutex_};
    const auto found = workspaces_.find(id);
    return found == workspaces_.end() ? nullptr : found->second;
}

void Workspaces::close(Ids::WorkspaceId const& id)
{
    const auto workspace = [this, &id]() -> std::shared_ptr<Workspace>
    {
        const std::scoped_lock lock{mutex_};
        auto closed = workspaces_.extract(id);
        return closed.empty() ? nullptr : std::move(closed.mapped());
    }();
    if (!workspace)
        return Log::warn("There is no open workspace '{}' to close", id.value());
    workspace->localOperations().close();
}

std::vector<std::shared_ptr<Workspace>> Workspaces::all() const
{
    const std::scoped_lock lock{mutex_};
    return workspaces_ | std::views::values | std::ranges::to<std::vector>();
}

void Workspaces::countLocalOperations(std::function<void(std::size_t count)> onCounted) const
{
    within_strand_do(
        [weak = weak_from_this(), onCounted = std::move(onCounted)]()
        {
            std::size_t count = 0u;
            if (const auto self = weak.lock(); self)
            {
                for (auto const& workspace : self->all())
                    count += workspace->localOperations().operationCount();
            }
            onCounted(count);
        }
    );
}

void Workspaces::cancelLocalOperations(std::function<void()> onCanceled)
{
    within_strand_do(
        [weak = weak_from_this(), onCanceled = std::move(onCanceled)]()
        {
            if (const auto self = weak.lock(); self)
            {
                for (auto const& workspace : self->all())
                    workspace->localOperations().cancelAll();
            }
            onCanceled();
        }
    );
}

void Workspaces::shutdown()
{
    if (strand_->running_in_this_thread())
        return Log::error("Workspaces::shutdown called from within the strand, not waiting for queued work.");

    std::promise<void> stopped;
    within_strand_do_no_recurse(
        [this, &stopped]()
        {
            const auto done = Nui::ScopeExit(
                [&stopped]() noexcept
                {
                    stopped.set_value();
                }
            );
            for (auto const& workspace : all())
                close(workspace->id());
        }
    );
    stopped.get_future().wait();
}
