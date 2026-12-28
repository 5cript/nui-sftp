#include <backend/sftp/path_claims.hpp>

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
    const auto meet = [relation](std::optional<bool> const& first, std::optional<bool> const& second)
    {
        if (!first || !second)
            return false;
        return relation == Relation::Same || (relation == Relation::EarlierAbove ? *first : *second);
    };
    const auto meetsAny = [&meet](std::optional<bool> const& removed, Usage const& other, bool removesFirst)
    {
        for (auto const* const use : {&other.read, &other.write, &other.remove})
        {
            if (removesFirst ? meet(removed, *use) : meet(*use, removed))
                return true;
        }
        return false;
    };
    return meetsAny(earlier.remove, later, true) || meetsAny(later.remove, earlier, false) ||
        (later.read.value_or(false) && meet(earlier.write, later.read));
}

std::optional<std::string> PathClaims::pathInTheWay(Usages const& earlier, Usages const& later)
{
    // From the side with fewer paths, one of them may have every file of a sync.
    const bool walksEarlier = earlier.size() <= later.size();
    auto const& walked = walksEarlier ? earlier : later;
    auto const& other = walksEarlier ? later : earlier;
    const auto check = [walksEarlier](auto const& own, auto const& found, bool ownIsAbove) -> std::optional<std::string>
    {
        auto const& earlierUse = walksEarlier ? own : found;
        auto const& laterUse = walksEarlier ? found : own;
        const bool isSame = own.first == found.first;
        const auto above = ownIsAbove == walksEarlier ? Relation::EarlierAbove : Relation::LaterAbove;
        if (!isInTheWay(earlierUse.second, laterUse.second, isSame ? Relation::Same : above))
            return std::nullopt;
        return earlierUse.first.second;
    };

    for (auto const& own : walked)
    {
        auto const& [server, path] = own.first;
        for (auto above = std::optional{path}; above; above = parentOf(*above))
        {
            const auto found = other.find({server, *above});
            if (found == other.end())
                continue;
            if (auto inTheWay = check(own, *found, false))
                return inTheWay;
        }
        if (!own.second.withContent())
            continue;
        const auto prefix = path.ends_with('/') ? path : path + '/';
        for (
            auto below = other.upper_bound({server, prefix});
            below != other.end() && below->first.first == server && below->first.second.starts_with(prefix);
            ++below
        )
        {
            if (auto inTheWay = check(own, *below, true))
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
            if (!mayMeet(*earlier, *holder))
                continue;
            if (auto path = pathInTheWay(earlier->usages, holder->usages))
                holder->heldUpBy.emplace(earlierNumber, *std::move(path));
        }
        holders_.emplace(number, holder);
    }
    return std::make_shared<Claim>(shared_from_this(), number, std::move(holder));
}

void PathClaims::leave(std::uint64_t number)
{
    std::vector<std::function<void()>> wakes{};
    {
        const std::scoped_lock lock{mutex_};
        holders_.erase(number);
        for (auto later = holders_.upper_bound(number); later != holders_.end(); ++later)
        {
            auto const& holder = later->second;
            if (holder->heldUpBy.erase(number) != 0u && holder->heldUpBy.empty() && holder->wake)
                wakes.push_back(holder->wake);
        }
    }
    for (auto const& wake : wakes)
        wake();
}

PathClaims::Claim::Claim(std::shared_ptr<PathClaims> claims, std::uint64_t number, std::shared_ptr<Holder> holder)
    : claims_{std::move(claims)}
    , number_{number}
    , holder_{std::move(holder)}
{}

PathClaims::Claim::~Claim()
{
    claims_->leave(number_);
}

bool PathClaims::Claim::waits() const
{
    const std::scoped_lock lock{claims_->mutex_};
    return !holder_->heldUpBy.empty();
}

std::string PathClaims::Claim::awaitedPath() const
{
    const std::scoped_lock lock{claims_->mutex_};
    return holder_->heldUpBy.empty() ? std::string{} : holder_->heldUpBy.begin()->second;
}
