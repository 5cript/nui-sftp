#pragma once

#include <ids/ids.hpp>
#include <paths/paths.hpp>
#include <shared_data/character_set.hpp>
#include <shared_data/directory_entry.hpp>
#include <shared_data/shared_data.hpp>
#include <utility/describe.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace SharedData
{
    BOOST_DEFINE_ENUM_CLASS(DocumentBackupProtocol, Sftp, Ftp)

    /**
     * @brief The server a backed up document belongs to. A session to the same one may save it.
     */
    struct DocumentBackupServer
    {
        DocumentBackupProtocol protocol{DocumentBackupProtocol::Sftp};
        std::string host{};
        int port{0};
        /** @brief The login, empty when the session named none. */
        std::string user{};
        /**
         * @brief The character set the session read file names in. Nothing in the backups of versions that knew UTF-8
         *        only.
         */
        std::optional<CharacterSet> fileNameCharacterSet{};

        bool operator==(DocumentBackupServer const&) const = default;
    };
    BOOST_DESCRIBE_STRUCT(DocumentBackupServer, (), (protocol, host, port, user, fileNameCharacterSet))

    /**
     * @brief The file a save expected on the server.
     */
    struct DocumentBackupServerFile
    {
        std::uint64_t mtime{0};
        std::uint64_t size{0};
        TimePrecision mtimePrecision{TimePrecision::Second};
    };
    BOOST_DESCRIBE_STRUCT(DocumentBackupServerFile, (), (mtime, size, mtimePrecision))

    /**
     * @brief What a save of the document expected on the server.
     */
    struct DocumentBackupExpectation
    {
        /** @brief Nothing when the server had no file there. */
        std::optional<DocumentBackupServerFile> file{};
        /** @brief A file the server lost is written again. */
        bool recreateWhenGone{false};
    };
    BOOST_DESCRIBE_STRUCT(DocumentBackupExpectation, (), (file, recreateWhenGone))

    /**
     * @brief A remote document's text kept on the local disk because it could not reach its server.
     */
    struct DocumentBackup
    {
        Ids::DocumentBackupId id{};
        DocumentBackupServer server{};
        /** @brief The file its saves replace. */
        Paths::RemotePath path{};
        /** @brief The file holding the bytes, "content" in the backup's directory. */
        Paths::LocalPath content{};
        std::uint64_t sizeBytes{0};
        /** @brief When it was kept, seconds since the Unix epoch. */
        std::uint64_t keptAt{0};
        /** @brief The editor mode it was kept in, as the frontend names it. */
        std::string mode{};
        /** @brief Nothing when its saves were not checked against the server. */
        std::optional<DocumentBackupExpectation> expected{};
    };
    BOOST_DESCRIBE_STRUCT(DocumentBackup, (), (id, server, path, content, sizeBytes, keptAt, mode, expected))

    /**
     * @brief The answer to "DocumentBackups::list".
     */
    struct DocumentBackupList
    {
        /** @brief Oldest first. */
        std::vector<DocumentBackup> backups{};
    };
    BOOST_DESCRIBE_STRUCT(DocumentBackupList, (), (backups))
}
