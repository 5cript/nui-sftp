#include <backend/documents/document_store.hpp>
#include <utility/error_message.hpp>
#include <utility/extended_length_path.hpp>
#include <utility/flush_to_disk.hpp>
#include <utility/permissions.hpp>

#include <cerrno>
#include <fstream>
#include <ios>
#include <optional>
#include <utility>

namespace Documents
{
    namespace
    {
        using SharedData::DocumentOpenFailure;
        using SharedData::DocumentSaveFailure;

        std::error_code lastErrorOr(std::errc fallback)
        {
            if (errno != 0)
                return {errno, std::generic_category()};
            return std::make_error_code(fallback);
        }

        bool isNotFound(std::error_code const& error)
        {
            return error == std::errc::no_such_file_or_directory;
        }

        /**
         * @brief Removes the file at its path when it goes, unless it was kept.
         */
        class RemovedUnlessKept
        {
          public:
            explicit RemovedUnlessKept(std::filesystem::path path)
                : path_{std::move(path)}
            {}
            ~RemovedUnlessKept()
            {
                if (kept_)
                    return;
                std::error_code ignored{};
                std::filesystem::remove(path_, ignored);
            }
            RemovedUnlessKept(RemovedUnlessKept const&) = delete;
            RemovedUnlessKept& operator=(RemovedUnlessKept const&) = delete;
            RemovedUnlessKept(RemovedUnlessKept&&) = delete;
            RemovedUnlessKept& operator=(RemovedUnlessKept&&) = delete;

            void keep()
            {
                kept_ = true;
            }

          private:
            std::filesystem::path path_;
            bool kept_{false};
        };

        std::expected<std::string, std::error_code> readBytes(std::filesystem::path const& path, std::uintmax_t size)
        {
            errno = 0;
            std::ifstream stream{path, std::ios::binary};
            if (!stream.is_open())
                return std::unexpected(lastErrorOr(std::errc::io_error));
            std::string bytes(static_cast<std::size_t>(size), '\0');
            stream.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            if (stream.bad())
                return std::unexpected(lastErrorOr(std::errc::io_error));
            bytes.resize(static_cast<std::size_t>(stream.gcount()));
            return bytes;
        }

        /**
         * @brief Creates @p path, readable by its owner alone (POSIX), and writes @p bytes to it, up to the disk.
         */
        std::expected<void, std::error_code> writeOwnerOnly(std::filesystem::path const& path, std::string_view bytes)
        {
            if (const auto restricted = Utility::restrictToOwner(path); !restricted)
                return restricted;
            errno = 0;
            std::ofstream stream{path, std::ios::binary | std::ios::trunc};
            if (!stream.is_open())
                return std::unexpected(lastErrorOr(std::errc::io_error));
            stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            stream.close();
            if (stream.fail())
                return std::unexpected(lastErrorOr(std::errc::io_error));
            return Utility::flushToDisk(path);
        }

        SaveError saveErrorOf(std::error_code const& error)
        {
            return SaveError{
                .failure = isNotFound(error) ? DocumentSaveFailure::Vanished : DocumentSaveFailure::WriteFailed,
                .message = Utility::errorMessage(error),
            };
        }

        /**
         * @brief The facts of @p target, refused when it became read-only, or when its size or modification time
         *        differ from @p expected, if given.
         */
        std::expected<LocalFileFacts, SaveError> writableFacts(
            LocalFileStat const& stat,
            std::filesystem::path const& target,
            std::optional<LocalFileFacts> const& expected
        )
        {
            return stat(target)
                .transform_error(saveErrorOf)
                .and_then(
                    [&expected](LocalFileFacts facts) -> std::expected<LocalFileFacts, SaveError>
                    {
                        if (expected && (facts.size != expected->size || facts.modified != expected->modified))
                            return std::unexpected(SaveError{.failure = DocumentSaveFailure::Conflict});
                        if (readOnlyReasonOf(facts))
                            return std::unexpected(SaveError{.failure = DocumentSaveFailure::ReadOnly});
                        return facts;
                    }
                );
        }

        OpenError openErrorOf(std::error_code const& error)
        {
            return OpenError{
                .failure = isNotFound(error) ? DocumentOpenFailure::NotFound : DocumentOpenFailure::ReadFailed,
                .message = Utility::errorMessage(error),
            };
        }
    }

    DocumentStore::DocumentStore(std::uintmax_t sizeLimit, LocalFileStat stat)
        : sizeLimit_{sizeLimit}
        , stat_{std::move(stat)}
    {}

