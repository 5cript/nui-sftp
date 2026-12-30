#include <frontend/documents/document_origin.hpp>

#include <fmt/format.h>
#include <gimo.hpp>
#include <gimo_ext/std-optional.hpp>

#include <algorithm>

namespace Documents
{
    namespace
    {
        /**
         * @brief Whether @p path has the same bytes on the server in both character sets. Each of them keeps ASCII.
         */
        bool
        namesTheSameFile(Paths::RemotePath const& path, SharedData::CharacterSet first, SharedData::CharacterSet second)
        {
            const auto isAscii = [](char character)
            {
                return static_cast<unsigned char>(character) < 0x80u;
            };
            return first == second || std::ranges::all_of(path.value(), isAscii);
        }

        bool sameLogin(RemoteServer const& first, RemoteServer const& second)
        {
            return first.protocol == second.protocol && first.host == second.host && first.port == second.port &&
                first.user == second.user;
        }
    }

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
            return remote->path.filename() >>= gimo::and_map(valueOf);
        return std::get<Paths::LocalPath>(origin).filename() >>= gimo::and_map(valueOf);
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
        const auto firstSet = firstRemote.server.fileNameCharacterSet;
        const auto secondSet = secondRemote.server.fileNameCharacterSet;
        if (!sameLogin(firstRemote.server, secondRemote.server) ||
            !namesTheSameFile(firstRemote.path, firstSet, secondSet) ||
            !namesTheSameFile(secondRemote.path, firstSet, secondSet))
            return false;
        return firstRemote.path == secondRemote.path || firstRemote.path == secondRemote.savedTo ||
            firstRemote.savedTo == secondRemote.path;
    }

    bool isBackupOf(SharedData::DocumentBackup const& backup, RemoteServer const& server)
    {
        const auto protocol = backup.server.protocol == SharedData::DocumentBackupProtocol::Ftp ? RemoteProtocol::Ftp
                                                                                                : RemoteProtocol::Sftp;
        const RemoteServer backedUp{
            .protocol = protocol,
            .host = backup.server.host,
            .port = backup.server.port,
            .user = backup.server.user,
            .fileNameCharacterSet = backup.server.fileNameCharacterSet.value_or(SharedData::CharacterSet::Utf8),
        };
        return sameLogin(backedUp, server) &&
            namesTheSameFile(backup.path, backedUp.fileNameCharacterSet, server.fileNameCharacterSet);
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
