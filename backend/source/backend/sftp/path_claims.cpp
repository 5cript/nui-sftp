#include <backend/sftp/path_claims.hpp>

#include <algorithm>
#include <set>
#include <string_view>

namespace
{
    /**
     * @brief The directory that @p path lies in, nothing for a root. The one of a drive keeps its slash.
     */
    std::optional<std::string> parentOf(std::string_view path)
    {
        const auto slash = path.rfind('/');
        if (slash == std::string_view::npos || slash + 1u == path.size())
            return std::nullopt;
        const bool isRoot = slash == 0u || path[slash - 1u] == ':';
        return std::string{path.substr(0u, isRoot ? slash + 1u : slash)};
    }

    void add(std::optional<bool>& usage, bool withContent)
    {
        usage = usage.value_or(false) || withContent;
    }

    /**
     * @brief Whether two uses of paths meet, one path is the other or lies above it. Each says whether it means its
     *        content too.
     */
    bool meet(std::optional<bool> const& above, std::optional<bool> const& below, bool isSame)
    {
        return above && below && (isSame || *above);
    }

    void callAll(std::vector<std::function<void()>> const& wakes)
    {
        for (auto const& wake : wakes)
            wake();
    }
}

bool PathClaims::Usage::withContent() const
{
    return read.value_or(false) || write.value_or(false) || remove.value_or(false);
}

bool PathClaims::mayMeet(Holder const& earlier, Holder const& later)
{
    return earlier.removes || later.removes || (earlier.writes && later.readsContent);
}

bool PathClaims::isInTheWay(Usage const& earlier, Usage const& later, Relation relation)
{
    const auto usesMeet = [relation](std::optional<bool> const& first, std::optional<bool> const& second)
    {
        const bool isSame = relation == Relation::Same;
        return relation == Relation::LaterAbove ? meet(second, first, isSame) : meet(first, second, isSame);
    };
    const auto meetsAny = [&usesMeet](std::optional<bool> const& removed, Usage const& other, bool removesFirst)
    {
        for (auto const* const use : {&other.read, &other.write, &other.remove})
        {
            if (removesFirst ? usesMeet(removed, *use) : usesMeet(*use, removed))
                return true;
        }
        return false;
    };
    return meetsAny(earlier.remove, later, true) || meetsAny(later.remove, earlier, false) ||
        (later.read.value_or(false) && usesMeet(earlier.write, later.read));
}

template <PathClaims::Taking TakingV, bool WasMovedV>
bool PathClaims::takesUndone(Usage const& earlier, Usage const& later, Relation relation)
{
    if (later.move.has_value() != (TakingV == Taking::Moves))
        return false;
    const auto isTaken = [&later, relation](std::optional<bool> const& use)
    {
        const bool isSame = relation == Relation::Same;
        return relation == Relation::LaterAbove ? meet(later.remove, use, isSame) : meet(use, later.remove, isSame);
    };
    if constexpr (WasMovedV)
        return isTaken(earlier.write) || (!earlier.move && isTaken(earlier.remove));
    else
        return isTaken(earlier.read) || isTaken(earlier.move);
}

auto PathClaims::findInTheWay(Usages const& earlier, Usages const& later, Meets meets, Blocker const* last)
    -> std::optional<Blocker>
{
    // From the side with fewer paths, one of them may have every file of a sync.
    const bool walksEarlier = last ? last->searchedEarlier : earlier.size() <= later.size();
    auto const& walked = walksEarlier ? earlier : later;
    auto const& other = walksEarlier ? later : earlier;
    const auto check = [walksEarlier,
                           meets](auto const& own, auto const& found, bool ownIsAbove) -> std::optional<Blocker>
    {
        auto const& earlierUse = walksEarlier ? own : found;
        auto const& laterUse = walksEarlier ? found : own;
        const bool isSame = own.first == found.first;
        const auto above = ownIsAbove == walksEarlier ? Relation::EarlierAbove : Relation::LaterAbove;
        if (!meets(earlierUse.second, laterUse.second, isSame ? Relation::Same : above))
            return std::nullopt;
        return Blocker{.place = earlierUse.first, .searchedTo = own.first, .searchedEarlier = walksEarlier};
    };

    for (auto own = last ? walked.lower_bound(last->searchedTo) : walked.begin(); own != walked.end(); ++own)
    {
        auto const& [server, path] = own->first;
        for (auto above = std::optional{path}; above; above = parentOf(*above))
        {
            const auto found = other.find({server, *above});
            if (found == other.end())
                continue;
            if (auto inTheWay = check(*own, *found, false))
                return inTheWay;
        }
        if (!own->second.withContent())
            continue;
        const auto prefix = path.ends_with('/') ? path : path + '/';
        for (
            auto below = other.upper_bound({server, prefix});
            below != other.end() && below->first.first == server && below->first.second.starts_with(prefix);
            ++below
        )
        {
            if (auto inTheWay = check(*own, *below, true))
                return inTheWay;
        }
    }
    return std::nullopt;
}

