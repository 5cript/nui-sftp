#pragma once

#include <frontend/session.hpp>
#include <frontend/session_snapshot.hpp>
#include <frontend/toolbar.hpp>
#include <frontend/dialog/input_dialog.hpp>
#include <frontend/dialog/confirm_dialog.hpp>
#include <frontend/dialog/file_property_dialog.hpp>
#include <frontend/dialog/archive_transfer_dialog.hpp>
#include <frontend/dialog/snippet_import_dialog.hpp>
#include <frontend/dialog/snippet_presets_dialog.hpp>
#include <persistence/state_holder.hpp>
#include <ids/ids.hpp>

#include <nui/frontend/element_renderer.hpp>
#include <roar/detail/pimpl_special_functions.hpp>

#include <cstddef>
#include <functional>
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
     * @brief The app is about to close: asks about the unsaved documents of every session one at a time, session by
     *        session, like requestClose(). @p onAnswered runs once every one is answered, at once without any. Cancel
     *        and a failing save keep the app open. Does nothing while a close asks already.
     */
    void requestAppClose(std::function<void()> onAnswered);
    void removeSession(int tabId);
    void setSelected(int tabId);
    /**
     * @brief The user closes the session shown, like requestClose().
     */
    void removeActiveSession();

    Session* getActiveSession();
    /**
     * @brief Whether a session is selected, whose layout can be saved.
     */
    Nui::Observed<bool> const& hasActiveSession() const;
    Session* getSessionByLayoutId(std::string const& layoutId);

  private:
    std::optional<std::size_t> findSessionIndexByTabId(int tabId) const;
    /**
     * @brief The unsaved documents session by session, those of sessions that shut down left out, then those whose
     *        session is gone.
     */
    std::vector<Ids::DocumentId> unsavedDocumentsBySession() const;
    /**
     * @brief Asks about the unsaved documents of every session but @p discarded, again until none is left, then calls
     *        @p onAnswered.
     */
    void askForAppClose(std::vector<Ids::DocumentId> discarded, std::function<void()> onAnswered);
    /**
     * @brief Asks about @p documents one at a time, bringing each one's session and tab to the front. The callbacks
     *        do nothing once the session area is gone.
     */
    void askAboutUnsaved(
        std::vector<Ids::DocumentId> documents,
        std::function<void(std::vector<Ids::DocumentId> const& discarded)> onAnswered,
        std::function<void()> onStopped
    );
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
     * @brief Reconnect entry point invoked from a Session's requestReconnect
     *        callback and from the internal retry backoff.  Tears down the
     *        Session currently at @p tabId (if any) and schedules / performs
     *        construction of a fresh Session with the saved snapshot applied.
     *        @p attempt bumps across retries; @p snapshot is preserved in
     *        impl_->reconnectStates and re-used on subsequent failures.
     */
    void replaceAtTabId(int tabId, SessionSnapshot snapshot, int attempt);

    /// Starts the per-second countdown tick + schedules the next retry's
    /// replaceAtTabId call after the appropriate exponential backoff.
    void scheduleReconnectRetry(int tabId);

    /// Clears any pending retry timer/countdown for @p tabId.
    void cancelReconnectTimers(int tabId);

    /// User-triggered "Now": drops the scheduled retry timer and fires the
    /// next attempt synchronously so the backoff countdown doesn't waste
    /// the user's time when they already know the network is back.
    void fireReconnectRetryNow(int tabId);

    /// User-triggered Cancel on the in-session reconnect overlay.  Destroys
    /// any in-flight ProtoSession, clears retry timers and the per-tab
    /// ReconnectState, then flips the old Session's overlay back to its
    /// idle [Reconnect] state so the user can re-initiate when ready.
    void abortReconnectCycle(int tabId);

    /// Fires when a candidate ProtoSession's transport open has succeeded.
    /// Consumes the proto, tears down the preserved old Session at @p tabId,
    /// and inserts a fresh adopting Session in its place.
    void onProtoReady(int tabId);

    /// Fires when a candidate ProtoSession's open has failed.  Drops the
    /// proto and arms the next backoff via scheduleReconnectRetry.
    void onProtoFailed(int tabId, std::string const& info);

    /**
     * @brief Builds a Session::Params ready to instantiate.  Centralises the
     *        closeSelf / disambiguateTitle / requestReconnect / onReconnect*
     *        callback wiring that every Session in this area needs.
     */
    Session::Params makeSessionParams(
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