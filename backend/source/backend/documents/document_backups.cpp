#include <backend/documents/document_backups.hpp>
#include <backend/documents/file_bytes.hpp>
#include <paths/local_path.hpp>
#include <paths/native.hpp>
#include <utility/flush_to_disk.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <utility>

namespace Documents
{
    namespace
    {
        constexpr std::string_view factsName = "backup.json";
        /** @brief The remote name stays in the facts, no local system has to take it. */
        constexpr std::string_view contentName = "content";
        constexpr std::string_view partialPrefix = ".partial-";
        constexpr std::uintmax_t factsSizeLimit = 1024u * 1024u;

        /**
         * @brief Whether @p name can be the id of a backup, a UUID: letters, digits and dashes only.
         */
        bool isBackupIdName(std::string_view name)
        {
            return !name.empty() &&
                std::ranges::all_of(
                       name,
                       [](char character)
                       {
                           return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'z') ||
                               (character >= 'A' && character <= 'Z') || character == '-';
                       }
                );
        }

        std::uint64_t secondsSinceEpoch()
        {
            const auto now = std::chrono::system_clock::now().time_since_epoch();
            return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(now).count());
        }

        std::expected<void, std::error_code> makeOwnerOnlyDirectory(std::filesystem::path const& path)
        {
            std::error_code error{};
            std::filesystem::create_directories(path, error);
            if (error)
                return std::unexpected(error);
#ifndef _WIN32
            std::filesystem::permissions(path, std::filesystem::perms::owner_all, error);
            if (error)
                return std::unexpected(error);
#endif
            return {};
        }

        /**
         * @brief Removes a directory when it goes, unless it was kept.
         */
        class RemovedDirectoryUnlessKept
        {
          public:
            explicit RemovedDirectoryUnlessKept(std::filesystem::path path)
                : path_{std::move(path)}
            {}
            ~RemovedDirectoryUnlessKept()
            {
                if (kept_)
                    return;
                std::error_code ignored{};
                std::filesystem::remove_all(path_, ignored);
            }
            RemovedDirectoryUnlessKept(RemovedDirectoryUnlessKept const&) = delete;
            RemovedDirectoryUnlessKept& operator=(RemovedDirectoryUnlessKept const&) = delete;
            RemovedDirectoryUnlessKept(RemovedDirectoryUnlessKept&&) = delete;
            RemovedDirectoryUnlessKept& operator=(RemovedDirectoryUnlessKept&&) = delete;

            void keep()
            {
                kept_ = true;
            }

          private:
            std::filesystem::path path_;
            bool kept_{false};
        };

        std::optional<SharedData::DocumentBackup> readFacts(std::filesystem::path const& directory)
        {
            const auto bytes = readBytes(directory / factsName, factsSizeLimit);
            if (!bytes)
                return std::nullopt;
            const auto json = nlohmann::json::parse(*bytes, nullptr, false);
            if (json.is_discarded())
                return std::nullopt;
            try
            {
                return json.get<SharedData::DocumentBackup>();
            }
            catch (nlohmann::json::exception const&)
            {
                return std::nullopt;
            }
        }
    }

    DocumentBackups::DocumentBackups(std::filesystem::path root)
        : root_{std::move(root)}
    {}

    std::filesystem::path DocumentBackups::directoryOf(Ids::DocumentBackupId const& id) const
    {
        return root_ / Paths::nativeFromUtf8(id.value());
    }

    std::expected<SharedData::DocumentBackup, std::error_code>
    DocumentBackups::keep(Facts const& facts, std::string_view bytes)
    {
        const auto id = Ids::generateDocumentBackupId();
        const auto partial = root_ / Paths::nativeFromUtf8(std::string{partialPrefix} + id.value());
        const auto content = Paths::LocalPath::make(directoryOf(id) / contentName);
        if (!content)
            return std::unexpected(std::make_error_code(std::errc::invalid_argument));

        if (const auto made = makeOwnerOnlyDirectory(root_); !made)
            return std::unexpected(made.error());
        if (const auto made = makeOwnerOnlyDirectory(partial); !made)
            return std::unexpected(made.error());
        RemovedDirectoryUnlessKept partialGuard{partial};

        const SharedData::DocumentBackup backup{
            .id = id,
            .server = facts.server,
            .path = facts.path,
            .content = *content,
            .sizeBytes = bytes.size(),
            .keptAt = secondsSinceEpoch(),
            .mode = facts.mode,
            .expected = facts.expected,
        };
        const auto written = writeOwnerOnly(partial / contentName, bytes)
                                 .and_then(
                                     [&partial, &backup]()
                                     {
                                         return writeOwnerOnly(partial / factsName, nlohmann::json(backup).dump(4));
                                     }
                                 );
        if (!written)
            return std::unexpected(written.error());

        std::error_code error{};
        std::filesystem::rename(partial, directoryOf(id), error);
        if (error)
            return std::unexpected(error);
        partialGuard.keep();
        // The backup is complete either way, some file systems refuse to flush a directory.
        static_cast<void>(Utility::flushDirectoryToDisk(root_));
        return backup;
    }

    std::vector<SharedData::DocumentBackup> DocumentBackups::list() const
    {
        std::vector<SharedData::DocumentBackup> backups{};
        std::error_code error{};
        for (
            auto iterator = std::filesystem::directory_iterator{root_, error};
            !error && iterator != std::filesystem::directory_iterator{};
            iterator.increment(error)
        )
        {
            const auto name = Paths::nativeToUtf8(iterator->path().filename());
            if (name.starts_with('.') || !iterator->is_directory())
                continue;
            auto backup = readFacts(iterator->path());
            if (backup && backup->id.value() == name)
                backups.push_back(std::move(*backup));
        }
        std::ranges::sort(
            backups,
            [](SharedData::DocumentBackup const& first, SharedData::DocumentBackup const& second)
            {
                if (first.keptAt != second.keptAt)
                    return first.keptAt < second.keptAt;
                return first.id.value() < second.id.value();
            }
        );
        return backups;
    }

    std::optional<SharedData::DocumentBackup> DocumentBackups::find(Ids::DocumentBackupId const& id) const
    {
        if (!isBackupIdName(id.value()))
            return std::nullopt;
        auto backup = readFacts(directoryOf(id));
        if (!backup || backup->id != id)
            return std::nullopt;
        return backup;
    }

    std::expected<std::string, std::error_code> DocumentBackups::read(SharedData::DocumentBackup const& backup) const
    {
        // Read below the backup's own directory, whatever its facts name.
        return readBytes(directoryOf(backup.id) / contentName, backup.sizeBytes);
    }

    std::expected<void, std::error_code> DocumentBackups::remove(Ids::DocumentBackupId const& id)
    {
        if (!isBackupIdName(id.value()))
            return std::unexpected(std::make_error_code(std::errc::invalid_argument));
        std::error_code error{};
        std::filesystem::remove_all(directoryOf(id), error);
        if (error)
            return std::unexpected(error);
        return {};
    }
}
