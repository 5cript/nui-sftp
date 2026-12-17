#pragma once

#include <ids/ids.hpp>
#include <paths/remote_path.hpp>
#include <shared_data/documents/document_backup.hpp>

#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace Documents
{
    /**
     * @brief Remote documents kept on the local disk because they could not reach their server. Each backup is a
     *        directory of its own below the root: the bytes in a file named like the remote file, and its facts.
     */
    class DocumentBackups
    {
      public:
        /**
         * @brief What a backup records besides the bytes.
         */
        struct Facts
        {
            SharedData::DocumentBackupServer server{};
            Paths::RemotePath path{};
            std::string mode{};
            std::optional<SharedData::DocumentBackupExpectation> expected{};
        };

        /**
         * @param root Where the backups live, made on the first keep, readable by its owner alone (POSIX).
         */
        explicit DocumentBackups(std::filesystem::path root);

        /**
         * @brief Writes a new backup of @p bytes. A backup is either complete or not there.
         */
        std::expected<SharedData::DocumentBackup, std::error_code> keep(Facts const& facts, std::string_view bytes);

        /**
         * @brief Every complete backup, oldest first. A directory whose facts cannot be read is left out.
         */
        std::vector<SharedData::DocumentBackup> list() const;

        std::optional<SharedData::DocumentBackup> find(Ids::DocumentBackupId const& id) const;

        /**
         * @brief The bytes of @p backup.
         */
        std::expected<std::string, std::error_code> read(SharedData::DocumentBackup const& backup) const;

        /**
         * @brief Removes a backup with its directory. Removing one that is not there succeeds.
         */
        std::expected<void, std::error_code> remove(Ids::DocumentBackupId const& id);

      private:
        std::filesystem::path directoryOf(Ids::DocumentBackupId const& id) const;

        std::filesystem::path root_;
    };
}
