#include <backend/documents/document_store.hpp>
#include <utility/error_message.hpp>

#include <cerrno>
#include <fstream>
#include <ios>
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
         * @brief Writes @p bytes to a new file next to @p target with @p permissions and renames it over @p target.
         */
        std::expected<void, std::error_code>
        writeReplacing(std::filesystem::path const& target, std::string_view bytes, std::filesystem::perms permissions)
        {
            std::filesystem::path name{"."};
            name += target.filename();
            name += "." + Ids::generateId().value() + ".save";
            const auto temporary = target.parent_path() / name;

            errno = 0;
            std::ofstream stream{temporary, std::ios::binary | std::ios::noreplace};
            if (!stream.is_open())
                return std::unexpected(lastErrorOr(std::errc::io_error));
            RemovedUnlessKept removal{temporary};
            stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            stream.close();
            if (stream.fail())
                return std::unexpected(lastErrorOr(std::errc::io_error));

            std::error_code error{};
            std::filesystem::permissions(temporary, permissions, error);
            if (error)
                return std::unexpected(error);
            std::filesystem::rename(temporary, target, error);
            if (error)
                return std::unexpected(error);
            removal.keep();
            return {};
        }
    }

    DocumentStore::DocumentStore(std::uintmax_t sizeLimit, LocalFileStat stat)
        : sizeLimit_{sizeLimit}
        , stat_{std::move(stat)}
    {}

    std::expected<OpenedDocument, OpenError> DocumentStore::openLocal(Paths::LocalPath const& path)
    {
        const auto native = path.native();
        const auto facts = stat_(native);
        if (!facts)
        {
            return std::unexpected(
                OpenError{
                    .failure =
                        isNotFound(facts.error()) ? DocumentOpenFailure::NotFound : DocumentOpenFailure::ReadFailed,
                    .message = Utility::errorMessage(facts.error()),
                }
            );
        }
        if (!facts->regularFile)
            return std::unexpected(OpenError{.failure = DocumentOpenFailure::NotAFile});
        if (facts->size > sizeLimit_)
            return std::unexpected(OpenError{.failure = DocumentOpenFailure::TooLarge, .size = facts->size});

        return readBytes(native, facts->size)
            .transform_error(
                [](std::error_code const& error)
                {
                    return OpenError{
                        .failure = isNotFound(error) ? DocumentOpenFailure::NotFound : DocumentOpenFailure::ReadFailed,
                        .message = Utility::errorMessage(error),
                    };
                }
            )
            .transform(
                [this, &path, &facts](std::string bytes)
                {
                    const auto readOnly = readOnlyReasonOf(*facts);
                    auto id = Ids::generateDocumentId();
                    entries_.insert_or_assign(
                        id, Entry{.path = path, .size = facts->size, .modified = facts->modified, .readOnly = readOnly}
                    );
                    return OpenedDocument{.id = std::move(id), .bytes = std::move(bytes), .readOnly = readOnly};
                }
            );
    }

    std::expected<void, SaveError> DocumentStore::save(Ids::DocumentId const& id, std::string_view bytes)
    {
        const auto found = entries_.find(id);
        if (found == entries_.end())
            return std::unexpected(SaveError{.failure = DocumentSaveFailure::UnknownDocument});
        auto& entry = found->second;
        if (entry.readOnly)
            return std::unexpected(SaveError{.failure = DocumentSaveFailure::ReadOnly});

        const auto failure = [](std::error_code const& error)
        {
            return std::unexpected(
                SaveError{
                    .failure = isNotFound(error) ? DocumentSaveFailure::Vanished : DocumentSaveFailure::WriteFailed,
                    .message = Utility::errorMessage(error),
                }
            );
        };
        std::error_code error{};
        const auto target = std::filesystem::canonical(entry.path.native(), error);
        if (error)
            return failure(error);
        const auto facts = stat_(target);
        if (!facts)
            return failure(facts.error());
        if (facts->size != entry.size || facts->modified != entry.modified)
            return std::unexpected(SaveError{.failure = DocumentSaveFailure::Conflict});
        if (readOnlyReasonOf(*facts))
            return std::unexpected(SaveError{.failure = DocumentSaveFailure::ReadOnly});

        const auto written = writeReplacing(target, bytes, facts->permissions);
        if (!written)
            return failure(written.error());

        // Without the new state the next save finds a conflict, which is the safe side.
        const auto saved = stat_(target);
        entry.size = saved ? saved->size : bytes.size();
        entry.modified = saved ? saved->modified : std::filesystem::file_time_type{};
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
