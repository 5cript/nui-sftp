#pragma once

#include <backend/documents/local_file_facts.hpp>
#include <ids/ids.hpp>
#include <paths/local_path.hpp>
#include <remote_io/async/unfinished_task_result.hpp>
#include <shared_data/documents/document_failures.hpp>
#include <shared_data/file_operations/operation_error_type.hpp>
#include <shared_data/file_tracking/upload_failure.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace Documents
{
    struct OpenedDocument
    {
        Ids::DocumentId id{};
        /** @brief The file's content. */
        std::string bytes{};
        /** @brief Why the document is read-only, nothing when it is editable. */
        std::optional<SharedData::DocumentReadOnlyReason> readOnly{};
    };

    struct ReloadedDocument
    {
        /** @brief The file's content as read now. */
        std::string bytes{};
        /** @brief Names this read for adoptReload. */
        std::string revision{};
    };

    struct OpenError
    {
        SharedData::DocumentOpenFailure failure{SharedData::DocumentOpenFailure::ReadFailed};
        /** @brief The system's message, empty for NotAFile and TooLarge. */
        std::string message{};
        /** @brief The file's size, for TooLarge. */
        std::uintmax_t size{0u};
    };

    /**
     * @brief What a save checks before it writes: Unchanged refuses a file changed since it was opened, reloaded or
     *        last saved, Overwrite writes over such changes. Both refuse a change made while the bytes are written.
     */
    enum class SaveCheck
    {
        Unchanged,
        Overwrite
    };

    /**
     * @brief What Save as does with a file at the new path: Refuse it (TargetExists), or Replace it after the user
     *        agreed.
     */
    enum class ExistingFile
    {
        Refuse,
        Replace
    };

    struct SaveError
    {
        SharedData::DocumentSaveFailure failure{SharedData::DocumentSaveFailure::WriteFailed};
        /** @brief The system's message, empty for UnknownDocument, ReadOnly and Conflict. */
        std::string message{};
        /** @brief WriteFailed of a remote document: why its upload failed. */
        std::optional<SharedData::UploadFailureReason> uploadFailure{};
        /** @brief WriteFailed of a remote document: the upload operation's error, where it told one. */
        std::optional<SharedData::OperationErrorType> operationError{};
        /** @brief A failed Save as of a remote document: why its session refused it back on its old file. */
        std::optional<std::string> unbound{};
    };

    /**
     * @brief The documents open in the editor, by id, with the state a save checks against. Outlives the sessions.
     *
     * A save writes a temporary file next to the target (a link's target), readable by its owner alone while it is
     * written, and renames it over the target with the target's permissions. It is refused when the file changed or
     * vanished since it was opened or last saved, judged by size and modification time before the write and again
     * before the rename.
     *
     * Known limits of the rename: other hard links of the file keep the old content, and of the file's metadata only
     * the permissions are kept. The group, ACLs, extended attributes (SELinux labels, macOS tags), Windows attributes
     * and alternate data streams are those of a new file in the folder.
     */
    class DocumentStore
    {
      public:
        /**
         * @param sizeLimit Larger files are refused with TooLarge.
         * @param stat How files are examined, replaced by tests.
         */
        explicit DocumentStore(std::uintmax_t sizeLimit, LocalFileStat stat = statLocalFile);

        /**
         * @brief Refuses larger files from the next open or reload on.
         */
        void sizeLimit(std::uintmax_t limit);

        /**
         * @brief Reads the file at @p path (a link's target) and keeps it under a new id. Refuses missing files
         *        (NotFound), anything but a regular file (NotAFile) and files over the size limit (TooLarge). Files
         *        of another user or write-protected files open read-only.
         * @param sizeLimit A lower size limit than the store's for this open.
         */
        std::expected<OpenedDocument, OpenError>
        openLocal(Paths::LocalPath const& path, std::optional<std::uintmax_t> sizeLimit = std::nullopt);

        /**
         * @brief Writes @p bytes to the file of the document. Refused for read-only documents, and for files that are
         *        read-only by now.
         */
        std::expected<void, SaveError>
        save(Ids::DocumentId const& id, std::string_view bytes, SaveCheck check = SaveCheck::Unchanged);

        /**
         * @brief Writes @p bytes to the file at @p path (a link's target) and makes it the document's file: saves go
         *        there from now on and check against it, the old file stays as it was. A file at @p path is refused
         *        unless @p existing says Replace (TargetExists), as is anything but a regular file (NotAFile) and a
         *        read-only file (ReadOnly). A new file gets the folder's usual permissions, a replaced one keeps its
         *        own. The document is editable afterwards, a read-only one too.
         */
        std::expected<void, SaveError> saveAs(
            Ids::DocumentId const& id,
            Paths::LocalPath const& path,
            std::string_view bytes,
            ExistingFile existing = ExistingFile::Refuse
        );

        /**
         * @brief Reads the file of the document again. Refused like an open. Saves keep checking against the old
         *        state until the editor took the text and calls adoptReload, so a reload the editor refuses cannot
         *        hide the change. The document stays read-only or editable as it opened.
         */
        std::expected<ReloadedDocument, OpenError> reload(Ids::DocumentId const& id);

        /**
         * @brief Makes the file as the reload named @p revision read it what saves check against.
         *
         * @return False for an unknown document, or when a later reload or a save came in between.
         */
        bool adoptReload(Ids::DocumentId const& id, std::string const& revision);

        /**
         * @brief Forgets the document.
         *
         * @return False for an unknown document.
         */
        bool close(Ids::DocumentId const& id);

        /**
         * @brief Forgets every document, for a frontend that loads anew.
         */
        void reset();

      private:
        /** @brief A file as an open or a reload examined and read it. */
        struct ReadFile
        {
            LocalFileFacts facts;
            std::string bytes;
        };

        /** @brief A reload not adopted yet, with the state of the file it read. */
        struct PendingReload
        {
            std::string revision;
            std::uintmax_t size{0u};
            std::filesystem::file_time_type modified{};
        };

        /**
         * @brief Examines and reads the file at @p path like an open does, refusing it above @p sizeLimit.
         */
        std::expected<ReadFile, OpenError> readFile(Paths::LocalPath const& path, std::uintmax_t sizeLimit) const;

        /**
         * @brief Writes @p bytes over @p target by a temporary file and a rename, refused when the file is read-only
         *        or differs from @p expected before the write or before the rename.
         * @return The facts of the written file, nothing when the system cannot tell them.
         */
        std::expected<std::optional<LocalFileFacts>, SaveError> replaceFile(
            std::filesystem::path const& target,
            std::string_view bytes,
            std::optional<LocalFileFacts> const& expected
        ) const;

        struct Entry
        {
            Paths::LocalPath path;
            std::uintmax_t size{0u};
            std::filesystem::file_time_type modified{};
            std::optional<SharedData::DocumentReadOnlyReason> readOnly{};
            std::optional<PendingReload> pendingReload{};
        };

        /**
         * @brief The state @p entry checks its next save against, after a save that wrote @p size bytes.
         */
        static void noteSaved(Entry& entry, std::optional<LocalFileFacts> const& saved, std::size_t size);

        std::uintmax_t sizeLimit_;
        LocalFileStat stat_;
        std::unordered_map<Ids::DocumentId, Entry, Ids::IdHash> entries_{};
    };
}

namespace RemoteIo
{
    /**
     * @brief A read of a remote document that its file system dropped: the connection is gone.
     */
    template <>
    struct UnfinishedTaskResult<Documents::OpenError>
    {
        Documents::OpenError operator()() const
        {
            return {.failure = SharedData::DocumentOpenFailure::NotConnected};
        }
    };

    /**
     * @brief A look at the target of a Save as that its file system dropped: the connection is gone.
     */
    template <>
    struct UnfinishedTaskResult<Documents::SaveError>
    {
        Documents::SaveError operator()() const
        {
            return {.failure = SharedData::DocumentSaveFailure::NotConnected};
        }
    };
}
