#include <backend/connection_cuts.hpp>

void ConnectionCuts::add(RemoteIo::IConnection& connection)
{
    const std::scoped_lock lock{mutex_};
    connections_.push_back(&connection);
}

void ConnectionCuts::forget(RemoteIo::IConnection const& connection)
{
    const std::scoped_lock lock{mutex_};
    std::erase(connections_, &connection);
}

void ConnectionCuts::cutAll()
{
    // Held while cutting: a connection forgotten meanwhile goes only after its cut.
    const std::scoped_lock lock{mutex_};
    for (auto* const connection : connections_)
        connection->cutOff();
}
