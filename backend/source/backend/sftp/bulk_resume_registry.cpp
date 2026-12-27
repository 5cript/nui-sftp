#include <backend/sftp/bulk_resume_registry.hpp>

#include <utility>

void BulkResumeRegistry::store(Ids::OperationId const& operationId, BulkResumeEntry entry)
{
    const std::scoped_lock lock{mutex_};
    entries_.insert_or_assign(operationId, std::move(entry));
}

std::optional<BulkResumeEntry> BulkResumeRegistry::take(Ids::OperationId const& operationId)
{
    const std::scoped_lock lock{mutex_};
    auto found = entries_.extract(operationId);
    if (found.empty())
        return std::nullopt;
    return std::move(found.mapped());
}

void BulkResumeRegistry::discard(Ids::OperationId const& operationId)
{
    const std::scoped_lock lock{mutex_};
    entries_.erase(operationId);
}

std::size_t BulkResumeRegistry::size() const
{
    const std::scoped_lock lock{mutex_};
    return entries_.size();
}
