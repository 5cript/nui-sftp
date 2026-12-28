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

bool WrittenFiles::Turn::hasCome() const
{
    return waiter_->first.load();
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
    return line == files_->lines_.end() ? std::string{} : line->second.front()->source;
}

void WrittenFiles::Turn::arrived()
{
    files_->leave(destination_, waiter_, true);
}

std::shared_ptr<WrittenFiles::Turn> WrittenFiles::lineUp(Writer writer, std::function<void()> wake)
{
    auto waiter = std::make_shared<Waiter>();
    waiter->partialFile = std::move(writer.partialFile);
    waiter->source = std::move(writer.source);
    waiter->wake = std::move(wake);
    {
        const std::scoped_lock lock{mutex_};
        auto& line = lines_[writer.destination];
        waiter->first = line.empty();
        line.push_back(waiter);
    }
    return std::make_shared<Turn>(shared_from_this(), std::move(writer.destination), std::move(waiter));
}

std::vector<std::string> WrittenFiles::partialFiles(std::string const& server) const
{
    std::vector<std::string> files{};
    const std::scoped_lock lock{mutex_};
    for (auto const& [destination, line] : lines_)
    {
        if (destination.server == server)
            files.push_back(line.front()->partialFile);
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
        if (std::erase(line, waiter) == 0u)
            return;
        // Only the first can say that others move up.
        const bool wasFirst = waiter->first.exchange(false);
        if (line.empty())
        {
            lines_.erase(found);
            return;
        }
        if (!wasFirst)
            return;
        for (auto const& waiting : line)
            waiting->othersArrived = waiting->othersArrived || arrived;
        line.front()->first = true;
        remaining = line;
    }
    // All of them: the others wait for another one now.
    for (auto const& waiting : remaining)
    {
        if (waiting->wake)
            waiting->wake();
    }
}
