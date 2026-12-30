#include <backend/documents/document_store.hpp>
#include <backend/documents/file_bytes.hpp>
#include <utility/error_message.hpp>
#include <utility/extended_length_path.hpp>
#include <utility/flush_to_disk.hpp>
#include <gimo.hpp>
#include <gimo_ext/std-expected.hpp>

#include <algorithm>
#include <optional>
#include <utility>

namespace Documents
{
    namespace
    {
        using SharedData::DocumentOpenFailure;
        using SharedData::DocumentSaveFailure;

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
            return stat(target) >>= gimo::or_map_error(&saveErrorOf) |
                gimo::and_then(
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

        /**
         * @brief The file @p path names, a link's target, in its extended-length form.
         */
        std::expected<std::filesystem::path, SaveError> resolvedTarget(Paths::LocalPath const& path)
        {
            std::error_code error{};
            // canonical gives the path without the extended-length prefix on Windows.
            const auto target = Utility::extendedLengthPath(
                std::filesystem::canonical(Utility::extendedLengthPath(path.native()), error)
            );
            if (error)
                return std::unexpected(saveErrorOf(error));
            return target;
        }

        /**
         * @brief Why the new file of a Save as could not be made: something is there by now, or the system's error.
         */
        SaveError createFailureOf(std::error_code const& error)
        {
            if (error == std::errc::file_exists)
                return SaveError{.failure = DocumentSaveFailure::TargetExists};
            return SaveError{.failure = DocumentSaveFailure::WriteFailed, .message = Utility::errorMessage(error)};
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

    void DocumentStore::sizeLimit(std::uintmax_t limit)
    {
        sizeLimit_ = limit;
    }

    std::expected<DocumentStore::ReadFile, OpenError>
    DocumentStore::readFile(Paths::LocalPath const& path, std::uintmax_t sizeLimit) const
    {
        const auto native = Utility::extendedLengthPath(path.native());
        const auto facts = stat_(native);
        if (!facts)
            return std::unexpected(openErrorOf(facts.error()));
        if (!facts->regularFile)
            return std::unexpected(OpenError{.failure = DocumentOpenFailure::NotAFile});
        if (facts->size > sizeLimit)
            return std::unexpected(OpenError{.failure = DocumentOpenFailure::TooLarge, .size = facts->size});
        return readBytes(native, facts->size) >>= gimo::or_map_error(&openErrorOf) |
            gimo::and_map(
                [&facts](std::string bytes)
                {
                    return ReadFile{.facts = *facts, .bytes = std::move(bytes)};
                }
            );
    }

    std::expected<OpenedDocument, OpenError>
    DocumentStore::openLocal(Paths::LocalPath const& path, std::optional<std::uintmax_t> sizeLimit)
    {
        const auto limit = std::min(sizeLimit_, sizeLimit.value_or(sizeLimit_));
        return readFile(path, limit) >>=
            gimo::and_map(
                [this, &path](ReadFile read)
                {
                    const auto readOnly = readOnlyReasonOf(read.facts);
                    auto id = Ids::generateDocumentId();
                    entries_.insert_or_assign(
                        id,
                        Entry{
                            .path = path, .size = read.facts.size, .modified = read.facts.modified, .readOnly = readOnly
                        }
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
        return readFile(entry.path, sizeLimit_) >>=
            gimo::and_map(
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
        const auto kept = LocalFileFacts{.size = entry.size, .modified = entry.modified};
        const auto expected = check == SaveCheck::Unchanged ? std::optional{kept} : std::nullopt;
        return resolvedTarget(entry.path) >>=
            gimo::and_then(
                [this, bytes, &expected](std::filesystem::path const& target)
                {
                    return replaceFile(target, bytes, expected);
                }
            ) |
            gimo::and_tap(
                [&entry, bytes](std::optional<LocalFileFacts> const& saved)
                {
                    noteSaved(entry, saved, bytes.size());
                }
            ) |
            gimo::drop_value();
    }

    std::expected<void, SaveError> DocumentStore::saveAs(
        Ids::DocumentId const& id,
        Paths::LocalPath const& path,
        std::string_view bytes,
        ExistingFile existing
    )
    {
        const auto found = entries_.find(id);
        if (found == entries_.end())
            return std::unexpected(SaveError{.failure = DocumentSaveFailure::UnknownDocument});
        const auto native = Utility::extendedLengthPath(path.native());
        const auto there = stat_(native);
        if (!there && !isNotFound(there.error()))
            return std::unexpected(saveErrorOf(there.error()));
        if (there && !there->regularFile)
            return std::unexpected(SaveError{.failure = DocumentSaveFailure::NotAFile});
        if (there && existing == ExistingFile::Refuse)
            return std::unexpected(SaveError{.failure = DocumentSaveFailure::TargetExists});

        // A new file is made first, so it has the permissions of a new file and nobody else takes the name meanwhile.
        if (!there)
        {
            if (const auto created = createNewFile(native); !created)
                return std::unexpected(createFailureOf(created.error()));
        }
        const auto target = resolvedTarget(path);
        const auto written = target >>= gimo::and_then(
            [this, bytes](std::filesystem::path const& resolved)
            {
                return replaceFile(resolved, bytes, std::nullopt);
            }
        );
        if (!written)
        {
            if (!there && target)
            {
                // The made file goes again, unless something was written into it meanwhile.
                const auto left = stat_(*target);
                std::error_code ignored{};
                if (left && left->size == 0u)
                    std::filesystem::remove(*target, ignored);
            }
            return std::unexpected(written.error());
        }
        auto& entry = found->second;
        entry.path = path;
        entry.readOnly.reset();
        noteSaved(entry, *written, bytes.size());
        return {};
    }

    std::expected<std::optional<LocalFileFacts>, SaveError> DocumentStore::replaceFile(
        std::filesystem::path const& target,
        std::string_view bytes,
        std::optional<LocalFileFacts> const& expected
    ) const
    {
        const auto before = writableFacts(stat_, target, expected);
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
        std::error_code error{};
        std::filesystem::permissions(temporary, current->permissions, error);
        if (!error)
            std::filesystem::rename(temporary, target, error);
        if (error)
            return std::unexpected(saveErrorOf(error));
        removal.keep();
        // The file is saved either way, some file systems refuse to flush a directory.
        static_cast<void>(Utility::flushDirectoryToDisk(target.parent_path()));
        const auto saved = stat_(target);
        return saved ? std::optional{*saved} : std::nullopt;
    }

    void DocumentStore::noteSaved(Entry& entry, std::optional<LocalFileFacts> const& saved, std::size_t size)
    {
        // Without the new state the next save finds a conflict, which is the safe side.
        entry.size = saved ? saved->size : size;
        entry.modified = saved ? saved->modified : std::filesystem::file_time_type{};
        // What a reload read is no longer the file.
        entry.pendingReload.reset();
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
