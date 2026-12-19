#pragma once

#include <frontend/documents/document_origin.hpp>
#include <frontend/documents/monaco_model.hpp>
#include <frontend/documents/raw_text_model.hpp>
#include <frontend/documents/save_failure.hpp>
#include <frontend/test_injections.hpp>
#include <ids/ids.hpp>
#include <paths/local_path.hpp>
#include <persistence/state/editor_options.hpp>
#include <shared_data/documents/document_backup.hpp>
#include <shared_data/documents/document_failures.hpp>
#include <text_document/detect.hpp>
#include <text_document/hex_view.hpp>
#include <text_document/open_documents.hpp>
#include <utility/lifetime_token.hpp>

#include <nui/event_system/observed_value.hpp>
#include <nui/frontend/rpc_client.hpp>
#include <nui/frontend/val.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Documents
{
    enum class SaveState
    {
        Idle,
        Saving,
        Failed,
        /** @brief The file changed elsewhere since it was opened, reloaded or last saved. */
        Conflict,
        /** @brief The answer Reload to a conflict is under way. Saves are refused meanwhile. */
        Reloading
    };

    /**
     * @brief What the last save left to answer, the banner that takes the header's place.
     */
    enum class SaveProblem
    {
        None,
        Failed,
        Conflict
    };

    /**
     * @brief What a save checks before it writes: Unchanged refuses a file changed elsewhere (a Conflict), Overwrite
     *        writes over such changes.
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

    /**
     * @brief Whether the saves of a remote document can reach its server.
     */
    enum class Connection
    {
        Connected,
        /** @brief Its session lost the connection and tries to get it back. */
        Reconnecting,
        /** @brief Its session lost the connection and does not try to get it back. */
        NotConnected,
        /** @brief Its session is connected, but the backend does not save it through it yet, see Document::refusal. */
        Refused
    };

    /**
     * @brief How far the upload of a remote document's save is.
     */
    struct SaveProgress
    {
        std::uint64_t bytesSent{0u};
        std::uint64_t bytesTotal{0u};
    };

    /**
     * @brief A document open in the editor. Sessions only show it, it belongs to the store.
     */
    /**
     * @return Whether a backup of @p backup belongs to @p server and a session to it may open it.
     */
    bool isBackupOf(SharedData::DocumentBackupServer const& backup, RemoteServer const& server);

    /**
     * @brief The local backup a document was restored from.
     */
    struct RestoredBackup
    {
        Ids::DocumentBackupId id;
        /** @brief When it was kept, seconds since the Unix epoch. */
        std::uint64_t keptAt{0};
    };

    struct Document
    {
        Ids::DocumentId id;
        Origin origin;
        /** @brief The tab id of the session slot it was opened from. */
        int owner{0};
        /**
         * @brief What detect() found at the last open or reload. The mode shown is the model's: a Raw text document
         *        stays in Raw text when its file reloads as Text.
         */
        TextDocument::Detection detection{};
        /**
         * @brief The mode the document is shown in: its model's, Text or Raw text, or Hex, which shows the bytes of
         *        that model or of the file when there is none.
         */
        Nui::Observed<TextDocument::DocumentMode> mode{TextDocument::DocumentMode::Text};
        /** @brief Saves start the file with a UTF-8 byte order mark, which the text leaves out. */
        Nui::Observed<bool> byteOrderMark{false};
        /** @brief Whether the file as last opened or saved starts with one. */
        bool savedByteOrderMark{false};
        /**
         * @brief In Text mode the ending of every line of the text, undo included.
         *        In Raw text the ending of new lines.
         */
        Nui::Observed<TextDocument::LineEnding> lineEnding{TextDocument::LineEnding::Lf};
        /** @brief Counts the moves of the document to another file by Save as, for views that show its file. */
        Nui::Observed<std::uint64_t> moves{0u};
        /** @brief The Monaco id of the language the text is shown in. */
        Nui::Observed<std::string> language{};
        /** @brief The bytes as last opened or saved. */
        std::string savedBytes{};
        /** @brief Why it is read-only, nothing when it is editable. */
        std::optional<SharedData::DocumentReadOnlyReason> readOnly{};
        /**
         * @brief Its saves replace the file without checking for changes made elsewhere: the server cannot tell
         *        (FTP without MLST and SIZE, a file type it does not tell).
         */
        bool unchecked{false};
        /** @brief Whether its saves reach the server, always Connected for a local document. */
        Nui::Observed<Connection> connection{Connection::Connected};
        /** @brief Why the backend did not bind it to its session's server, while Refused. */
        std::optional<SharedData::DocumentOpenFailure> refusal{};
        Nui::Observed<bool> dirty{false};
        /** @brief The backup it was restored from, until it is saved: unsaved until then. */
        Nui::Observed<std::optional<RestoredBackup>> restoredFrom{};
        Nui::Observed<SaveState> saveState{SaveState::Idle};
        /**
         * @brief The problem saveState names, if any. Changes only when that does, for views that swap their header
         *        for a banner and keep it while a save goes from Idle to Saving and back.
         */
        Nui::Observed<SaveProblem> saveProblem{SaveProblem::None};
        /** @brief How far the upload of the save under way is, nothing before its first progress and after it. */
        Nui::Observed<std::optional<SaveProgress>> saveProgress{};
        /** @brief Why the last save failed, while saveState is Failed, Conflict or Reloading. */
        SaveFailure lastSaveFailure{};
        /** @brief A save succeeded a moment ago, at savedAt. */
        Nui::Observed<bool> justSaved{false};
        /** @brief When the last successful save was answered. */
        std::chrono::system_clock::time_point savedAt{};
        /** @brief Counts the successful saves, so the end of a save's moment leaves a later save's alone. */
        std::uint64_t savesShown{0u};
        /** @brief How many saves got an answer, for tests to wait on one whose answer looks like the state before. */
        TEST_ONLY(Nui::Observed<std::size_t> answeredSaves{0u};)
        /** @brief The text of a document in Text mode. */
        std::unique_ptr<MonacoModel> model{};
        /** @brief The text of a document in Raw text. */
        std::unique_ptr<RawTextModel> rawText{};
        /** @brief In Raw text the line ending counts, the escapes and the lone CRs before an empty line. */
        Nui::Observed<RawTextFacts> rawTextFacts{};
        /**
         * @brief Counts the changes of a Raw text document's lines, after its endings followed them, for views that
         *        show them. Monaco's own change events can come before that.
         */
        Nui::Observed<std::uint64_t> rawTextChanges{0u};
        /**
         * @brief The bytes Hex shows of an editable document with a model: its text's when Hex was chosen or reloaded.
         */
        std::string hexBytes{};
        /** @brief Counts the changes of the bytes Hex shows, for views that show them. */
        Nui::Observed<std::uint64_t> hexBytesChanges{0u};
        /** @brief The offset of the byte under the cursor of Hex, kept while the document is open. */
        Nui::Observed<std::size_t> hexCursor{0u};
        /**
         * @brief Where the selection of Hex started, nothing without one. It holds the bytes from here to the
         *        cursor, both included.
         */
        Nui::Observed<std::optional<std::size_t>> hexAnchor{};
    };

    /**
     * @brief The bytes Hex shows of @p document, its file's when it has no model or is read-only.
     */
    std::string_view hexBytesOf(Document const& document);

    /**
     * @brief The bytes Hex selects of @p document, nothing without a selection.
     */
    std::optional<TextDocument::HexRange> hexSelectionOf(Document const& document);

    /**
     * @brief The Monaco model of the document's text, in Text or in Raw text, nothing for a document without one.
     */
    MonacoModel* monacoModelOf(Document& document);
    MonacoModel const* monacoModelOf(Document const& document);

    struct OpenFailure
    {
        /** @brief Empty when the request itself failed. */
        std::optional<SharedData::DocumentOpenFailure> failure{};
        std::string message{};
        /** @brief The file's size, for TooLarge. */
        std::uintmax_t size{0u};
    };

    /**
     * @brief The documents open in the editor, outside the sessions, with the backend's DocumentStore behind them.
     *        Every way out that could lose unsaved text asks openDocuments().
     */
    class DocumentStore
    {
      public:
        DocumentStore();
        ~DocumentStore() = default;
        DocumentStore(DocumentStore const&) = delete;
        DocumentStore& operator=(DocumentStore const&) = delete;
        DocumentStore(DocumentStore&&) = delete;
        DocumentStore& operator=(DocumentStore&&) = delete;

        /**
         * @brief Makes the backend forget the documents of a frontend that loaded before this one.
         */
        void reset();

        /**
         * @brief Opens the local file at @p path for the session slot @p owner, in the mode its bytes call for.
         * @param sizeLimit A lower size limit than the editor options' for this open, in bytes.
         */
        void openLocal(
            Paths::LocalPath const& path,
            int owner,
            std::optional<std::uint64_t> sizeLimit,
            std::function<void(std::expected<Ids::DocumentId, OpenFailure>)> onOpened
        );

        /**
         * @brief Opens the file at @p origin's path on its session's server for the session slot @p owner, like
         *        openLocal(). The origin's savedTo is what the backend resolved.
         */
        void openRemote(
            RemoteOrigin origin,
            int owner,
            std::optional<std::uint64_t> sizeLimit,
            std::function<void(std::expected<Ids::DocumentId, OpenFailure>)> onOpened
        );

        /**
         * @brief Saves the text of the document, in Text or in Raw text. Its saveState follows the save.
         */
        void save(
            Ids::DocumentId const& id,
            std::function<void(std::expected<void, SaveFailure>)> onSaved,
            SaveCheck check = SaveCheck::Unchanged
        );

        /**
         * @brief Saves the text of the document to the file of @p target and makes that its file: its origin, its
         *        moves and, while it is plain text, its language follow. The old file stays as it was. A failure
         *        leaves the document and its saveState as they were. @p target is on the document's side, a remote
         *        one on the server of its session.
         */
        void saveAs(
            Ids::DocumentId const& id,
            Origin target,
            ExistingFile existing,
            std::function<void(std::expected<void, SaveFailure>)> onSaved
        );

        /**
         * @brief Whether the last save of the remote document @p id failed because its server could not be reached:
         *        no session, the session's end stopped it, or the connection broke.
         */
        bool lostItsServer(Ids::DocumentId const& id) const;

        /**
         * @brief Keeps the text of the remote document @p id in a local backup, see "DocumentBackups::keep".
         *        @p onKept gets the error's text when it failed.
         */
        void keepLocalCopy(Ids::DocumentId const& id, std::function<void(std::expected<void, std::string>)> onKept);

        /**
         * @brief Calls @p onSaveChanged with the document whose save progressed or was answered, or whose reload was
         *        answered, until followSaves({}). One follower at a time, a later one replaces the earlier.
         */
        void followSaves(std::function<void(Ids::DocumentId const&)> onSaveChanged);

        /**
         * @brief Calls @p onIdle once no save or reload of the document is under way: at once when none is, else when
         *        it is answered or the document closes.
         */
        void whenIdle(Ids::DocumentId const& id, std::function<void()> onIdle);

        /**
         * @brief Answers a save conflict by replacing the text with the file's, which the next save checks against,
         *        and drops the edits and their undo history. Refused without a conflict. A document in Text whose file
         *        is no longer Text is refused with NotText; Raw text takes any file. A refused reload keeps the text
         *        and the conflict.
         */
        void reload(Ids::DocumentId const& id, std::function<void(std::expected<void, OpenFailure>)> onReloaded);

        /**
         * @brief In Text gives every line of the text @p lineEnding, as a step of its undo history. In Raw text makes
         *        it the ending of new lines. Refused for read-only documents.
         */
        void setLineEnding(Ids::DocumentId const& id, TextDocument::LineEnding lineEnding);

        /**
         * @brief Whether the document can be shown in @p mode now, another than its own: Text in Raw text while that
         *        holds no escapes and its new lines do not end in a lone CR, Raw text in Text, Hex unless the line
         *        endings are lost. From Hex the mode of the model, another one as from that mode; a document without a
         *        model only in Raw text. None while a save or a reload is under way.
         */
        bool canSwitchMode(Ids::DocumentId const& id, TextDocument::DocumentMode mode) const;

        /**
         * @brief Shows the document in @p mode, where canSwitchMode allows it. Hex keeps the model as it is, and so
         *        does going back from it. Between Text and Raw text the document gets a new model without undo history:
         *        Raw text takes the bytes the text stands for, a document without a model those of the file. Text
         *        gives every line the ending of new lines; it is also the way out of lost line endings. The document
         *        is unsaved when its bytes then differ from the saved ones. Editors showing the old model show none
         *        after it.
         */
        void switchMode(Ids::DocumentId const& id, TextDocument::DocumentMode mode);

        /**
         * @brief Puts the cursor of Hex on the byte at @p offset, at most on the last one, and ends a selection.
         */
        void setHexCursor(Ids::DocumentId const& id, std::size_t offset);

        /**
         * @brief Selects the bytes from @p anchor to @p cursor in Hex, both included and kept on the bytes, with the
         *        cursor at @p cursor.
         */
        void selectHexBytes(Ids::DocumentId const& id, std::size_t anchor, std::size_t cursor);

        /**
         * @brief Makes saves start the file with a byte order mark, or not. Refused for read-only documents.
         */
        void setByteOrderMark(Ids::DocumentId const& id, bool byteOrderMark);

        /**
         * @brief Shows the text in the language with the Monaco id @p language. Read-only documents too: it changes
         *        no bytes.
         */
        void setLanguage(Ids::DocumentId const& id, std::string const& language);

        /**
         * @brief Closes the document here and in the backend, unsaved changes included.
         */
        void close(Ids::DocumentId const& id);

        /**
         * @brief Closes every document of the session slot @p owner, also those whose open is still under way.
         */
        void closeDocumentsOf(int owner);

        /**
         * @brief The session slot @p owner lost its connection, or tries to get it back: its remote documents show
         *        @p connection. The backend refuses their saves until rebind() binds them again.
         */
        void setConnection(int owner, Connection connection);

        /**
         * @brief The session slot @p owner is connected through the backend session @p sessionId to @p server: its
         *        remote documents of that server save through it from now on, expecting what they last knew of their
         *        files. One being saved follows once its save is answered, one the backend refuses tries again with
         *        its next save. Documents of another server show NotConnected.
         */
        void rebind(int owner, Ids::SessionId const& sessionId, RemoteServer const& server);

        /**
         * @brief Opens the local backups of @p server as unsaved documents of the session slot @p owner, through the
         *        backend session @p sessionId. Each backup once per run of the app, a refused one tries again at the
         *        next call. @p onRestored hears of each document restored.
         */
        void restoreBackups(
            int owner,
            Ids::SessionId const& sessionId,
            RemoteServer const& server,
            std::function<void(Ids::DocumentId const&)> onRestored
        );

        /**
         * @brief Opens the local backup @p backup of @p server as an unsaved document of the session slot @p owner,
         *        through the backend session @p sessionId.
         */
        void openBackup(
            int owner,
            Ids::SessionId const& sessionId,
            RemoteServer const& server,
            SharedData::DocumentBackup const& backup,
            std::function<void(std::expected<Ids::DocumentId, OpenFailure>)> onOpened
        );

        /**
         * @return The open document restored from @p backupId and not saved since, if any.
         */
        std::optional<Ids::DocumentId> documentOfBackup(Ids::DocumentBackupId const& backupId) const;

        /**
         * @return The local backups as the backend listed them last, oldest first.
         */
        Nui::Observed<std::vector<SharedData::DocumentBackup>>& backups();

        /**
         * @brief Lists the local backups again into backups().
         */
        void refreshBackups();

        /**
         * @brief Deletes the local backup @p backupId. @p onRemoved hears the error, nothing once it is gone.
         */
        void removeBackup(
            Ids::DocumentBackupId const& backupId,
            std::function<void(std::optional<std::string> const& error)> onRemoved
        );

        /**
         * @return Nothing for an unknown document.
         */
        Document const* find(Ids::DocumentId const& id) const;

        /**
         * @brief Whether a document other than @p id has the file of @p origin open, in any session.
         */
        bool othersHold(Ids::DocumentId const& id, Origin const& origin) const;

        TextDocument::OpenDocuments const& openDocuments() const;

        /**
         * @brief Takes the editor settings; the views of the documents follow them when they changed.
         */
        void editorOptions(Persistence::EditorOptions const& options);

        /**
         * @return The editor settings, see editorOptions(Persistence::EditorOptions const&).
         */
        Nui::Observed<Persistence::EditorOptions>& editorOptions();

        /** @brief How many documents the store holds, for tests to see a document leave it. */
        TEST_ONLY(Nui::Observed<std::size_t> const& documentCount() const;)

      private:
        /**
         * @brief The backend session a session slot is connected through, and the server it reaches.
         */
        struct SlotBinding
        {
            Ids::SessionId sessionId;
            RemoteServer server{};
        };

        Document* mutableDocument(Ids::DocumentId const& id);

        /**
         * @brief Binds a remote document to the session its slot is connected through, unless it is bound to it or
         *        is being saved or bound.
         */
        void rebindDocument(Document& document);
        /**
         * @brief A failed Save as whose session refused the document back on its old file, for @p reason: it shows
         *        as held on the server and binds again with its next save.
         */
        void showUnbound(Document& document, std::string const& reason);
        /**
         * @brief Binds a document whose save held its rebind back, once the save is answered.
         */
        void rebindAfterSave(Document& document);
        static void showConnection(Document& document, Connection connection);

        /**
         * @brief Follows the text and the byte order mark: dirty when either differs from what was last saved.
         */
        void updateDirty(Document& document);

        /**
         * @brief Shows a successful save for a moment.
         */
        void showSaved(Document& document);

        /**
         * @brief Makes the file of @p target the document's after its Save as wrote @p bytes of model @p version.
         */
        void takeSaveAs(Document& document, Origin target, std::string bytes, bool byteOrderMark, int version);

        /**
         * @brief Puts the file of a successful reload reply into the document and makes the backend check saves
         *        against it, or why it cannot.
         */
        std::expected<void, OpenFailure> takeReload(Document& document, Nui::val const& reply);

        /**
         * @brief Gives @p document the model its detected mode calls for.
         */
        void createModel(Document& document);

        /**
         * @brief Gives @p document a Text model of @p text, in its language and line ending.
         */
        void makeTextModel(Document& document, std::string const& text);

        /**
         * @brief Gives @p document a Raw text model of the escaped text @p split, in its language, with its line
         *        ending for new lines.
         */
        void makeRawTextModel(Document& document, TextDocument::SplitText split);

        /**
         * @brief What the model of @p document calls when its dirty state flips.
         */
        std::function<void(bool)> dirtyFollower(Document& document);

        /**
         * @brief Shows that the line endings of a Raw text document were lost, as a failed save: none can succeed.
         */
        void showLinesLost(Document& document);

        /**
         * @brief The bytes the document's text stands for, nothing when it has none or its line endings are lost.
         */
        std::optional<std::string> bytesOf(Document const& document) const;

        void restoreBackup(
            int owner,
            Ids::SessionId const& sessionId,
            RemoteServer const& server,
            SharedData::DocumentBackup const& backup,
            std::function<void(std::expected<Ids::DocumentId, OpenFailure>)> onDone
        );

        /**
         * @brief Adds the document of a successful open reply, or why it cannot be added.
         */
        std::expected<Ids::DocumentId, OpenFailure> add(Nui::val const& reply, Origin origin, int owner);

        /**
         * @brief Sends the open request @p method with @p parameters, its reply adds the document of @p origin.
         */
        void requestOpen(
            char const* method,
            Nui::val parameters,
            Origin origin,
            int owner,
            std::function<void(std::expected<Ids::DocumentId, OpenFailure>)> onOpened
        );

        std::unordered_map<Ids::DocumentId, std::unique_ptr<Document>, Ids::IdHash> documents_{};
        TextDocument::OpenDocuments openDocuments_{};
        /** @brief The session slot of each open request without a reply yet, by request number. */
        std::unordered_map<std::uint64_t, int> pendingOpens_{};
        std::uint64_t nextOpen_{0u};
        /** @brief The session each session slot is connected through, none while it is not, by slot. */
        std::unordered_map<int, SlotBinding> bindings_{};
        Nui::Observed<std::vector<SharedData::DocumentBackup>> backups_{};
        Nui::Observed<Persistence::EditorOptions> editorOptions_{};
        /** @brief The backups restored in this run of the app, or being restored, by id. */
        std::unordered_set<std::string> restoredBackups_{};
        /** @brief The documents whose rebind has no reply yet. */
        std::unordered_set<Ids::DocumentId, Ids::IdHash> rebinding_{};
        TEST_ONLY(Nui::Observed<std::size_t> documentCount_{0u};)
        /**
         * @brief Calls the follower of saves, see followSaves(), with @p id.
         */
        void tellSaveFollower(Ids::DocumentId const& id);

        /**
         * @brief Calls the waiters of the document, see whenIdle(), unless a save or a reload of it is under way.
         */
        void tellIdle(Ids::DocumentId const& id);

        /** @brief See followSaves(). */
        std::function<void(Ids::DocumentId const&)> saveFollower_{};
        /** @brief See whenIdle(), by document. */
        std::unordered_map<Ids::DocumentId, std::vector<std::function<void()>>, Ids::IdHash> idleWaiters_{};
        /** @brief Takes the backend's progress of saves, see Document::saveProgress. */
        Nui::RpcClient::AutoUnregister saveProgressUnregister_{};
        Utility::LifetimeToken lifetime_{};
    };
}
