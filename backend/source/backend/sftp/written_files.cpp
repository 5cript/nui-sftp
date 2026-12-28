#include <backend/sftp/written_files.hpp>

#include <algorithm>
#include <functional>
#include <utility>

std::size_t WrittenFiles::PlaceHash::operator()(Place const& place) const noexcept
{
    const auto server = std::hash<std::string>{}(place.server);
    return std::hash<std::string>{}(place.path) ^ (server << 1u);
}

WrittenFiles::Turn::Turn(std::shared_ptr<WrittenFiles> files, Place destination, std::shared_ptr<Waiter> waiter)
    : files_{std::move(files)}
    , destination_{std::move(destination)}
    , waiter_{std::move(waiter)}
{}

WrittenFiles::Turn::~Turn()
{
    files_->leave(destination_, waiter_, false);
}

bool WrittenFiles::Turn::lineUp(std::function<void()> wake)
{
    const std::scoped_lock lock{files_->mutex_};
    const auto found = files_->lines_.find(destination_);
    if (found == files_->lines_.end() || std::erase(found->second.queued, waiter_) == 0u)
        return false;
    waiter_->wake = std::move(wake);
    found->second.lined.push_back(waiter_);
    return true;
}

bool WrittenFiles::Turn::waits() const
{
    const std::scoped_lock lock{files_->mutex_};
    const auto found = files_->lines_.find(destination_);
    return found != files_->lines_.end() && std::ranges::contains(found->second.lined, waiter_) &&
        found->second.lined.front() != waiter_;
}

bool WrittenFiles::Turn::hasCome() const
{
    const std::scoped_lock lock{files_->mutex_};
    const auto found = files_->lines_.find(destination_);
    return found != files_->lines_.end() && !found->second.lined.empty() && found->second.lined.front() == waiter_;
}

bool WrittenFiles::Turn::othersArrived() const
{
    const std::scoped_lock lock{files_->mutex_};
    return waiter_->othersArrived;
}

std::string WrittenFiles::Turn::currentSource() const
{
    const std::scoped_lock lock{files_->mutex_};
    const auto line = files_->lines_.find(destination_);
    if (line == files_->lines_.end() || line->second.lined.empty())
        return {};
    return line->second.lined.front()->source;
}

void WrittenFiles::Turn::arrived()
{
    files_->leave(destination_, waiter_, true);
}

std::shared_ptr<WrittenFiles::Turn> WrittenFiles::queue(Writer writer)
{
    auto waiter = std::make_shared<Waiter>();
    waiter->partialFile = std::move(writer.partialFile);
    waiter->source = std::move(writer.source);
    {
        const std::scoped_lock lock{mutex_};
        waiter->number = ++queuedCount_;
        lines_[writer.destination].queued.push_back(waiter);
    }
    return std::make_shared<Turn>(shared_from_this(), std::move(writer.destination), std::move(waiter));
}

std::vector<std::string> WrittenFiles::partialFiles(std::string const& server) const
{
    std::vector<std::string> files{};
    const std::scoped_lock lock{mutex_};
    for (auto const& [destination, line] : lines_)
    {
        if (destination.server == server && !line.lined.empty())
            files.push_back(line.lined.front()->partialFile);
    }
    return files;
}

void WrittenFiles::leave(Place const& destination, std::shared_ptr<Waiter> const& waiter, bool arrived)
{
    std::deque<std::shared_ptr<Waiter>> remaining{};
    {
        const std::scoped_lock lock{mutex_};
        const auto found = lines_.find(destination);
        if (found == lines_.end())
            return;
        auto& line = found->second;
        const bool wrote = !line.lined.empty() && line.lined.front() == waiter;
        std::erase(line.queued, waiter);
        std::erase(line.lined, waiter);
        if (wrote && arrived)
        {
            for (auto const& waiting : line.lined)
                waiting->othersArrived = true;
            // One queued earlier would put back what the user replaced since.
            for (auto const& queued : line.queued)
                queued->othersArrived = queued->othersArrived || queued->number > waiter->number;
        }
        if (wrote)
            remaining = line.lined;
        if (line.queued.empty() && line.lined.empty())
            lines_.erase(found);
    }
    // All of them: the others wait for another one now.
    for (auto const& waiting : remaining)
    {
        if (waiting->wake)
            waiting->wake();
    }
}
