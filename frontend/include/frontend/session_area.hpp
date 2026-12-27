#pragma once

#include <frontend/local_session.hpp>
#include <frontend/session_snapshot.hpp>
#include <frontend/toolbar.hpp>
#include <frontend/dialog/input_dialog.hpp>
#include <frontend/dialog/confirm_dialog.hpp>
#include <frontend/dialog/save_progress_dialog.hpp>
#include <frontend/documents/unsaved_sequence.hpp>
#include <frontend/dialog/file_property_dialog.hpp>
#include <frontend/dialog/archive_transfer_dialog.hpp>
#include <frontend/dialog/snippet_import_dialog.hpp>
#include <frontend/dialog/snippet_presets_dialog.hpp>
#include <persistence/state_holder.hpp>
#include <ids/ids.hpp>
#include <shared_data/error_or_success.hpp>
#include <shared_data/file_operations/operations_at_close.hpp>

#include <nui/frontend/element_renderer.hpp>
#include <roar/detail/pimpl_special_functions.hpp>

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class SessionArea
{
  public:
    SessionArea(
        Persistence::StateHolder* stateHolder,
        FrontendEvents* events,
        InputDialog* newItemAskDialog,
        ConfirmDialog* confirmDialog,
        FilePropertyDialog* filePropertyDialog,
        ArchiveTransferDialog* archiveTransferDialog,
        SnippetImportDialog* snippetImportDialog,
        SnippetPresetsDialog* snippetPresetsDialog,
        Toolbar* toolbar,
        CommandStoreClient* commandStoreClient,
        Documents::DocumentStore* documentStore
    );
    ROAR_PIMPL_SPECIAL_FUNCTIONS(SessionArea);

    Nui::ElementRenderer operator()();

    /**
     * @brief Opens a session of the settings.
     *
     * @param userIndex The index of the user to log in as, 0 for the default user of the server.
     * @param onOpened Called once the session opened or failed to open, also when no session has that name.
     */
    void addSession(
        std::string const& name,
        std::size_t userIndex = 0u,
        std::function<void(bool success, std::string const& info)> onOpened = {}
    );
    /**
     * @brief Connects to a server that is not in the settings.
     *
     * @param inheritables The inheritable option groups the session is based on.
     */
    void addDirectConnectSession(
        Persistence::SshSessionOptions const& sshOptions,
        Persistence::InheritableReferences const& inheritables
    );
    void registerRpc();
    /**
     * @brief The user closes the session at @p tabId: asks about its unsaved documents one at a time, then removes
     *        it with all its documents. Cancel and a failing save keep the session and every document. Does nothing
     *        while it asks already or the session shuts down.
     */
    void requestClose(int tabId);
    /**
     * @brief Asks about the unsaved documents of the session at @p tabId but @p kept, whose local copies were kept,
     *        then removes it. A save that cannot reach its server asks to keep a local copy.
     */
    void askBeforeSessionEnd(int tabId, std::vector<Ids::DocumentId> kept);
    /**
     * @brief Asks whether @p id, whose save could not reach its server, is kept in a local backup before the session
     *        at @p tabId ends. Keep goes on with the session's other documents, Back to the App keeps the session.
     */
    void askToKeepLocalCopyAtSessionEnd(int tabId, Ids::DocumentId const& id, std::vector<Ids::DocumentId> kept);
    /**
     * @brief The app is about to close: asks about the unsaved documents of every session one at a time, session by
     *        session, like requestClose(), without waiting for the saves Save starts. Then the save progress dialog
     *        waits for every save under way, and the documents edited meanwhile are asked about again. @p onAnswered
     *        runs once every document is answered and no save is under way, at once without any. Cancel, a failing
     *        save and Back to the App keep the app open; Quit Without Waiting runs @p onAnswered. Another request
     *        draws the eye to the question or the dialog on screen. A session close whose question is on screen keeps
     *        the request from asking; one that waits for its save is taken over and keeps its session.
     */
    void requestAppClose(std::function<void()> onAnswered);
    void removeSession(int tabId);
    void setSelected(int tabId);
    /**
     * @brief The user closes the session shown, like requestClose().
     */
    void removeActiveSession();

    LocalSession* getActiveSession();
    /**
     * @brief Whether a session is selected, whose layout can be saved.
     */
    Nui::Observed<bool> const& hasActiveSession() const;
    /**
     * @brief The session whose file explorer has the side with that id, nullptr without one.
     */
    LocalSession* getSessionBySide(NuiFileExplorer::SideId const& side);

  private:
    std::optional<std::size_t> findSessionIndexByTabId(int tabId) const;
    /**
     * @brief The unsaved documents session by session, those of sessions that shut down left out, then those whose
     *        session is gone.
     */
    std::vector<Ids::DocumentId> unsavedDocumentsBySession() const;
    /**
     * @brief Whether the save of the document @p id is under way.
     */
    bool isSaving(Ids::DocumentId const& id) const;
    /**
     * @brief Whether the save or the reload of the document @p id is under way.
     */
    bool isBusy(Ids::DocumentId const& id) const;
    /**
     * @brief The documents whose save is under way, in the order they were opened.
     */
    std::vector<Ids::DocumentId> savingDocuments() const;
    /**
     * @brief The documents whose save or reload is under way, in the order they were opened.
     */
    std::vector<Ids::DocumentId> busyDocuments() const;
    /**
     * @brief The next step of the app's close: asks about unsaved documents not answered and not being saved or
     *        reloaded, then once about the operations still queued or running, waits for the saves and reloads under
     *        way, else ends it.
     */
    void continueAppClose();
    /**
     * @brief Asks the backend which operations are queued or running, the document saves left out, and asks
     *        whether the app's close aborts them. Goes on with the close at once without any.
     */
    void askAboutOperations();
    /**
     * @brief Asks whether the app's close aborts the operations of @p answer, the backend's
     *        "SessionManager::operationsAtClose" reply.
     */
    void showOperationsQuestion(SharedData::ErrorOrSuccess<SharedData::OperationsAtClose> const& answer);
    /**
     * @brief Aborts the operations of every queue for the app's close, showing it in the save progress dialog, then
     *        goes on with it.
     * @param keepPartialFiles The transfers keep their partial files.
     */
    void abortOperations(bool keepPartialFiles);
    /**
     * @brief The tab title of the session connected as @p sessionId, a stand-in for one that is gone.
     */
    std::string sessionTitle(Ids::SessionId const& sessionId) const;
    /**
     * @brief Ends the app's close with its onAnswered: the app ends.
     */
    void endAppClose();
    /**
     * @brief Asks about @p unsaved for the app's close, then goes on with it.
     */
    void askForAppClose(std::vector<Ids::DocumentId> unsaved);
    /**
     * @brief The app's close hears that the save of @p id progressed or was answered, or its reload was answered. A
     *        failed save or a refused reload stops the close.
     */
    void followAppCloseSave(Ids::DocumentId const& id);
    /**
     * @brief Shows the save progress dialog for @p busy, the documents being saved or reloaded, unless it is open.
     * @param abortingOperations It also says that the operations are being aborted, see
     *        SaveProgressDialog::abortingDone().
     */
    void showSaveProgress(std::vector<Ids::DocumentId> const& busy, bool abortingOperations = false);
    /**
     * @brief Asks whether the app quits without waiting for the saves under way, naming their documents.
     */
    void askQuitWithoutWaiting();
    /**
     * @brief Asks whether the documents whose saves could not reach their servers are kept in local backups before
     *        the app quits, naming them. Back to the App stops the close and shows the first.
     */
    void askToKeepLocalCopies();
    /**
     * @brief Keeps local backups of @p documents, then calls @p onKept. A copy that cannot be kept stops the close,
     *        shows its document and says why.
     */
    void keepLocalCopies(std::vector<Ids::DocumentId> const& documents, std::function<void()> onKept);
    /**
     * @brief Says that the local copy of @p id could not be kept, and why.
     */
    void showKeepFailure(Ids::DocumentId const& id, std::string const& error);
    /**
     * @brief Ends the app's close without closing the app: the saves go on.
     */
    void stopAppClose();
    /**
     * @brief Asks about the documents of @p params one at a time with the store and the confirm dialog, bringing each
     *        one's session and tab to the front. onAnswered and onStopped must be set; they and onQuestion do nothing
     *        once the session area is gone, stillAsking is false then.
     */
    void askAboutUnsaved(Documents::UnsavedSequenceParams params);
    /**
     * @brief Brings the session tab of the document @p id and its document tab to the front.
     */
    void showDocument(Ids::DocumentId const& id);
    /**
     * @brief The tab to show once the session at @p index is gone: the first tab, else the nearest session after it,
     *        else the nearest before it. Sessions that are being removed themselves are passed over.
     *
     * @return Nothing when no other session stays.
     */
    std::optional<int> tabShownWithout(std::size_t index) const;
    void updateHasActiveSession();

    /**
     * @brief The connection of @p session is gone: a LocalSession takes its place, with everything it showed.
     */
    void onConnectionLost(LocalSession const* session);

    /**
     * @brief Lets the session at @p index hand over to the one @p makeNext makes, in the same place.
     */
    void replaceSession(
        std::size_t index,
        std::function<std::unique_ptr<LocalSession>(SessionSnapshot snapshot)> const& makeNext
    );

    /**
     * @brief Takes the session at @p index off the page. It stays alive until destroyRetired().
     */
    void retireSession(std::size_t index);

    /**
     * @brief Destroys the retired @p session, once nothing of it runs any more.
     */
    void destroyRetired(LocalSession const* session);

    /**
     * @brief Tries to reach the server of the lost session at @p tabId again, for the @p attempt th time.
     */
    void reconnectAtTabId(int tabId, int attempt);

    /// Starts the per-second countdown tick + schedules the next retry's
    /// reconnectAtTabId call after the appropriate exponential backoff.
    void scheduleReconnectRetry(int tabId);

    /// Clears any pending retry timer/countdown for @p tabId.
    void cancelReconnectTimers(int tabId);

    /// User-triggered "Now": drops the scheduled retry timer and fires the
    /// next attempt synchronously so the backoff countdown doesn't waste
    /// the user's time when they already know the network is back.
    void fireReconnectRetryNow(int tabId);

    /// User-triggered Cancel on the in-session reconnect overlay.  Destroys
    /// any in-flight ProtoSession, clears retry timers and the per-tab
    /// ReconnectState, then flips the session's reconnect dialog back to its
    /// idle [Reconnect] state so the user can re-initiate when ready.
    void abortReconnectCycle(int tabId);

    /// Fires when a candidate ProtoSession's transport open has succeeded.
    /// The lost session at @p tabId hands over to a Session with that connection.
    void onProtoReady(int tabId);

    /// Fires when a candidate ProtoSession's open has failed.  Drops the
    /// proto and arms the next backoff via scheduleReconnectRetry.
    void onProtoFailed(int tabId, std::string const& info);

    /**
     * @brief The parameters of a session of this area, with the callbacks into it.
     */
    LocalSession::Params makeSessionParams(
        Persistence::SessionOptions engineOptions,
        Persistence::UiOptions uiOptions,
        std::string displayName,
        std::optional<std::string> layoutName,
        bool visible,
        int tabId,
        std::optional<SessionSnapshot> resumeFromSnapshot
    );

    struct Implementation;
    std::unique_ptr<Implementation> impl_;
};