    std::expected<DocumentStore::ReadFile, OpenError> DocumentStore::readFile(Paths::LocalPath const& path) const
    {
        const auto native = Utility::extendedLengthPath(path.native());
        const auto facts = stat_(native);
        if (!facts)
            return std::unexpected(openErrorOf(facts.error()));
        if (!facts->regularFile)
            return std::unexpected(OpenError{.failure = DocumentOpenFailure::NotAFile});
        if (facts->size > sizeLimit_)
            return std::unexpected(OpenError{.failure = DocumentOpenFailure::TooLarge, .size = facts->size});
        return readBytes(native, facts->size)
            .transform_error(openErrorOf)
            .transform(
                [&facts](std::string bytes)
                {
                    return ReadFile{.facts = *facts, .bytes = std::move(bytes)};
                }
            );
    }

    std::expected<OpenedDocument, OpenError> DocumentStore::openLocal(Paths::LocalPath const& path)
    {
        return readFile(path).transform(
            [this, &path](ReadFile read)
            {
                const auto readOnly = readOnlyReasonOf(read.facts);
                auto id = Ids::generateDocumentId();
                entries_.insert_or_assign(
                    id,
                    Entry{.path = path, .size = read.facts.size, .modified = read.facts.modified, .readOnly = readOnly}
                );
                return OpenedDocument{.id = std::move(id), .bytes = std::move(read.bytes), .readOnly = readOnly};
            }
        );
    }

    std::expected<ReloadedDocument, OpenError> DocumentStore::reload(Ids::DocumentId const& id)
    {
        const auto found = entries_.find(id);
        if (found == entries_.end())
            return std::unexpected(OpenError{.failure = DocumentOpenFailure::UnknownDocument});
        auto& entry = found->second;
        return readFile(entry.path)
            .transform(
                [&entry](ReadFile read)
                {
                    auto revision = Ids::generateId().value();
                    entry.pendingReload =
                        PendingReload{.revision = revision, .size = read.facts.size, .modified = read.facts.modified};
                    return ReloadedDocument{.bytes = std::move(read.bytes), .revision = std::move(revision)};
                }
            );
    }

    bool DocumentStore::adoptReload(Ids::DocumentId const& id, std::string const& revision)
    {
        const auto found = entries_.find(id);
        if (found == entries_.end())
            return false;
        auto& entry = found->second;
        if (!entry.pendingReload || entry.pendingReload->revision != revision)
            return false;
        entry.size = entry.pendingReload->size;
        entry.modified = entry.pendingReload->modified;
        entry.pendingReload.reset();
        return true;
    }

    std::expected<void, SaveError>
    DocumentStore::save(Ids::DocumentId const& id, std::string_view bytes, SaveCheck check)
    {
        const auto found = entries_.find(id);
        if (found == entries_.end())
            return std::unexpected(SaveError{.failure = DocumentSaveFailure::UnknownDocument});
        auto& entry = found->second;
        if (entry.readOnly)
            return std::unexpected(SaveError{.failure = DocumentSaveFailure::ReadOnly});

        std::error_code error{};
        // canonical gives the path without the extended-length prefix on Windows.
        const auto target = Utility::extendedLengthPath(
            std::filesystem::canonical(Utility::extendedLengthPath(entry.path.native()), error)
        );
        if (error)
            return std::unexpected(saveErrorOf(error));
        const auto kept = LocalFileFacts{.size = entry.size, .modified = entry.modified};
        const auto before =
            writableFacts(stat_, target, check == SaveCheck::Unchanged ? std::optional{kept} : std::nullopt);
        if (!before)
            return std::unexpected(before.error());

        // A name of its own length, so long names stay savable.
        const auto temporary = target.parent_path() / (".nui-sftp-" + Ids::generateId().value() + ".save");
        RemovedUnlessKept removal{temporary};
        if (const auto written = writeOwnerOnly(temporary, bytes); !written)
            return std::unexpected(saveErrorOf(written.error()));
        // Changes made elsewhere while it was written.
        const auto current = writableFacts(stat_, target, *before);
        if (!current)
            return std::unexpected(current.error());
        std::filesystem::permissions(temporary, current->permissions, error);
        if (!error)
            std::filesystem::rename(temporary, target, error);
        if (error)
            return std::unexpected(saveErrorOf(error));
        removal.keep();
        // The file is saved either way, some file systems refuse to flush a directory.
        static_cast<void>(Utility::flushDirectoryToDisk(target.parent_path()));

        // Without the new state the next save finds a conflict, which is the safe side.
        const auto saved = stat_(target);
        entry.size = saved ? saved->size : bytes.size();
        entry.modified = saved ? saved->modified : std::filesystem::file_time_type{};
        // What a reload read is no longer the file.
        entry.pendingReload.reset();
        return {};
    }

    bool DocumentStore::close(Ids::DocumentId const& id)
    {
        return entries_.erase(id) > 0u;
    }

    void DocumentStore::reset()
    {
        entries_.clear();
    }
}
