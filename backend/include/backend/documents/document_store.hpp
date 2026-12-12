#pragma once

#include <backend/documents/local_file_facts.hpp>
#include <ids/ids.hpp>
#include <paths/local_path.hpp>
#include <shared_data/documents/document_failures.hpp>

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace Documents
{
    /**
     * @brief The largest file the editor opens.
     */
    constexpr std::uintmax_t editorSizeLimit = 10u * 1024u * 1024u;

    struct OpenedDocument
    {
        Ids::DocumentId id{};
        std::string bytes{};
        std::optional<SharedData::DocumentReadOnlyReason> readOnly{};
    };

    struct OpenError
    {
        SharedData::DocumentOpenFailure failure{SharedData::DocumentOpenFailure::ReadFailed};
        std::string message{};
        /** @brief The file's size, for TooLarge. */
        std::uintmax_t size{0u};
    };

    struct SaveError
    {
        SharedData::DocumentSaveFailure failure{SharedData::DocumentSaveFailure::WriteFailed};
        std::string message{};
    };

    /**
     * @brief The documents open in the editor, by id, with the state a save checks against. Outlives the sessions.
     *
     * A save writes a temporary file next to the target (a link's target) and renames it over it, with the target's
     * permissions. It is refused when the file changed or vanished since it was opened or last saved, judged by size
     * and modification time.
     */
    class DocumentStore
    {
      public:
        /**
         * @param sizeLimit Larger files are refused with TooLarge.
         * @param stat How files are examined, replaced by tests.
         */
        explicit DocumentStore(std::uintmax_t sizeLimit, LocalFileStat stat = statLocalFile);

        std::expected<OpenedDocument, OpenError> openLocal(Paths::LocalPath const& path);

        /**
         * @brief Writes @p bytes to the file of the document. Refused for read-only documents, and for files that are
         *        read-only by now.
         */
        std::expected<void, SaveError> save(Ids::DocumentId const& id, std::string_view bytes);

        /**
         * @return False for an unknown document.
         */
        bool close(Ids::DocumentId const& id);

        /**
         * @brief Forgets every document, for a frontend that loads anew.
         */
        void reset();

      private:
        struct Entry
        {
            Paths::LocalPath path;
            std::uintmax_t size{0u};
            std::filesystem::file_time_type modified{};
            std::optional<SharedData::DocumentReadOnlyReason> readOnly{};
        };

        std::uintmax_t sizeLimit_;
        LocalFileStat stat_;
        std::unordered_map<Ids::DocumentId, Entry, Ids::IdHash> entries_{};
    };
}
