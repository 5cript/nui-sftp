#include <backend/sftp/unfinished_operations.hpp>
#include <log/log.hpp>
#include <paths/native.hpp>
#include <utility/error_message.hpp>

#include <system_error>
#include <utility>

namespace
{
    /**
     * @brief Whether @p operation can go on and transfers files.
     */
    bool isTransfer(UnfinishedOperation const& operation)
    {
        if (!operation.continuation)
            return false;
        if (auto const* const bulk = std::get_if<BulkResumeEntry>(&*operation.continuation))
            return !std::holds_alternative<SharedData::BulkDeleteRequest>(bulk->request);
        return std::holds_alternative<KeptSingleTransfer>(*operation.continuation);
    }
}

void removeLocalPartialFiles(std::vector<std::filesystem::path> const& paths)
{
    for (auto const& path : paths)
    {
        std::error_code removeError{};
        if (std::filesystem::remove(path, removeError))
            Log::info("Removed the partial download '{}'.", Paths::nativeToUtf8(path));
        else if (removeError)
            Log::warn("Cannot remove '{}': {}", Paths::nativeToUtf8(path), Utility::errorMessage(removeError));
    }
}

void removeRemotePartialFiles(
    std::shared_ptr<RemoteIo::IRemoteFileSystem> const& fileSystem,
    std::vector<Paths::RemotePath> paths
)
{
    if (paths.empty())
        return;
    fileSystem->perform(
        [weak = std::weak_ptr<RemoteIo::IRemoteFileSystem>{fileSystem}, paths = std::move(paths)]()
        {
            const auto locked = weak.lock();
            if (!locked)
                return;
            // Transfers that never started have none.
            for (auto const& path : paths)
            {
                if (locked->inStrand(RemoteIo::RemoveFile{.path = path}).has_value())
                    Log::info("Removed the partial upload '{}'.", path.value());
            }
        }
    );
}

void UnfinishedOperations::store(Ids::OperationId const& operationId, UnfinishedOperation operation, State state)
{
    const std::lock_guard lock{mutex_};
    operations_.insert_or_assign(operationId, Entry{.operation = std::move(operation), .state = state});
}

UnfinishedOperations::State UnfinishedOperations::state(Ids::OperationId const& operationId) const
{
    const std::lock_guard lock{mutex_};
    const auto found = operations_.find(operationId);
    return found == operations_.end() ? State::None : found->second.state;
}

std::optional<UnfinishedOperation> UnfinishedOperations::find(Ids::OperationId const& operationId) const
{
    const std::lock_guard lock{mutex_};
    const auto found = operations_.find(operationId);
    if (found == operations_.end())
        return std::nullopt;
    return found->second.operation;
}

std::optional<UnfinishedOperation> UnfinishedOperations::beginResume(Ids::OperationId const& operationId)
{
    const std::lock_guard lock{mutex_};
    const auto found = operations_.find(operationId);
    if (found == operations_.end())
        return std::nullopt;
    auto& entry = found->second;
    if (entry.state == State::Resuming || !entry.operation.continuation)
        return std::nullopt;
    entry.before = std::exchange(entry.state, State::Resuming);
    return entry.operation;
}

std::optional<UnfinishedOperations::PartialFilesOnCancel>
UnfinishedOperations::resumed(Ids::OperationId const& operationId)
{
    const std::lock_guard lock{mutex_};
    const auto queued = operations_.extract(operationId);
    if (queued.empty())
        return std::nullopt;
    return queued.mapped().canceled;
}

UnfinishedOperations::State UnfinishedOperations::refused(Ids::OperationId const& operationId)
{
    std::vector<std::filesystem::path> localFiles{};
    auto state = State::None;
    {
        const std::lock_guard lock{mutex_};
        const auto found = operations_.find(operationId);
        if (found == operations_.end())
            return State::None;
        auto& entry = found->second;
        entry.state = entry.before;
        if (const auto canceled = std::exchange(entry.canceled, std::nullopt); canceled)
            localFiles = cancelEntry(entry, *canceled);
        state = entry.state;
        if (state == State::None)
            operations_.erase(found);
    }
    removeLocalPartialFiles(localFiles);
    return state;
}

UnfinishedOperations::State
UnfinishedOperations::cancel(Ids::OperationId const& operationId, PartialFilesOnCancel partialFiles)
{
    std::vector<std::filesystem::path> localFiles{};
    auto state = State::None;
    {
        const std::lock_guard lock{mutex_};
        const auto found = operations_.find(operationId);
        if (found == operations_.end())
            return State::None;
        auto& entry = found->second;
        if (entry.state == State::Resuming)
        {
            entry.canceled = partialFiles;
            return State::Resuming;
        }
        localFiles = cancelEntry(entry, partialFiles);
        state = entry.state;
        if (state == State::None)
            operations_.erase(found);
    }
    removeLocalPartialFiles(localFiles);
    return state;
}

std::vector<std::filesystem::path>
UnfinishedOperations::cancelEntry(Entry& entry, PartialFilesOnCancel partialFiles)
{
    if (partialFiles == PartialFilesOnCancel::Kept && isTransfer(entry.operation))
    {
        entry.state = State::Kept;
        return {};
    }
    entry.state = entry.operation.partialFiles.remote.empty() ? State::None : State::ToDelete;
    return std::exchange(entry.operation.partialFiles.local, {});
}

bool UnfinishedOperations::forget(Ids::OperationId const& operationId)
{
    const std::lock_guard lock{mutex_};
    const auto found = operations_.find(operationId);
    if (found == operations_.end())
        return false;
    // The session that queues it leaves its partial files alone as well.
    if (found->second.state == State::Resuming)
        found->second.canceled = PartialFilesOnCancel::Kept;
    else
        operations_.erase(found);
    return true;
}

std::vector<UnfinishedOperations::RemotePartialFiles> UnfinishedOperations::toDelete() const
{
    std::vector<RemotePartialFiles> files{};
    const std::lock_guard lock{mutex_};
    for (auto const& [operationId, entry] : operations_)
    {
        if (entry.state == State::ToDelete)
            files.push_back({.operationId = operationId, .paths = entry.operation.partialFiles.remote});
    }
    return files;
}

void UnfinishedOperations::deleted(Ids::OperationId const& operationId)
{
    const std::lock_guard lock{mutex_};
    const auto found = operations_.find(operationId);
    if (found != operations_.end() && found->second.state == State::ToDelete)
        operations_.erase(found);
}

std::size_t UnfinishedOperations::size() const
{
    const std::lock_guard lock{mutex_};
    return operations_.size();
}
