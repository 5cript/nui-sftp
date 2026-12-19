#pragma once

#include <backend/documents/document_store.hpp>
#include <backend/file_tracking/tracker.hpp>
#include <ids/ids.hpp>
#include <paths/paths.hpp>
#include <remote_io/remote_file_system.hpp>
#include <shared_data/directory_entry.hpp>

#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/strand.hpp>

#include <chrono>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>

namespace Documents
{
    /**
     * @brief What a remote document needs of its session: a file system channel and the file tracker.
     */
    struct RemoteSide
    {
        std::shared_ptr<RemoteIo::IRemoteFileSystem> fileSystem;
        FileTracking::Tracker* tracker{nullptr};
    };

    /**
     * @brief The side of a session, nothing once it is gone. Called on the strand, the side is valid within the call.
     */
    using FindRemoteSide = std::function<std::optional<RemoteSide>(Ids::SessionId const&)>;

    /**
     * @brief A remote file the editor opened, see RemoteDocuments::open().
     */
    struct OpenedRemoteDocument
    {
        OpenedDocument document;
        /** @brief The file its saves replace, the opened path's links resolved the way the server resolves them. */
        Paths::RemotePath path;
        /** @brief The server cannot tell whether the file changed: every save replaces whatever it has. */
        bool unchecked{false};
    };

    /**
     * @brief Why a remote file opens read-only: write-protected for its owner. Whose file it is decides nothing: the
     *        server alone knows who the login is (a chroot, root), a save it refuses fails.
     */
    std::optional<SharedData::DocumentReadOnlyReason> remoteReadOnlyReasonOf(SharedData::DirectoryEntry const& file);

    /**
     * @brief The documents of the editor whose files are on a server, by id. A document is bound to the session it
     *        was opened with, its saves go through that session's file tracker; it stays when the session ends, its
     *        saves are refused until it is bound again. Lives on the strand of the sessions.
     */
    class RemoteDocuments : public std::enable_shared_from_this<RemoteDocuments>
    {
      public:
        using OnOpened = std::function<void(std::expected<OpenedRemoteDocument, OpenError>)>;
        using OnSaved = std::function<void(std::expected<void, SaveError>)>;
        /** @brief Hears the file a Save as moved the document to, its links resolved, or why it did not. */
        using OnSavedAs = std::function<void(std::expected<Paths::RemotePath, SaveError>)>;
        using OnReloaded = std::function<void(std::expected<ReloadedDocument, OpenError>)>;
        /**
         * @brief Hears how far the upload of a save of the document @p id is, on the strand, before its answer.
         */
        using OnSaveProgress =
            std::function<void(Ids::DocumentId const& id, FileTracking::DocumentSaveProgress const& progress)>;

        /**
         * @param sizeLimit Larger files are refused with TooLarge.
         * @param onSaveProgress Hears how far each save is.
         * @param savingWait How long an open waits for the last save of a closed document of the file.
         */
        RemoteDocuments(
            boost::asio::strand<boost::asio::any_io_executor> strand,
            std::uintmax_t sizeLimit,
            FindRemoteSide findSide,
            OnSaveProgress onSaveProgress,
            std::chrono::milliseconds savingWait = std::chrono::seconds{2}
        );

        /**
         * @brief Refuses larger files from the next open or reload on. On the strand.
         */
        void sizeLimit(std::uintmax_t limit);

        /**
         * @brief Reads the file at @p path through the session @p sessionId, its links resolved, and registers it with
         *        the session's tracker under a new id. Refused like a local open, for a file whose closed document
         *        still saves to it after the wait (StillSaving), and for a file a watch or another document claims
         *        (Overlaps). The state examined before the read is what the first save expects.
         * @param sizeLimit A lower size limit than the store's for this open.
         */
        void open(
            Ids::SessionId const& sessionId,
            Paths::RemotePath const& path,
            OnOpened onOpened,
            std::optional<std::uintmax_t> sizeLimit = std::nullopt
        );

        /**
         * @brief Saves @p bytes through the bound session, see FileTracking::Tracker::saveDocument(). A file deleted
         *        on the server is written again, a failed upload is WriteFailed with its reason.
         */
        void save(Ids::DocumentId const& id, std::string bytes, SaveCheck check, OnSaved onSaved);

        /**
         * @brief Saves @p bytes to @p path through the bound session and makes that the document's file: its entry in
         *        the tracker moves there, later saves go there and expect what this one left, the old file stays as
         *        it was. Refused like a local Save as (TargetExists, NotAFile, ReadOnly), without the session
         *        (NotConnected), and for a file a watch or another document claims (WriteFailed with why). A save of
         *        the document on its way is told Stopped. A failed save moves the document back to its old file.
         */
        void saveAs(
            Ids::DocumentId const& id,
            Paths::RemotePath const& path,
            std::string bytes,
            ExistingFile existing,
            OnSavedAs onSaved
        );

        /**
         * @brief Reads the document's file again, saves keep expecting the old state until adoptReload().
         */
        void reload(Ids::DocumentId const& id, OnReloaded onReloaded);

        /**
         * @brief Makes the file as the reload named @p revision read it what saves expect.
         *
         * @return False for an unknown document, or when a later reload or a save came in between.
         */
        bool adoptReload(Ids::DocumentId const& id, std::string const& revision);

        /**
         * @brief Whether @p id is a remote document, which this store answers for.
         */
        bool contains(Ids::DocumentId const& id) const;

        /**
         * @brief Forgets the document, its saves on their way are told Stopped and still go.
         *
         * @return False for an unknown document.
         */
        bool close(Ids::DocumentId const& id);

        /**
         * @brief Closes every document, for a frontend that loads anew.
         */
        void reset();

