#include <backend/workspace.hpp>
#include <shared_data/error_or_success.hpp>
#include <shared_data/file_operations/local_copy_request.hpp>
#include <shared_data/file_operations/partial_files_on_cancel.hpp>
#include <shared_data/file_operations/unfinished_operations.hpp>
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

namespace
{
    void answer(RpcHelper::RpcOnce const& reply, std::expected<void, std::string> const& result)
    {
        if (!result)
            return reply.error(result.error());
        reply(SharedData::success());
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

std::shared_ptr<UnfinishedOperations> const& Workspace::unfinishedOperations() const
{
    return unfinishedOperations_;
}

Workspaces::Workspaces(
    boost::asio::any_io_executor executor,
    Nui::Window& wnd,
    Nui::RpcHub& hub,
    std::shared_ptr<std::atomic_bool const> localDeletionPrevented,
    std::shared_ptr<WrittenFiles> writtenFiles
)
    : RpcHelper::StrandRpc{executor, wnd, hub}
    , localDeletionPrevented_{std::move(localDeletionPrevented)}
    , writtenFiles_{std::move(writtenFiles)}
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

    onWorkspace<OperationIds, SharedData::PartialFilesOnCancel>(
        "Workspace::cancelUnfinished",
        [](RpcHelper::RpcOnce&& reply,
            Workspace& workspace,
            OperationIds const& operationIds,
            SharedData::PartialFilesOnCancel partialFiles)
        {
            SharedData::UnfinishedOperationStates states{};
            std::ranges::transform(
                operationIds,
                std::back_inserter(states.operations),
                [&workspace, partialFiles](Ids::OperationId const& operationId)
                {
                    return SharedData::UnfinishedOperationState{
                        .operationId = operationId,
                        .state = workspace.unfinishedOperations()->cancel(operationId, partialFiles),
                    };
                }
            );
            reply(SharedData::ErrorOrSuccess{std::move(states)});
        }
    );
    onWorkspace<OperationIds>(
        "Workspace::forgetUnfinished",
        [](RpcHelper::RpcOnce&& reply, Workspace& workspace, OperationIds const& operationIds)
        {
            for (auto const& operationId : operationIds)
                std::ignore = workspace.unfinishedOperations()->forget(operationId);
            reply(SharedData::success());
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
        "LocalOperationQueue::goOnAfterFailure",
        [](RpcHelper::RpcOnce&& reply, Workspace& workspace, Ids::OperationId const& operationId)
        {
            workspace.localOperations().goOnAfterFailure(operationId);
            reply(SharedData::success());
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
        auto localOperations =
            std::make_shared<LocalOperationQueue>(executor_, strand_, *wnd_, *hub_, localDeletionPrevented_);
        localOperations->writtenFiles(writtenFiles_);
        workspace = std::make_shared<Workspace>(id, std::move(localOperations));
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
