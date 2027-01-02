#pragma once

#include <ids/ids.hpp>
#include <paths/local_path.hpp>
#include <paths/remote_path.hpp>
#include <shared_data/character_set.hpp>
#include <shared_data/documents/document_backup.hpp>

#include <optional>
#include <string>
#include <variant>

namespace Documents
{
    enum class RemoteProtocol
    {
        Sftp,
        Ftp
    };

    /**
     * @brief A server and the login a session reaches it with. A remote document saves only through a session to the
     *        same.
     */
    struct RemoteServer
    {
        RemoteProtocol protocol{RemoteProtocol::Sftp};
        std::string host{};
        int port{0};
        /** @brief The login, empty when the session names none. */
        std::string user{};
        /** @brief The character set the session reads file names in. */
        SharedData::CharacterSet fileNameCharacterSet{SharedData::CharacterSet::Utf8};

        bool operator==(RemoteServer const&) const = default;
    };

    /**
     * @brief Where a remote document came from: the server of a session and the path on it.
     */
    struct RemoteOrigin
    {
        /** @brief The backend session it was opened through. */
        Ids::SessionId sessionId;
        RemoteServer server{};
        /** @brief The path as opened, a link's own path for a link. */
        Paths::RemotePath path{};
        /** @brief The file its saves replace, where a link ends. */
        Paths::RemotePath savedTo{};
    };

    /**
     * @brief Where a document came from: a local file, or a file on a server.
     */
    using Origin = std::variant<Paths::LocalPath, RemoteOrigin>;

    bool isRemote(Origin const& origin);

    /**
     * @brief The last name of the origin's path, nothing for a path without one.
     */
    std::optional<std::string> baseNameOf(Origin const& origin);

    /**
     * @brief The file name of a document's origin for display, the whole path when it has none.
     */
    std::string fileNameOf(Origin const& origin);

    /**
     * @brief The path on the origin's side: the local path, or the path on the server without the host.
     */
    std::string pathTextOf(Origin const& origin);

    /**
     * @brief The origin for dialogs and tooltips: the local path, or user@host:/path (host:/path without a user).
     */
    std::string originText(Origin const& origin);

    /**
     * @brief Whether both name the same file: the same local path, or on the same server for the same login the
     *        same path as opened, or one's path where the other's link ends. A path outside ASCII is another file in
     *        another character set.
     */
    bool sameFile(Origin const& first, Origin const& second);

    /**
     * @return Whether a session to @p server may open @p backup: it is from the same server and login, and its path
     *         names the same file in the character set of the session.
     */
    bool isBackupOf(SharedData::DocumentBackup const& backup, RemoteServer const& server);

    /**
     * @brief Where the system's save dialog starts for the local file @p path: the file itself, with backslashes on
     *        Windows, whose dialog refuses slashes. On macOS (@p macOs) its folder: the dialog there would take the
     *        whole path for the name.
     */
    std::string saveDialogPathOf(Paths::LocalPath const& path, bool macOs);
}
