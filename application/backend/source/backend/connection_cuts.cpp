#include <backend/connection_cuts.hpp>

void ConnectionCuts::add(Ids::SessionId const& session, Target& target)
{
    const std::scoped_lock lock{mutex_};
    entries_.push_back({.session = session, .target = &target});
}

void ConnectionCuts::forget(Target const& target)
{
    const std::scoped_lock lock{mutex_};
    std::erase_if(
        entries_,
        [&target](Entry const& entry)
        {
            return entry.target == &target;
        }
    );
}

void ConnectionCuts::cut(Ids::SessionId const& session)
{
    // Held while cutting: a target forgotten meanwhile goes only after its cut.
    const std::scoped_lock lock{mutex_};
    for (auto const& entry : entries_)
    {
        if (entry.session == session)
            entry.target->cutOff();
    }
}

void ConnectionCuts::cutAll()
{
    const std::scoped_lock lock{mutex_};
    for (auto const& entry : entries_)
        entry.target->cutOff();
}