        /**
         * @brief The session @p sessionId ended: its documents refuse saves.
         */
        void unbindSession(Ids::SessionId const& sessionId);

        /**
         * @brief Binds the document to the session @p sessionId, a reconnect's: registers it with that session's
         *        tracker with the state it last knew, without reading the file, so a change made on the server
         *        meanwhile shows as a conflict at the next save. Refused for an unknown document (UnknownDocument);
         *        while a save of it through a live session, or the last save of a closed document to its file there,
         *        is on its way (StillSaving); without the session (NotConnected); and for a file a watch or another
         *        document claims there (Overlaps). A document refused while its own save goes stays bound, any other
         *        refused one is unbound.
         */
        std::expected<void, OpenError> rebind(Ids::DocumentId const& id, Ids::SessionId const& sessionId);

        /**
         * @brief What a save of a document replaces and expects there.
         */
        struct SaveTarget
        {
            Paths::RemotePath path;
            /** @brief Nothing for a document saved unchecked. */
            std::optional<FileTracking::ExpectedDestination> expected;
            /** @brief The backup the document was restored from, while it is there. */
            std::optional<Ids::DocumentBackupId> backup;
        };

        /**
         * @brief Nothing for an unknown document.
         */
        std::optional<SaveTarget> saveTargetOf(Ids::DocumentId const& id) const;

        /**
         * @brief Opens a document of a backup's bytes under a new id, bound to the session @p sessionId: registers it
         *        with that session's tracker expecting what the backup expected, without reading the file, like a
         *        rebind. Refused without the session (NotConnected), while a save goes to the file (StillSaving), for a
         *        file a watch or another document claims, and while a document of the same backup is open (Overlaps).
         */
        std::expected<Ids::DocumentId, OpenError> adoptBackup(
            Ids::SessionId const& sessionId,
            Paths::RemotePath const& path,
            std::optional<FileTracking::ExpectedDestination> expected,
            Ids::DocumentBackupId const& backup
        );

        /**
         * @brief The document holds @p backup from now on, the newer copy of its text.
         */
        void replaceBackup(Ids::DocumentId const& id, Ids::DocumentBackupId const& backup);

        /**
         * @brief The backup is gone: the document that was restored from it, if any, no longer refers to it.
         */
        void forgetBackup(Ids::DocumentBackupId const& backup);

        /**
         * @brief A file as an open or a reload examined and read it.
         */
        struct RemoteRead;

      private:
        struct Opening;

        /** @brief A reload not adopted yet, with the state of the file it read. */
        struct PendingReload
        {
            std::string revision;
            FileTracking::ExpectedDestination state;
        };

        struct Entry
        {
            std::optional<Ids::SessionId> sessionId;
            Paths::RemotePath path;
            /** @brief What the server had after the last save or read, nothing for a document saved unchecked. */
            std::optional<FileTracking::ExpectedDestination> expected;
            std::optional<SharedData::DocumentReadOnlyReason> readOnly{};
            std::optional<PendingReload> pendingReload{};
            /** @brief The saves on their way, by their number from the tracker. */
            std::map<std::uint64_t, OnSaved> saves{};
            /** @brief The backup the document was restored from, removed after its next save. */
            std::optional<Ids::DocumentBackupId> backup{};
        };

        /**
         * @brief Posts @p function with the result of a file system operation to the strand, while this lives.
         */
        template <typename ResultT, typename FunctionT>
        auto onStrand(FunctionT function);

        /**
         * @brief Reads @p path on the processing thread of the side's file system, then calls @p then with this and
         *        the outcome on the strand.
         */
        template <typename FunctionT>
        void readRemote(RemoteSide const& side, Paths::RemotePath path, std::uintmax_t sizeLimit, FunctionT then);

        /** @brief Where a Save as goes, from a look at its path on the server. */
        struct SaveAsTarget
        {
            Paths::RemotePath path;
            std::optional<FileTracking::ExpectedDestination> expected;
        };

        /** @brief The file a document saved to before a Save as, which a failed one moves it back to. */
        struct FormerFile
        {
            Paths::RemotePath path;
            std::optional<FileTracking::ExpectedDestination> expected;
        };

        void moveAndSave(
            Ids::DocumentId const& id,
            SaveAsTarget target,
            std::shared_ptr<std::string const> content,
            OnSavedAs onSaved
        );
        /**
         * @brief Moves the document back to @p former after a failed Save as, unbound when its session refuses it.
         * @return Why its session refused it, then.
         */
        std::expected<void, std::string> moveBack(Ids::DocumentId const& id, FormerFile former);
        /**
         * @brief Moves the document back to @p former and answers @p onSaved with @p error, and with why its session
         *        refused it back where it did.
         */
        void moveBackAfter(Ids::DocumentId const& id, FormerFile former, SaveError error, OnSavedAs const& onSaved);
        void waitForSaves(std::shared_ptr<Opening> opening);
        void read(std::shared_ptr<Opening> opening);
        void finishOpen(std::shared_ptr<Opening> opening, RemoteRead read);

        std::expected<void, std::string>
        registerWith(Ids::DocumentId const& id, Entry& entry, FileTracking::Tracker& tracker);
        /**
         * @brief Tells the saves of @p entry on their way Stopped, nobody hears of them otherwise.
         */
        static void stopSaves(Entry& entry);
        void onSave(Ids::DocumentId const& id, FileTracking::DocumentSave const& save);
        std::optional<RemoteSide> sideOf(Entry const& entry) const;

        boost::asio::strand<boost::asio::any_io_executor> strand_;
        std::uintmax_t sizeLimit_;
        FindRemoteSide findSide_;
        OnSaveProgress onSaveProgress_;
        std::chrono::milliseconds savingWait_;
        std::unordered_map<Ids::DocumentId, Entry, Ids::IdHash> entries_{};
    };
}
