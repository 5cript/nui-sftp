#include <frontend/documents/document_origin.hpp>

#include <fmt/format.h>

#include <algorithm>

namespace Documents
{
    bool isRemote(Origin const& origin)
    {
        return std::holds_alternative<RemoteOrigin>(origin);
    }

    std::optional<std::string> baseNameOf(Origin const& origin)
    {
        const auto valueOf = [](auto const& name)
        {
            return name.value();
        };
        if (auto const* remote = std::get_if<RemoteOrigin>(&origin))
            return remote->path.filename().transform(valueOf);
        return std::get<Paths::LocalPath>(origin).filename().transform(valueOf);
    }

    std::string fileNameOf(Origin const& origin)
    {
        return baseNameOf(origin).value_or(pathTextOf(origin));
    }

    std::string pathTextOf(Origin const& origin)
    {
        if (auto const* remote = std::get_if<RemoteOrigin>(&origin))
            return remote->path.value();
        return std::get<Paths::LocalPath>(origin).toUtf8();
    }

    std::string originText(Origin const& origin)
    {
        auto const* remote = std::get_if<RemoteOrigin>(&origin);
        if (remote == nullptr)
            return pathTextOf(origin);
        auto const& server = remote->server;
        if (server.user.empty())
            return fmt::format("{}:{}", server.host, remote->path.value());
        return fmt::format("{}@{}:{}", server.user, server.host, remote->path.value());
    }

    bool sameFile(Origin const& first, Origin const& second)
    {
        if (first.index() != second.index())
            return false;
        if (auto const* local = std::get_if<Paths::LocalPath>(&first))
            return *local == std::get<Paths::LocalPath>(second);
        auto const& firstRemote = std::get<RemoteOrigin>(first);
        auto const& secondRemote = std::get<RemoteOrigin>(second);
        if (firstRemote.server != secondRemote.server)
            return false;
        return firstRemote.path == secondRemote.path || firstRemote.path == secondRemote.savedTo ||
            firstRemote.savedTo == secondRemote.path;
    }

    std::string saveDialogPathOf(Paths::LocalPath const& path, bool macOs)
    {
        if (macOs)
            return path.parent().value_or(path).toUtf8();
        auto text = path.toUtf8();
        if (path.platform() == Paths::LocalPlatform::Windows)
            std::ranges::replace(text, '/', '\\');
        return text;
    }
}
