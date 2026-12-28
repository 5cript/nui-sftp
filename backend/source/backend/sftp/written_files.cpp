#include <backend/sftp/path_claims.hpp>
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
    files_->leave(destination_, waiter_, std::nullopt);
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

std::optional<SharedData::ComparedState> WrittenFiles::Turn::arrivedState() const
{
    const std::scoped_lock lock{files_->mutex_};
    return waiter_->arrivedState;
}

void WrittenFiles::Turn::writes()
{
    const std::scoped_lock lock{files_->mutex_};
    waiter_->wrote = true;
    waiter_->othersWrote = false;
    waiter_->otherSourceWrote = false;
}

bool WrittenFiles::Turn::othersWrote() const
{
    const std::scoped_lock lock{files_->mutex_};
    return waiter_->othersWrote;
}

bool WrittenFiles::Turn::otherSourceWrote() const
{
    const std::scoped_lock lock{files_->mutex_};
    return waiter_->otherSourceWrote;
}

std::string WrittenFiles::Turn::currentSource() const
{
    const std::scoped_lock lock{files_->mutex_};
    const auto line = files_->lines_.find(destination_);
    if (line == files_->lines_.end() || line->second.lined.empty())
        return {};
    return line->second.lined.front()->source.path;
}

bool WrittenFiles::Turn::leaveUnnoticed()
{
    const std::scoped_lock lock{files_->mutex_};
    const auto found = files_->lines_.find(destination_);
    if (found == files_->lines_.end())
        return true;
    auto const& [queued, lined] = found->second;
    const bool isAlone = queued.size() + lined.size() == 1u &&
        (std::ranges::contains(lined, waiter_) || std::ranges::contains(queued, waiter_));
    if (!isAlone)
        return false;
    files_->lines_.erase(found);
    return true;
}

void WrittenFiles::Turn::arrived(std::optional<SharedData::ComparedState> state)
{
    files_->leave(destination_, waiter_, state);
}

std::shared_ptr<WrittenFiles::Turn> WrittenFiles::Turn::successor() const
{
    auto waiter = std::make_shared<Waiter>();
    {
        const std::scoped_lock lock{files_->mutex_};
        *waiter = *waiter_;
        waiter->wake = nullptr;
        waiter->leftPartialFile = waiter->leftPartialFile || waiter->wrote;
        waiter->wrote = false;
        auto& line = files_->lines_[destination_];
        if (std::ranges::contains(line.lined, waiter_))
            waiter->stoppedWaiting = line.lined.front() != waiter_;
        line.queued.push_back(waiter);
    }
    return std::make_shared<Turn>(files_, destination_, std::move(waiter));
}

bool WrittenFiles::Turn::continues(Turn const& earlier)
{
    if (earlier.files_ != files_ || !(earlier.destination_ == destination_))
        return false;
    const std::scoped_lock lock{files_->mutex_};
    waiter_->number = earlier.waiter_->number;
    waiter_->stoppedWaiting = earlier.waiter_->stoppedWaiting;
    waiter_->leftPartialFile = earlier.waiter_->leftPartialFile;
    waiter_->othersWrote = earlier.waiter_->othersWrote;
    waiter_->otherSourceWrote = earlier.waiter_->otherSourceWrote;
    waiter_->arrivedState = earlier.waiter_->arrivedState;
    return true;
}

std::string const& WrittenFiles::Turn::partialFile() const
{
    return waiter_->partialFile;
}

WrittenFiles::WrittenFiles()
    : claims_{std::make_shared<PathClaims>()}
{}

WrittenFiles::~WrittenFiles() = default;

PathClaims& WrittenFiles::claims() const
{
    return *claims_;
}

std::shared_ptr<WrittenFiles::Turn> WrittenFiles::queue(Writer writer)
{
    auto waiter = std::make_shared<Waiter>();
    waiter->partialFile = std::move(writer.partialFile);
    waiter->source = std::move(writer.source);
    {
        const std::scoped_lock lock{mutex_};
        waiter->number = ++queuedCount_;
        auto& queued = lines_[writer.destination].queued;
        waiter->otherSourceWrote = std::ranges::any_of(
            queued,
            [&waiter](auto const& other)
            {
                return other->leftPartialFile && !(other->source == waiter->source);
            }
        );
        queued.push_back(waiter);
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

void WrittenFiles::leave(
    Place const& destination,
    std::shared_ptr<Waiter> const& waiter,
    std::optional<SharedData::ComparedState> const& arrived
)
{
    std::deque<std::shared_ptr<Waiter>> remaining{};
    {
        const std::scoped_lock lock{mutex_};
        const auto found = lines_.find(destination);
        if (found == lines_.end())
            return;
        auto& line = found->second;
        const bool wasFirst = !line.lined.empty() && line.lined.front() == waiter;
        if (std::erase(line.queued, waiter) + std::erase(line.lined, waiter) == 0u)
            return;
        const auto tell = [&waiter, &arrived](Waiter& other, bool mayReplace)
        {
            // Another turn of the same transfer goes on with its partial file.
            if (waiter->wrote && other.number != waiter->number)
            {
                other.othersWrote = true;
                other.otherSourceWrote = !(other.source == waiter->source);
                other.leftPartialFile = false;
            }
            if (arrived && mayReplace)
                other.arrivedState = arrived;
        };
        for (auto const& waiting : line.lined)
            tell(*waiting, true);
        // One queued earlier would put back what the user replaced since, unless it waited for that already.
        for (auto const& queued : line.queued)
            tell(*queued, queued->number > waiter->number || queued->stoppedWaiting);
        if (wasFirst)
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