std::shared_ptr<PathClaims::Claim> PathClaims::claim(Uses const& uses, std::function<void()> wake)
{
    if (uses.empty())
        return nullptr;
    auto holder = std::make_shared<Holder>();
    holder->wake = std::move(wake);
    for (auto const& use : uses)
    {
        auto& usage = holder->usages[{use.server, use.path}];
        ++usage.count;
        switch (use.purpose)
        {
            case Purpose::Read:
                add(usage.read, use.withContent);
                holder->readsContent = holder->readsContent || use.withContent;
                break;
            case Purpose::Write:
                add(usage.write, use.withContent);
                holder->writes = true;
                break;
            case Purpose::Move:
                add(usage.move, use.withContent);
                [[fallthrough]];
            case Purpose::Remove:
                add(usage.remove, use.withContent);
                holder->removes = true;
                break;
        }
    }

    std::uint64_t number = 0u;
    {
        const std::scoped_lock lock{mutex_};
        number = ++claimCount_;
        for (auto const& [earlierNumber, earlier] : holders_)
        {
            if (!mayMeet(*earlier, *holder) || earlier->isStuck)
                continue;
            if (auto blocker = findInTheWay(earlier->usages, holder->usages, &isInTheWay))
                holder->heldUpBy.emplace(earlierNumber, *std::move(blocker));
        }
        holders_.emplace(number, holder);
    }
    return std::make_shared<Claim>(shared_from_this(), number, std::move(holder));
}

void PathClaims::leave(std::uint64_t number, bool isComplete, Wakes& wakes)
{
    const auto own = holders_.extract(number);
    if (own.empty())
        return;
    if (own.mapped()->isInterrupted)
        --interruptedCount_;
    if (!isComplete)
        holdUpDeletes(number, *own.mapped(), wakes);
    holdNobodyUp(number, wakes);
}

void PathClaims::holdUpDeletes(std::uint64_t number, Holder const& failed, Wakes& wakes)
{
    using enum Taking;
    // With those that move it, each after the one it waits for.
    std::vector<std::pair<std::uint64_t, Holder const*>> havingIt{{number, &failed}};
    std::set<std::uint64_t> stuck{};
    for (std::size_t index = 0u; index < havingIt.size(); ++index)
    {
        const auto [earlierNumber, earlier] = havingIt[index];
        const bool wasMoved = index != 0u;
        for (auto const& [otherNumber, other] : holders_)
        {
            if (!other->heldUpBy.contains(earlierNumber) || stuck.contains(otherNumber))
                continue;
            auto deleted = findInTheWay(
                earlier->usages, other->usages, wasMoved ? &takesUndone<Deletes, true> : &takesUndone<Deletes, false>
            );
            if (deleted)
            {
                deleted->hasFailed = true;
                other->heldUpBy.insert_or_assign(number, *std::move(deleted));
                other->isStuck = true;
                stuck.insert(otherNumber);
                if (other->wake)
                    wakes.push_back(other->wake);
                continue;
            }
            const bool moves = findInTheWay(
                earlier->usages, other->usages, wasMoved ? &takesUndone<Moves, true> : &takesUndone<Moves, false>
            )
                                   .has_value();
            if (moves && !std::ranges::contains(havingIt, otherNumber, &decltype(havingIt)::value_type::first))
                havingIt.emplace_back(otherNumber, other.get());
        }
    }
    for (auto const stuckNumber : stuck)
        holdNobodyUp(stuckNumber, wakes);
}

void PathClaims::holdNobodyUp(std::uint64_t number, Wakes& wakes)
{
    for (auto const& [otherNumber, other] : holders_)
    {
        const auto blocker = other->heldUpBy.find(number);
        if (blocker == other->heldUpBy.end() || blocker->second.hasFailed)
            continue;
        const bool wasFirst = blocker == other->heldUpBy.begin();
        other->heldUpBy.erase(blocker);
        if (wasFirst && other->wake)
            wakes.push_back(other->wake);
    }
}

bool PathClaims::waitsFor(std::uint64_t number, std::uint64_t other) const
{
    std::vector<std::uint64_t> left{number};
    std::set<std::uint64_t> seen{number};
    while (!left.empty())
    {
        const auto holder = holders_.find(left.back());
        left.pop_back();
        if (holder == holders_.end())
            continue;
        for (auto const& [blocker, found] : holder->second->heldUpBy)
        {
            if (blocker == other)
                return true;
            if (seen.insert(blocker).second)
                left.push_back(blocker);
        }
    }
    return false;
}

PathClaims::Claim::Claim(std::shared_ptr<PathClaims> claims, std::uint64_t number, std::shared_ptr<Holder> holder)
    : claims_{std::move(claims)}
    , number_{number}
    , holder_{std::move(holder)}
{}

PathClaims::Claim::~Claim()
{
    Wakes wakes{};
    {
        const std::scoped_lock lock{claims_->mutex_};
        claims_->leave(number_, false, wakes);
    }
    callAll(wakes);
}

bool PathClaims::Claim::waits() const
{
    const std::scoped_lock lock{claims_->mutex_};
    return !holder_->heldUpBy.empty();
}

PathClaims::Awaited PathClaims::Claim::awaited() const
{
    using enum SharedData::AwaitedState;
    const std::scoped_lock lock{claims_->mutex_};
    if (holder_->heldUpBy.empty())
        return {};
    // The usual case, many may wait for many.
    if (!holder_->isStuck && claims_->interruptedCount_ == 0u)
        return {.path = holder_->heldUpBy.begin()->second.place.second, .state = Running};
    Awaited awaited{};
    for (auto const& [number, blocker] : holder_->heldUpBy)
    {
        if (blocker.hasFailed)
            return {.path = blocker.place.second, .state = Failed};
        const auto other = claims_->holders_.find(number);
        const bool isInterrupted = other != claims_->holders_.end() && other->second->isInterrupted;
        if (awaited.path.empty() || (isInterrupted && awaited.state == Running))
            awaited = {.path = blocker.place.second, .state = isInterrupted ? Interrupted : Running};
    }
    return awaited;
}

void PathClaims::Claim::wakeWith(std::function<void()> wake)
{
    const std::scoped_lock lock{claims_->mutex_};
    holder_->wake = std::move(wake);
}

void PathClaims::Claim::interrupted(bool isInterrupted)
{
    Wakes wakes{};
    {
        const std::scoped_lock lock{claims_->mutex_};
        if (!claims_->holders_.contains(number_) ||
            std::exchange(holder_->isInterrupted, isInterrupted) == isInterrupted)
            return;
        claims_->interruptedCount_ = isInterrupted ? claims_->interruptedCount_ + 1u : claims_->interruptedCount_ - 1u;
        for (auto const& [number, other] : claims_->holders_)
        {
            if (other->heldUpBy.contains(number_) && other->wake)
                wakes.push_back(other->wake);
        }
    }
    callAll(wakes);
}

void PathClaims::Claim::complete()
{
    Wakes wakes{};
    {
        const std::scoped_lock lock{claims_->mutex_};
        claims_->leave(number_, true, wakes);
    }
    callAll(wakes);
}

void PathClaims::Claim::drop(std::vector<Place> const& places)
{
    Wakes wakes{};
    {
        const std::scoped_lock lock{claims_->mutex_};
        for (auto const& place : places)
        {
            const auto usage = holder_->usages.find(place);
            // One entry that is done says nothing about the rest of a directory.
            if (usage == holder_->usages.end() || usage->second.withContent())
                continue;
            if (--usage->second.count == 0u)
                holder_->usages.erase(usage);
        }
        for (auto const& [number, other] : claims_->holders_)
        {
            const auto blocker = other->heldUpBy.find(number_);
            if (blocker == other->heldUpBy.end() || std::ranges::find(places, blocker->second.place) == places.end())
                continue;
            if (auto next = findInTheWay(holder_->usages, other->usages, &isInTheWay, &blocker->second))
                blocker->second = *std::move(next);
            else
                other->heldUpBy.erase(blocker);
            if (other->heldUpBy.empty() && other->wake)
                wakes.push_back(other->wake);
        }
    }
    callAll(wakes);
}

void PathClaims::Claim::goAheadOf(Claim& other)
{
    Wakes wakes{};
    {
        const std::scoped_lock lock{claims_->mutex_};
        auto waited = holder_->heldUpBy.extract(other.number_);
        auto blocker = mayMeet(*holder_, *other.holder_) && !holder_->isStuck
            ? findInTheWay(holder_->usages, other.holder_->usages, &isInTheWay)
            : std::nullopt;
        if (blocker && claims_->waitsFor(number_, other.number_))
        {
            if (!waited.empty())
                holder_->heldUpBy.insert(std::move(waited));
            return;
        }
        if (blocker)
            other.holder_->heldUpBy.insert_or_assign(number_, *std::move(blocker));
        if (!waited.empty() && holder_->wake)
            wakes.push_back(holder_->wake);
    }
    callAll(wakes);
}
