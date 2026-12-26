#include <frontend/session_area.hpp>
#include <frontend/test_injections.hpp>
#include <frontend/close_tab_shortcut.hpp>
#include <frontend/session.hpp>
#include <frontend/dialog/localized_button_labels.hpp>
#include <frontend/documents/document_origin.hpp>
#include <frontend/documents/document_store.hpp>
#include <frontend/documents/unsaved_sequence.hpp>
#include <frontend/classes.hpp>
#include <frontend/state_holder_with_dialog.hpp>
#include <frontend/proto_session.hpp>
#include <log/log.hpp>
#include <events/app_event_context.hpp>
#include <utility/lifetime_token.hpp>
#include <utility/enum_string_convert.hpp>
#include <shared_data/error_or_success.hpp>
#include <shared_data/file_operations/operations_at_close.hpp>
#include <shared_data/file_operations/partial_files_on_cancel.hpp>

#include <script-nui-components/tabs.hpp>

#include <fmt/format.h>
#include <nui/frontend/api/console.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/rpc.hpp>

#include <algorithm>
#include <functional>
#include <list>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <utility/language.hpp>

/**
 * @brief Per-tab retry state for an in-progress reconnect cycle.  Owned by
 *        SessionArea.  The old (visible) Session stays rendered in
 *        impl_->sessions untouched for the duration of the cycle; only the
 *        headless ProtoSession candidate lives here, along with the retry
 *        metadata.
 */
struct ReconnectState
{
    SessionSnapshot snapshot;
    int attempt{1};
    /// Session name (for the loadState fetch path on each retry).
    std::string name;
    /// Snapshot-free engine options — needed to construct each retry proto.
    Persistence::SessionOptions engineOptions;
    Persistence::UiOptions uiOptions;
    /// Cached layoutName so the adopting Session keeps the right saved-layout
    /// id if its snapshot lumino layout is ever cleared.
    std::optional<std::string> layoutName;
    /// The user the session logged in as, kept across the retries.
    std::optional<Session::LoginUser> loginUser;
    /**
     * @brief The options of a direct connect, which is not in the settings and reconnects with the options it was
     * opened with.
     */
    std::optional<Persistence::SessionOptions> directConnectOptions;
    /// setTimeout handle for the pending backoff timer; cleared on cancel /
    /// on retry firing.  Holds Nui::val::undefined() when no retry is pending.
    Nui::val retryTimerHandle{Nui::val::undefined()};
    /// setTimeout handle for the per-second countdown tick.
    Nui::val countdownTimerHandle{Nui::val::undefined()};
    /// In-flight probe.  Replaced on every new attempt; reset to null while
    /// the backoff timer is running.  Never held here while the old Session
    /// is trying to reconnect itself — only SessionArea keeps the proto.
    std::unique_ptr<ProtoSession> candidate;
};

namespace
{
    /**
     * @brief The most reconnect attempts @p options allow, -1 for no limit.
     */
    int maximumReconnectAttemptsOf(Persistence::SessionOptions const& options)
    {
        if (auto const* ssh = std::get_if<Persistence::SshSessionOptions>(&options.engine))
            return ssh->maxReconnectAttempts;
        if (auto const* ftp = std::get_if<Persistence::FtpSessionOptions>(&options.engine))
            return ftp->maxReconnectAttempts;
        return -1;
    }

    /**
     * @brief The longest wait between two reconnect attempts of @p options, in milliseconds.
     */
    int maximumReconnectBackoffOf(Persistence::SessionOptions const& options)
    {
        if (auto const* ssh = std::get_if<Persistence::SshSessionOptions>(&options.engine))
            return ssh->maxReconnectBackoffMs;
        if (auto const* ftp = std::get_if<Persistence::FtpSessionOptions>(&options.engine))
            return ftp->maxReconnectBackoffMs;
        return 16000;
    }

    /**
     * @brief Makes @p user the one the remote session of @p options logs in as.
     */
    void selectLoginUser(Persistence::SessionOptions& options, Session::LoginUser const& user)
    {
        auto* const ssh = std::get_if<Persistence::SshSessionOptions>(&options.engine);
        auto const* const sshUser = std::get_if<Persistence::SshUser>(&user);
        if (ssh && sshUser)
            return ssh->selectUserLike(*sshUser);
        auto* const ftp = std::get_if<Persistence::FtpSessionOptions>(&options.engine);
        auto const* const ftpUser = std::get_if<Persistence::FtpUser>(&user);
        if (ftp && ftpUser)
            ftp->selectUserLike(*ftpUser);
    }

    /**
     * @brief Makes the user at @p userIndex the one the remote session of @p options logs in as.
     */
    void selectLoginUser(Persistence::SessionOptions& options, std::size_t userIndex)
    {
        if (auto* ssh = std::get_if<Persistence::SshSessionOptions>(&options.engine))
            ssh->selectUser(userIndex);
        if (auto* ftp = std::get_if<Persistence::FtpSessionOptions>(&options.engine))
            ftp->selectUser(userIndex);
    }

    /**
     * @brief The index of @p session among @p sessions, nothing when it is not one of them.
     */
    std::optional<std::size_t>
    indexOf(std::vector<std::unique_ptr<Session>> const& sessions, Session const* session)
    {
        const auto position = std::ranges::find_if(
            sessions,
            [session](std::unique_ptr<Session> const& candidate)
            {
                return candidate.get() == session;
            }
        );
        if (position == sessions.end())
            return std::nullopt;
        return static_cast<std::size_t>(std::ranges::distance(sessions.begin(), position));
    }

    /**
     * @brief Whether the reconnect cycle of @p state gives up when its current attempt fails.
     */
    bool isFinalAttempt(ReconnectState const& state)
    {
        const auto maximumAttempts = maximumReconnectAttemptsOf(state.engineOptions);
        return maximumAttempts >= 0 && state.attempt >= maximumAttempts;
    }

    /**
     * @brief The app's close under way, see SessionArea::requestAppClose().
     */
    struct AppCloseState
    {
        /** @brief The documents answered Discard. */
        std::vector<Ids::DocumentId> discarded{};
        /** @brief Whether its questions are on screen, their answers look at the saves again. */
        bool asking{false};
        /** @brief Whether Quit Without Waiting asks, its list follows the saves. */
        bool quitQuestion{false};
        /** @brief Whether the operations still queued or running were aborted, or there were none. */
        bool operationsAnswered{false};
        /** @brief Whether a question of its own is on the confirm dialog: about a document, or the operations. */
        bool questionShown{false};
        /** @brief The documents whose saves could not reach their servers, for Keep a Local Copy and Quit. */
        std::vector<Ids::DocumentId> unreachable{};
        /** @brief Whether Keep a Local Copy and Quit asks. */
        bool keepQuestion{false};
        /** @brief Whether local copies are being kept, the answers on screen do nothing meanwhile. */
        bool keeping{false};
        std::function<void()> onAnswered{};
    };

    /**
     * @brief Whether the confirm dialog shows a question of the app's close @p state, Quit Without Waiting included.
     */
    bool questionOnScreen(AppCloseState const& state)
    {
        return state.questionShown || state.quitQuestion || state.keepQuestion;
    }
}

struct SessionArea::Implementation
{
    Persistence::StateHolder* stateHolder;
    FrontendEvents* events;
    InputDialog* newItemAskDialog;
    ConfirmDialog* confirmDialog;
    FilePropertyDialog* filePropertyDialog;
    ArchiveTransferDialog* archiveTransferDialog;
    SnippetImportDialog* snippetImportDialog;
    SnippetPresetsDialog* snippetPresetsDialog;
    Toolbar* toolbar;
    CommandStoreClient* commandStoreClient;
    Documents::DocumentStore* documentStore;
    Nui::Observed<std::vector<std::unique_ptr<Session>>> sessions;
    /**
     * @brief The sessions that shut down and leave sessions once that is over.
     */
    std::vector<Session const*> leaving{};
    /**
     * @brief The session slots whose close asks about unsaved documents now, by tab id.
     */
    std::unordered_set<int> asking{};
    /**
     * @brief The session closes whose question is on screen, by tab id.
     */
    std::unordered_set<int> questioning{};
    /**
     * @brief The app's close under way, nothing without one.
     */
    std::optional<AppCloseState> appClose{};
    /**
     * @brief Counts the app's closes, so an answer to an earlier one's question does nothing.
     */
    std::uint64_t appCloseRun{0u};
    /** @brief Counts the questions of Keep a Local Copy and Quit, one that was replaced is not answered. */
    std::uint64_t keepQuestionRun{0u};
    SaveProgressDialog saveProgressDialog{"SaveProgressDialog"};

    /**
     * @brief Whether @p session shuts down and leaves sessions once that is over.
     */
    bool isLeaving(Session const* session) const
    {
        return std::ranges::contains(leaving, session);
    }
#ifdef NUI_SFTP_TEST_INJECTIONS
    /**
     * @brief How many sessions were asked for and are not in sessions yet, the settings are loaded first. It starts
     *        with those that open with the start, which count as one until the settings tell which they are.
     */
    Nui::Observed<std::size_t> sessionsOnTheirWay{1u};

    void sessionAskedFor()
    {
        sessionsOnTheirWay = sessionsOnTheirWay.value() + 1u;
        Nui::globalEventContext.executeActiveEventsImmediately();
    }

    /**
     * @brief A session that was asked for is in sessions now, or it will not come.
     */
    void sessionSettled()
    {
        sessionsOnTheirWay = sessionsOnTheirWay.value() - 1u;
        Nui::globalEventContext.executeActiveEventsImmediately();
    }
#endif
    Nui::RpcClient::AutoUnregister dropHandlerUnregister_;
    ScriptNuiComponents::Tabs tabs;
    Nui::Observed<bool> hasActiveSession{false};
    Nui::ListenRemover<decltype(FrontendEvents::onNewSession)> newSessionListener{};

    /// Active reconnect cycles, keyed by outer tabId.  Each cycle preserves
    /// its old Session in impl_->sessions untouched and drives a headless
    /// ProtoSession probe in the background until either the probe succeeds
    /// (swap in) or the user cancels.
    std::unordered_map<int, ReconnectState> reconnectStates;
    Utility::LifetimeToken lifetime{};
    std::optional<CloseTabShortcut> closeTabShortcut{};

    Implementation(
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
    )
        : stateHolder{stateHolder}
        , events{events}
        , newItemAskDialog{newItemAskDialog}
        , confirmDialog{confirmDialog}
        , filePropertyDialog{filePropertyDialog}
        , archiveTransferDialog{archiveTransferDialog}
        , snippetImportDialog{snippetImportDialog}
        , snippetPresetsDialog{snippetPresetsDialog}
        , toolbar{toolbar}
        , commandStoreClient{commandStoreClient}
        , documentStore{documentStore}
        , sessions{}
        , dropHandlerUnregister_{}
        , tabs{}
        , reconnectStates{}
    {}
};

void SessionArea::removeActiveSession()
{
    requestClose(impl_->tabs.selectedId());
}

void SessionArea::requestClose(int tabId)
{
    const auto index = findSessionIndexByTabId(tabId);
    // Once the answers are in, the session shuts down with the documents as they were answered.
    if (impl_->appClose || impl_->asking.contains(tabId) ||
        (index && impl_->isLeaving(impl_->sessions.value()[*index].get())))
        return;
    askBeforeSessionEnd(tabId, {});
}

void SessionArea::askBeforeSessionEnd(int tabId, std::vector<Ids::DocumentId> kept)
{
    auto unsaved = impl_->documentStore->openDocuments().unsavedDocuments(tabId);
    std::erase_if(
        unsaved,
        [&kept](Ids::DocumentId const& id)
        {
            return std::ranges::find(kept, id) != kept.end();
        }
    );
    if (unsaved.empty())
        return removeSession(tabId);
    impl_->asking.insert(tabId);
    auto failedSave = std::make_shared<std::optional<Ids::DocumentId>>();
    askAboutUnsaved({
        .documents = std::move(unsaved),
        // A window's close takes over while it runs: a save ending meanwhile asks nothing, after it the close goes on.
        .stillAsking =
            [this]()
        {
            return !impl_->appClose.has_value();
        },
        .onQuestion =
            [this, tabId](bool shown)
        {
            if (shown)
                impl_->questioning.insert(tabId);
            else
                impl_->questioning.erase(tabId);
        },
        .onAnswered =
            [this, tabId](std::vector<Ids::DocumentId> const&)
        {
            impl_->asking.erase(tabId);
            // The window's close under way decides, the session stays unless the app ends.
            if (impl_->appClose)
                return;
            // The discarded documents go with the session's.
            if (findSessionIndexByTabId(tabId))
                removeSession(tabId);
        },
        .onStopped =
            [this, tabId, failedSave, kept]()
        {
            impl_->asking.erase(tabId);
            if (*failedSave && !impl_->appClose && findSessionIndexByTabId(tabId) &&
                impl_->documentStore->lostItsServer(**failedSave))
                askToKeepLocalCopyAtSessionEnd(tabId, **failedSave, kept);
        },
        .onSaveFailed =
            [failedSave](Ids::DocumentId const& id)
        {
            *failedSave = id;
        },
    });
}

void SessionArea::askToKeepLocalCopyAtSessionEnd(
    int tabId,
    Ids::DocumentId const& id,
    std::vector<Ids::DocumentId> kept
)
{
    auto const* const document = impl_->documentStore->find(id);
    if (document == nullptr)
        return;
    auto buttonLabels = localizedButtonLabels();
    buttonLabels.yes = language->get("documentEditor", "keepLocalCopyAndEndSession");
    buttonLabels.cancel = language->get("documentEditor", "backToTheApp");
    impl_->asking.insert(tabId);
    impl_->confirmDialog->open({
        .styleVariant = ScriptNuiComponents::StyleVariant::Warning,
        .headerText = language->get("documentEditor", "keepLocalCopyHeader"),
        .text = language->get("documentEditor", "keepLocalCopyAtSessionEndText"),
        .buttons = ConfirmDialog::Button::Yes | ConfirmDialog::Button::Cancel,
        .focusButton = ConfirmDialog::Button::Cancel,
        .buttonLabels = std::move(buttonLabels),
        .listItems = {{.text = Documents::originText(document->origin)}},
        .onClose = impl_->lifetime.guarded(
            [this, tabId, id, kept = std::move(kept)](std::optional<ConfirmDialog::Button> button) mutable
            {
                if (button != ConfirmDialog::Button::Yes || impl_->appClose || !findSessionIndexByTabId(tabId))
                {
                    impl_->asking.erase(tabId);
                    return showDocument(id);
                }
                impl_->documentStore->keepLocalCopy(
                    id,
                    impl_->lifetime.guarded(
                        [this, tabId, id, kept = std::move(kept)](std::expected<void, std::string> const& saved) mutable
                        {
                            impl_->asking.erase(tabId);
                            if (!saved)
                            {
                                showDocument(id);
                                return showKeepFailure(id, saved.error());
                            }
                            // The window's close started meanwhile and asks about the session's documents itself.
                            if (impl_->appClose || !findSessionIndexByTabId(tabId))
                                return;
                            kept.push_back(id);
                            askBeforeSessionEnd(tabId, std::move(kept));
                        }
                    )
                );
            }
        ),
    });
}

void SessionArea::requestAppClose(std::function<void()> onAnswered)
{
    // A question on screen, the close's own or a session close's, is answered first.
    const auto closeQuestion = impl_->appClose && questionOnScreen(*impl_->appClose);
    if (impl_->confirmDialog->isOpen() && (closeQuestion || !impl_->questioning.empty()))
        return impl_->confirmDialog->drawAttention();
    if (impl_->appClose)
        return impl_->saveProgressDialog.drawAttention();
    // Session and tab closes waiting for their saves ask nothing while it runs.
    ++impl_->appCloseRun;
    impl_->appClose = AppCloseState{.onAnswered = std::move(onAnswered)};
    impl_->documentStore->followSaves(impl_->lifetime.guarded(
        [this](Ids::DocumentId const& id)
        {
            followAppCloseSave(id);
        }
    ));
    continueAppClose();
}

bool SessionArea::isSaving(Ids::DocumentId const& id) const
{
    auto const* const document = impl_->documentStore->find(id);
    return document != nullptr && document->saveState.value() == Documents::SaveState::Saving;
}

bool SessionArea::isBusy(Ids::DocumentId const& id) const
{
    auto const* const document = impl_->documentStore->find(id);
    return document != nullptr &&
        (document->saveState.value() == Documents::SaveState::Saving ||
            document->saveState.value() == Documents::SaveState::Reloading);
}

std::vector<Ids::DocumentId> SessionArea::savingDocuments() const
{
    auto saving = impl_->documentStore->openDocuments().documents();
    std::erase_if(
        saving,
        [this](Ids::DocumentId const& id)
        {
            return !isSaving(id);
        }
    );
    return saving;
}

std::vector<Ids::DocumentId> SessionArea::busyDocuments() const
{
    auto busy = impl_->documentStore->openDocuments().documents();
    std::erase_if(
        busy,
        [this](Ids::DocumentId const& id)
        {
            return !isBusy(id);
        }
    );
    return busy;
}

void SessionArea::continueAppClose()
{
    auto& state = *impl_->appClose;
    if (!state.unreachable.empty())
    {
        if (!state.keepQuestion)
            askToKeepLocalCopies();
        return;
    }
    const auto busy = busyDocuments();
    // Documents edited while their save was under way, or opened meanwhile, are asked about before the app ends.
    // Those being saved or reloaded are left out by their state, as the sequence skips them.
    auto unsaved = unsavedDocumentsBySession();
    std::erase_if(
        unsaved,
        [this, &state](Ids::DocumentId const& id)
        {
            return std::ranges::contains(state.discarded, id) || isBusy(id);
        }
    );
    if (!unsaved.empty())
        return askForAppClose(std::move(unsaved));
    if (!state.operationsAnswered)
        return askAboutOperations();
    if (busy.empty())
        return endAppClose();
    showSaveProgress(busy);
    if (!state.quitQuestion)
        return;
    // The changes lost follow the saves, a reload loses none.
    if (savingDocuments().empty())
        return endAppClose();
    askQuitWithoutWaiting();
}

void SessionArea::endAppClose()
{
    auto onAnswered = std::move(impl_->appClose->onAnswered);
    stopAppClose();
    onAnswered();
}

void SessionArea::askAboutOperations()
{
    impl_->appClose->asking = true;
    Nui::RpcClient::callWithBackChannel(
        "SessionManager::operationsAtClose",
        impl_->lifetime.guarded(
            [this, run = impl_->appCloseRun](SharedData::ErrorOrSuccess<SharedData::OperationsAtClose> const& answer)
            {
                if (impl_->appClose && impl_->appCloseRun == run)
                    showOperationsQuestion(answer);
            }
        )
    );
}

std::string SessionArea::sessionTitle(Ids::SessionId const& sessionId) const
{
    for (auto const& session : impl_->sessions.value())
    {
        if (session->remoteSessionId() != sessionId)
            continue;
        if (const auto title = session->tabTitle().lock())
            return title->value();
        return session->name();
    }
    return language->get("sessionArea", "operationsAtCloseClosedSession");
}

void SessionArea::showOperationsQuestion(SharedData::ErrorOrSuccess<SharedData::OperationsAtClose> const& answer)
{
    // The backend always counts, an error here is a coding bug: the close goes on as before 7.5.
    if (!answer)
        Log::error("The operations at close could not be counted: {}", answer.error.value_or(""));
    const auto line = [](std::string const& where, std::uint32_t operations)
    {
        return fmt::format(fmt::runtime(language->get("sessionArea", "operationsAtCloseLine")), where, operations);
    };
    std::vector<ConfirmDialog::OpenOptions::ListElement> running{};
    for (auto const& session : answer.sessions)
        running.push_back({.text = line(sessionTitle(session.sessionId), session.operations)});
    if (answer.local > 0u)
        running.push_back({.text = line(language->get("sessionArea", "operationsAtCloseLocal"), answer.local)});
    if (running.empty())
    {
        impl_->appClose->asking = false;
        impl_->appClose->operationsAnswered = true;
        return continueAppClose();
    }
    Log::info("The app's close asks about the operations of {} queues", running.size());
    auto buttonLabels = localizedButtonLabels();
    buttonLabels.yes = language->get("sessionArea", "abortAll");
    buttonLabels.no = language->get("sessionArea", "abortAllKeepingPartialFiles");
    impl_->confirmDialog->open({
        .styleVariant = ScriptNuiComponents::StyleVariant::Warning,
        .headerText = language->get("sessionArea", "operationsAtCloseHeader"),
        .text = language->get("sessionArea", "operationsAtCloseText"),
        .buttons = ConfirmDialog::Button::Yes | ConfirmDialog::Button::No | ConfirmDialog::Button::Cancel,
        .focusButton = ConfirmDialog::Button::Cancel,
        .buttonLabels = std::move(buttonLabels),
        .listItems = std::move(running),
        .onClose = impl_->lifetime.guarded(
            [this, run = impl_->appCloseRun](std::optional<ConfirmDialog::Button> button)
            {
                if (!impl_->appClose || impl_->appCloseRun != run)
                    return;
                impl_->appClose->questionShown = false;
                if (button == ConfirmDialog::Button::Yes)
                    return abortOperations(false);
                if (button == ConfirmDialog::Button::No)
                    return abortOperations(true);
                stopAppClose();
            }
        ),
    });
    // After open(): the question it replaces says it is answered first.
    impl_->appClose->questionShown = true;
}

void SessionArea::abortOperations(bool keepPartialFiles)
{
    const auto partialFiles =
        keepPartialFiles ? SharedData::PartialFilesOnCancel::Kept : SharedData::PartialFilesOnCancel::Deleted;
    // The backend aborts for at most a few seconds, the save progress shows it with its ways out meanwhile.
    showSaveProgress(busyDocuments(), true);
    Nui::RpcClient::callWithBackChannel(
        "SessionManager::abortOperationsAtClose",
        impl_->lifetime.guarded(
            [this, run = impl_->appCloseRun](Nui::val)
            {
                if (!impl_->appClose || impl_->appCloseRun != run)
                    return;
                impl_->saveProgressDialog.abortingDone();
                impl_->appClose->asking = false;
                impl_->appClose->operationsAnswered = true;
                continueAppClose();
            }
        ),
        Utility::enumToString(partialFiles)
    );
}

void SessionArea::askForAppClose(std::vector<Ids::DocumentId> unsaved)
{
    impl_->saveProgressDialog.close();
    impl_->appClose->asking = true;
    askAboutUnsaved({
        .documents = std::move(unsaved),
        .waitForSaves = false,
        .stillAsking =
            [this, run = impl_->appCloseRun]()
        {
            return impl_->appClose && impl_->appCloseRun == run;
        },
        .onQuestion =
            [this, run = impl_->appCloseRun](bool shown)
        {
            if (impl_->appClose && impl_->appCloseRun == run)
                impl_->appClose->questionShown = shown;
        },
        .onAnswered =
            [this, run = impl_->appCloseRun](std::vector<Ids::DocumentId> const& discarded)
        {
            if (!impl_->appClose || impl_->appCloseRun != run)
                return;
            auto& state = *impl_->appClose;
            state.asking = false;
            state.discarded.insert(state.discarded.end(), discarded.begin(), discarded.end());
            continueAppClose();
        },
        .onStopped =
            [this, run = impl_->appCloseRun]()
        {
            if (impl_->appClose && impl_->appCloseRun == run)
                stopAppClose();
        },
    });
}

void SessionArea::followAppCloseSave(Ids::DocumentId const& id)
{
    if (!impl_->appClose)
        return;
    auto const* const document = impl_->documentStore->find(id);
    if (isSaving(id))
    {
        if (const auto progress = document->saveProgress.value())
            impl_->saveProgressDialog.setProgress(id, progress->bytesSent, progress->bytesTotal);
        return;
    }
    if (isBusy(id))
        return;
    const auto saveState = document == nullptr ? Documents::SaveState::Idle : document->saveState.value();
    // A save that cannot reach its server may be kept locally, once the questions on screen are answered. Any other
    // failure stops the close at once, with its banner.
    if (saveState == Documents::SaveState::Failed && impl_->documentStore->lostItsServer(id))
    {
        auto& state = *impl_->appClose;
        if (!std::ranges::contains(state.unreachable, id))
            state.unreachable.push_back(id);
        if (!state.asking && !state.keeping)
            askToKeepLocalCopies();
        return;
    }
    if (saveState == Documents::SaveState::Failed || saveState == Documents::SaveState::Conflict)
    {
        stopAppClose();
        return showDocument(id);
    }
    impl_->saveProgressDialog.setDone(id);
    // The answers to the questions on screen look at the saves again, so does the end of keeping local copies.
    if (!impl_->appClose->asking && !impl_->appClose->keeping)
        continueAppClose();
}

void SessionArea::showSaveProgress(std::vector<Ids::DocumentId> const& busy, bool abortingOperations)
{
    if (impl_->saveProgressDialog.isOpen())
        return;
    std::vector<SaveProgressDialog::Save> saves{};
    for (auto const& id : busy)
    {
        if (auto const* const document = impl_->documentStore->find(id))
        {
            saves.push_back({
                .id = id,
                .name = Documents::fileNameOf(document->origin),
                .origin = Documents::originText(document->origin),
                .reloading = document->saveState.value() == Documents::SaveState::Reloading,
            });
        }
    }
    // Offered when every save under way goes to a server, a local one has nowhere else to go.
    const auto saving = savingDocuments();
    const auto offerLocalCopy = !saving.empty() &&
        std::ranges::all_of(
            saving,
            [this](Ids::DocumentId const& id)
            {
                auto const* const document = impl_->documentStore->find(id);
                return document != nullptr && Documents::isRemote(document->origin);
            }
        );
    impl_->saveProgressDialog.open(
        std::move(saves),
        abortingOperations,
        offerLocalCopy,
        impl_->lifetime.guarded(
            [this, run = impl_->appCloseRun](SaveProgressDialog::Answer answer)
            {
                if (!impl_->appClose || impl_->appCloseRun != run || impl_->appClose->keeping)
                    return;
                if (answer == SaveProgressDialog::Answer::BackToTheApp)
                    return stopAppClose();
                if (answer == SaveProgressDialog::Answer::KeepLocalCopyAndQuit)
                {
                    return keepLocalCopies(
                        savingDocuments(),
                        [this, run]()
                        {
                            if (impl_->appClose && impl_->appCloseRun == run)
                                endAppClose();
                        }
                    );
                }
                // Only reloads left: quitting loses no changes, nothing to ask.
                if (savingDocuments().empty())
                    return endAppClose();
                askQuitWithoutWaiting();
            }
        )
    );
    for (auto const& id : busy)
    {
        auto const* const document = impl_->documentStore->find(id);
        if (document == nullptr)
            continue;
        if (const auto progress = document->saveProgress.value())
            impl_->saveProgressDialog.setProgress(id, progress->bytesSent, progress->bytesTotal);
    }
}

void SessionArea::askQuitWithoutWaiting()
{
    std::vector<ConfirmDialog::OpenOptions::ListElement> lost{};
    for (auto const& id : savingDocuments())
    {
        if (auto const* const document = impl_->documentStore->find(id))
            lost.push_back({.text = Documents::originText(document->origin)});
    }
    auto buttonLabels = localizedButtonLabels();
    buttonLabels.yes = language->get("documentEditor", "quit");
    impl_->confirmDialog->open({
        .styleVariant = ScriptNuiComponents::StyleVariant::Warning,
        .headerText = language->get("documentEditor", "quitWithoutWaitingHeader"),
        .text = language->get("documentEditor", "quitWithoutWaitingText"),
        .buttons = ConfirmDialog::Button::Yes | ConfirmDialog::Button::Cancel,
        .focusButton = ConfirmDialog::Button::Cancel,
        .buttonLabels = std::move(buttonLabels),
        .listItems = std::move(lost),
        .onClose = impl_->lifetime.guarded(
            [this, run = impl_->appCloseRun](std::optional<ConfirmDialog::Button> button)
            {
                if (!impl_->appClose || impl_->appCloseRun != run)
                    return;
                impl_->appClose->quitQuestion = false;
                // Cancel leaves the save progress dialog waiting.
                if (button != ConfirmDialog::Button::Yes)
                    return;
                endAppClose();
            }
        ),
    });
    // After open(): the question it replaces, an earlier list of this one, says it is answered first.
    impl_->appClose->quitQuestion = true;
}

void SessionArea::askToKeepLocalCopies()
{
    auto& state = *impl_->appClose;
    std::vector<ConfirmDialog::OpenOptions::ListElement> unreachable{};
    for (auto const& id : state.unreachable)
    {
        if (auto const* const document = impl_->documentStore->find(id))
            unreachable.push_back({.text = Documents::originText(document->origin)});
    }
    auto buttonLabels = localizedButtonLabels();
    buttonLabels.yes = language->get("documentEditor", "keepLocalCopyAndQuit");
    buttonLabels.cancel = language->get("documentEditor", "backToTheApp");
    // Before open(): the question it replaces, an earlier list of this one, is not answered.
    const auto question = ++impl_->keepQuestionRun;
    impl_->confirmDialog->open({
        .styleVariant = ScriptNuiComponents::StyleVariant::Warning,
        .headerText = language->get("documentEditor", "keepLocalCopyHeader"),
        .text = language->get("documentEditor", "keepLocalCopyText"),
        .buttons = ConfirmDialog::Button::Yes | ConfirmDialog::Button::Cancel,
        .focusButton = ConfirmDialog::Button::Cancel,
        .buttonLabels = std::move(buttonLabels),
        .listItems = std::move(unreachable),
        .onClose = impl_->lifetime.guarded(
            [this, run = impl_->appCloseRun, question](std::optional<ConfirmDialog::Button> button)
            {
                if (!impl_->appClose || impl_->appCloseRun != run || impl_->keepQuestionRun != question)
                    return;
                auto& state = *impl_->appClose;
                state.keepQuestion = false;
                if (button != ConfirmDialog::Button::Yes)
                {
                    const auto first = state.unreachable.front();
                    stopAppClose();
                    return showDocument(first);
                }
                // Saves failing while these are kept join unreachable and are asked about next.
                auto kept = state.unreachable;
                keepLocalCopies(
                    kept,
                    [this, run, kept]()
                    {
                        if (!impl_->appClose || impl_->appCloseRun != run)
                            return;
                        auto& state = *impl_->appClose;
                        // Kept like an answer of Discard: the close asks about them no more.
                        state.discarded.insert(state.discarded.end(), kept.begin(), kept.end());
                        std::erase_if(
                            state.unreachable,
                            [&kept](Ids::DocumentId const& id)
                            {
                                return std::ranges::contains(kept, id);
                            }
                        );
                        continueAppClose();
                    }
                );
            }
        ),
    });
    state.keepQuestion = true;
}

void SessionArea::keepLocalCopies(std::vector<Ids::DocumentId> const& documents, std::function<void()> onKept)
{
    if (documents.empty())
        return onKept();
    impl_->appClose->keeping = true;
    struct Keeping
    {
        std::size_t remaining;
        bool failed{false};
        std::function<void()> onKept;
    };
    auto keeping = std::make_shared<Keeping>(Keeping{.remaining = documents.size(), .onKept = std::move(onKept)});
    for (auto const& id : documents)
    {
        impl_->documentStore->keepLocalCopy(
            id,
            impl_->lifetime.guarded(
                [this, id, keeping, run = impl_->appCloseRun](std::expected<void, std::string> const& kept)
                {
                    if (keeping->failed || !impl_->appClose || impl_->appCloseRun != run)
                        return;
                    if (!kept)
                    {
                        keeping->failed = true;
                        stopAppClose();
                        showDocument(id);
                        return showKeepFailure(id, kept.error());
                    }
                    if (--keeping->remaining > 0u)
                        return;
                    impl_->appClose->keeping = false;
                    keeping->onKept();
                }
            )
        );
    }
}

void SessionArea::showKeepFailure(Ids::DocumentId const& id, std::string const& error)
{
    auto const* const document = impl_->documentStore->find(id);
    const auto origin = document == nullptr ? std::string{} : Documents::originText(document->origin);
    impl_->confirmDialog->open({
        .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
        .headerText = language->get("documentEditor", "keepLocalCopyFailedHeader"),
        .text = fmt::format(fmt::runtime(language->get("documentEditor", "keepLocalCopyFailedText")), origin, error),
        .buttons = ConfirmDialog::Button::Ok,
        .onClose = [](std::optional<ConfirmDialog::Button>) {},
    });
}

void SessionArea::stopAppClose()
{
    const auto stopped = std::exchange(impl_->appClose, std::nullopt);
    // Its question on screen goes too: one about a document or the operations, or Quit Without Waiting over the
    // dialog. Another confirm opened meanwhile stays.
    if (stopped && questionOnScreen(*stopped))
        impl_->confirmDialog->close();
    impl_->documentStore->followSaves({});
    impl_->saveProgressDialog.close();
}

void SessionArea::askAboutUnsaved(Documents::UnsavedSequenceParams params)
{
    params.store = impl_->documentStore;
    params.confirmDialog = impl_->confirmDialog;
    params.show = impl_->lifetime.guarded(
        [this](Ids::DocumentId const& id)
        {
            showDocument(id);
        }
    );
    if (params.stillAsking)
    {
        params.stillAsking = [alive = impl_->lifetime.watch(), stillAsking = std::move(params.stillAsking)]()
        {
            return !alive.expired() && stillAsking();
        };
    }
    params.onAnswered = impl_->lifetime.guarded(std::move(params.onAnswered));
    params.onStopped = impl_->lifetime.guarded(std::move(params.onStopped));
    if (params.onQuestion)
        params.onQuestion = impl_->lifetime.guarded(std::move(params.onQuestion));
    Documents::askAboutUnsaved(std::move(params));
}

std::vector<Ids::DocumentId> SessionArea::unsavedDocumentsBySession() const
{
    auto const& openDocuments = impl_->documentStore->openDocuments();
    std::vector<Ids::DocumentId> unsaved{};
    for (auto const& session : impl_->sessions.value())
    {
        if (impl_->isLeaving(session.get()))
            continue;
        const auto ofSession = openDocuments.unsavedDocuments(session->tabId());
        unsaved.insert(unsaved.end(), ofSession.begin(), ofSession.end());
    }
    // None today, a session's documents close with it. Asked anyway, so no text is lost without a question.
    for (auto const& id : openDocuments.unsavedDocuments())
    {
        const auto owner = openDocuments.ownerOf(id);
        if (!owner || !findSessionIndexByTabId(*owner))
            unsaved.push_back(id);
    }
    return unsaved;
}

void SessionArea::showDocument(Ids::DocumentId const& id)
{
    const auto owner = impl_->documentStore->openDocuments().ownerOf(id);
    if (!owner)
        return;
    const auto index = findSessionIndexByTabId(*owner);
    if (!index)
        return;
    setSelected(*owner);
    impl_->sessions.value()[*index]->showDocument(id);
}

SessionArea::SessionArea(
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
)
    : impl_{std::make_unique<Implementation>(
          stateHolder,
          events,
          newItemAskDialog,
          confirmDialog,
          filePropertyDialog,
          archiveTransferDialog,
          snippetImportDialog,
          snippetPresetsDialog,
          toolbar,
          commandStoreClient,
          documentStore
      )}
{
    impl_->tabs.onClose(
        [this](int id)
        {
            requestClose(id);
            return false;
        }
    );

    impl_->tabs.onSelect(
        [this](int tabId) -> bool
        {
            Nui::WebApi::Console::log("Tab with id '{}' selected.", tabId);
            setSelected(tabId);
            return false;
        }
    );

    impl_->newSessionListener = Nui::smartListen(
        events->onNewSession,
        [this](NewSessionRequest const& request) -> void
        {
            Log::info("onNewSession Event: Adding session with name '{}'", request.name);
            addSession(request.name, request.userIndex);
        }
    );

    impl_->closeTabShortcut.emplace(
        [this]() -> std::optional<std::string>
        {
            auto const* const session = getActiveSession();
            if (session == nullptr)
                return std::nullopt;
            return session->layoutId();
        }
    );

    loadState(
        *stateHolder,
        impl_->confirmDialog,
        [this](bool success, Persistence::State const& state)
        {
            TEST_ONLY(const auto settled = Nui::ScopeExit{[this]() noexcept { impl_->sessionSettled(); }};)
            if (!success)
                return;

            for (auto const& [name, session] : state.sessions)
            {
                if (session.startupSession)
                    addSession(name);
            }
        }
    );

    registerRpc();
}

ROAR_PIMPL_SPECIAL_FUNCTIONS_IMPL(SessionArea);

void SessionArea::registerRpc()
{
    // TODO:
    // Nui::RpcClient::registerFunction(
    //     "SessionArea::processDied",
    //     [this](Nui::val val)
    //     {
    //         auto const processId = val["id"].as<std::string>();
    //         Log::info("Process with id '{}' terminated.", processId);

    //         std::size_t index = 0;
    //         int tabId = -1;
    //         for (auto const& session : impl_->sessions.value())
    //         {
    //             if (session->getProcessIdIfExecutingEngine().value_or("") == processId)
    //             {
    //                 Log::info("Process with id '{}' found in session '{}'.", processId, session->name());
    //                 tabId = session->tabId();
    //                 break;
    //             }
    //             ++index;
    //         }

    //         if (index < impl_->sessions.value().size())
    //             removeSession(tabId);
    //         else
    //         {
    //             Log::error("Process with id '{}' not found in any session.", processId);
    //         }
    //     }
    // );

    impl_->dropHandlerUnregister_ = Nui::RpcClient::autoRegisterFunction(
        "SessionArea::onFilesDropped",
        [this](Nui::val val)
        {
            const auto json = nlohmann::json::parse(Nui::JSON::stringify(val));
            const auto targetSide = NuiFileExplorer::SideId{json.value("sideId", "")};

            Session* session = getSessionBySide(targetSide);
            if (!session)
            {
                Log::error("Files were dropped on side '{}', which no session has.", targetSide.value());
                return;
            }

            std::optional<std::string> subdir{std::nullopt};
            if (json.contains("subdir"))
                subdir = json["subdir"].get<std::string>();

            session->onDrop(
                targetSide,
                json.value("entries", nlohmann::json::array()).get<std::vector<SharedData::DroppedItem>>(),
                subdir,
                json.value("copy", false) ? NuiFileExplorer::DropAction::Copy : NuiFileExplorer::DropAction::Move
            );
        }
    );
}

void SessionArea::removeSession(int tabId)
{
    const auto indexOpt = findSessionIndexByTabId(tabId);
    if (!indexOpt)
    {
        Log::error("Session index out of bounds: {}", tabId);
        return;
    }
    const auto index = *indexOpt;
    auto* const session = impl_->sessions.value()[index].get();
    if (impl_->isLeaving(session))
        return;

    Log::info("Removing session: {}", session->name());

    if (session->visible())
    {
        if (const auto shown = tabShownWithout(index))
            setSelected(*shown);
    }

    // A reconnect that comes through during the shutdown would replace the session and drop this removal.
    if (impl_->reconnectStates.contains(tabId))
        abortReconnectCycle(tabId);

    // The shutdown takes its time and other sessions may leave meanwhile, so the index is looked up again then.
    impl_->leaving.push_back(session);
    impl_->tabs.modifyTabById(
        tabId,
        [](ScriptNuiComponents::Tabs::Tab* tab)
        {
            if (!tab)
                return;
            tab->title = fmt::format(fmt::runtime(language->get("sessionArea", "closingTab")), tab->title);
            tab->closable = false;
        }
    );
    Nui::globalEventContext.executeActiveEventsImmediately();
    session->shutdown(
        [this, session, tabId]()
        {
            std::erase(impl_->leaving, session);
            if (const auto remaining = indexOf(impl_->sessions.value(), session))
                impl_->sessions.erase(impl_->sessions.begin() + *remaining);
            impl_->documentStore->closeDocumentsOf(tabId);
            impl_->tabs.remove(tabId);
            updateHasActiveSession();
            Nui::globalEventContext.executeActiveEventsImmediately();
        }
    );
}

std::optional<int> SessionArea::tabShownWithout(std::size_t index) const
{
    auto const& sessions = impl_->sessions.value();
    const auto stays = [this, &sessions, index](std::size_t candidate)
    {
        return candidate != index && !impl_->isLeaving(sessions[candidate].get());
    };

    if (const auto first = findSessionIndexByTabId(impl_->tabs.firstTabId()); first && stays(*first))
        return sessions[*first]->tabId();
    for (auto after = index + 1u; after < sessions.size(); ++after)
    {
        if (stays(after))
            return sessions[after]->tabId();
    }
    for (auto before = index; before > 0u; --before)
    {
        if (stays(before - 1u))
            return sessions[before - 1u]->tabId();
    }
    return std::nullopt;
}

void SessionArea::setSelected(int tabId)
{
    const int previousSelected = impl_->tabs.selectedId();
    auto sync = Nui::ScopeExit{[]() noexcept
        {
            Nui::globalEventContext.sync();
        }};

    if (previousSelected != -1)
    {
        const auto previousSessionIndex = findSessionIndexByTabId(previousSelected);
        if (previousSessionIndex)
            impl_->sessions.value()[*previousSessionIndex]->visible(false);
    }
    impl_->tabs.select(tabId);
    const auto newIndex = findSessionIndexByTabId(tabId);
    if (!newIndex)
    {
        Log::error("Tab with id '{}' not found for selection.", tabId);
        return;
    }
    Log::info("Selected session: {}", *newIndex);
    impl_->sessions.value()[*newIndex]->visible(true);
    updateHasActiveSession();
}

Nui::Observed<bool> const& SessionArea::hasActiveSession() const
{
    return impl_->hasActiveSession;
}

void SessionArea::updateHasActiveSession()
{
    const bool hasSession = getActiveSession() != nullptr;
    if (impl_->hasActiveSession.value() != hasSession)
        impl_->hasActiveSession = hasSession;
}

std::optional<std::size_t> SessionArea::findSessionIndexByTabId(int tabId) const
{
    for (size_t i = 0; i != impl_->sessions.value().size(); ++i)
    {
        if (impl_->sessions.value()[i]->tabId() == tabId)
            return i;
    }
    return std::nullopt;
}

Session::Params SessionArea::makeSessionParams(
    Persistence::SessionOptions engineOptions,
    Persistence::UiOptions uiOptions,
    std::string displayName,
    std::optional<std::string> layoutName,
    bool visible,
    int tabId,
    std::optional<SessionSnapshot> resumeFromSnapshot
)
{
    using namespace std::string_literals;

    Session::Params params;
    params.stateHolder = impl_->stateHolder;
    params.events = impl_->events;
    params.newItemAskDialog = impl_->newItemAskDialog;
    params.confirmDialog = impl_->confirmDialog;
    params.filePropertyDialog = impl_->filePropertyDialog;
    params.archiveTransferDialog = impl_->archiveTransferDialog;
    params.snippetImportDialog = impl_->snippetImportDialog;
    params.snippetPresetsDialog = impl_->snippetPresetsDialog;
    params.commandStoreClient = impl_->commandStoreClient;
    params.documentStore = impl_->documentStore;
    params.sessionOptions = std::move(engineOptions);
    params.uiOptions = std::move(uiOptions);
    params.initialName = std::move(displayName);
    params.layoutName = std::move(layoutName);
    params.visible = visible;
    params.tabId = tabId;
    params.resumeFromSnapshot = std::move(resumeFromSnapshot);

    params.closeSelf = [this](Session const* ptr) {
        removeSession(ptr->tabId());
    };
    params.requestClose = [this](Session const* ptr)
    {
        requestClose(ptr->tabId());
    };
    params.mayAsk = [this]()
    {
        return !impl_->appClose.has_value();
    };
    params.disambiguateTitle = [this](Session const* ptr, std::string const& desiredTitle) -> std::string {
        std::string disambiguatedTitle = desiredTitle;
        int suffix = 1;
        bool titleExists = false;

        do
        {
            titleExists = false;
            for (auto const& session : impl_->sessions.value())
            {
                if (auto tabTitle = session->tabTitle().lock();
                    tabTitle && tabTitle->value() == disambiguatedTitle)
                {
                    titleExists = true;
                    disambiguatedTitle = desiredTitle + " ("s + std::to_string(suffix) + ")"s;
                    ++suffix;
                    break;
                }
            }
        } while (titleExists);

        impl_->tabs.modifyTabById(
            ptr->tabId(),
            [&disambiguatedTitle](ScriptNuiComponents::Tabs::Tab* tab) {
                if (!tab)
                {
                    Log::error("Tab not found for modifying title.");
                    return;
                }
                tab->title = disambiguatedTitle;
            }
        );
        return disambiguatedTitle;
    };

    params.requestReconnect = [this](Session const* ptr, SessionSnapshot snapshot) {
        replaceAtTabId(ptr->tabId(), std::move(snapshot), /*attempt=*/1);
    };
    // Adoption succeeded — no SessionArea-level wrap-up left here (the swap
    // in replaceAtTabId already cleared the retry state).  Kept as a hook
    // for any future telemetry.
    params.onReconnectSucceeded = [](Session const* /*ptr*/) {};
    // ProtoSession carries the actual "open failed" signal now, so the old
    // Session-driven failure callback is unused.  Left empty rather than
    // removed from Params to keep the wiring surface stable for the local-
    // shell / executing path that still uses the fresh Session ctor.
    params.onReconnectFailed = [](Session const* /*ptr*/) {};
    params.onReconnectCancel = [this](Session const* ptr) {
        abortReconnectCycle(ptr->tabId());
    };
    params.onReconnectNow = [this](Session const* ptr) {
        fireReconnectRetryNow(ptr->tabId());
    };

    return params;
}

void SessionArea::addSession(
    std::string const& name,
    std::size_t userIndex,
    std::function<void(bool success, std::string const& info)> onOpened
)
{
    TEST_ONLY(impl_->sessionAskedFor();)
    loadState(
        *impl_->stateHolder,
        impl_->confirmDialog,
        [this, name, userIndex, onOpened = std::move(onOpened)](bool success, Persistence::State const& state)
        {
            TEST_ONLY(const auto settled = Nui::ScopeExit{[this]() noexcept { impl_->sessionSettled(); }};)
            if (!success)
            {
                Log::error("Failed to load state while adding session '{}'", name);
                if (onOpened)
                    onOpened(false, "Failed to load the settings");
                return;
            }

            auto iter = state.sessions.find(name);
            if (iter == end(state.sessions))
            {
                Log::error("No engine found for name: {}", name);
                if (onOpened)
                    onOpened(false, fmt::format("No session named '{}'", name));
                return;
            }

            auto [engineKey, engine] = *iter;
            selectLoginUser(engine, userIndex);

            const auto tabId = impl_->tabs.add(name, true);
            Log::info("Adding session: {} with layout {}. Tab ID: {}", name, impl_->toolbar->selectedLayout(), tabId);

            auto params = makeSessionParams(
                std::move(engine),
                state.uiOptions,
                name,
                impl_->toolbar->selectedLayout(),
                impl_->sessions.size() == 0,
                tabId,
                std::nullopt
            );
            params.onOpened = onOpened;
            impl_->sessions.emplace_back(std::make_unique<Session>(std::move(params)));

            setSelected(tabId);
        },
        language->get("sessionArea", "cannotAddSession")
    );
}

void SessionArea::addDirectConnectSession(
    Persistence::SshSessionOptions const& sshOptions,
    Persistence::InheritableReferences const& inheritables
)
{
    using namespace std::string_literals;

    loadState(
        *impl_->stateHolder,
        impl_->confirmDialog,
        [this, sshOptions, inheritables](bool success, Persistence::State const& state)
        {
            if (!success)
            {
                Log::error("Failed to load state while adding direct connect session");
                return;
            }

            Persistence::SessionOptions engine =
                Persistence::SessionOptions::create(std::nullopt, Persistence::TerminalEngineType::ssh);
            auto& engineSsh = std::get<Persistence::SshSessionOptions>(engine.engine);
            engineSsh.host = sshOptions.host;
            engineSsh.port = sshOptions.port;
            engineSsh.users = sshOptions.users;
            engineSsh.openSftpByDefault = sshOptions.openSftpByDefault;
            engineSsh.remoteFavorites = sshOptions.remoteFavorites;

            inheritables.applyTo(engine);
            state.resolveReferencesOf(engine);

            std::string displayName = engineSsh.host;
            if (const auto user = engineSsh.loginUser().name)
                displayName = *user + "@" + displayName;
            if (engineSsh.port)
                displayName += ":" + std::to_string(*engineSsh.port);

            const auto tabId = impl_->tabs.add(displayName, true);
            Log::info(
                "Adding direct connect session: {} with layout {}. Tab ID: {}",
                displayName,
                impl_->toolbar->selectedLayout(),
                tabId
            );

            auto params = makeSessionParams(
                std::move(engine),
                state.uiOptions,
                displayName,
                impl_->toolbar->selectedLayout(),
                impl_->sessions.size() == 0,
                tabId,
                std::nullopt
            );
            params.isDirectConnect = true;
            impl_->sessions.emplace_back(std::make_unique<Session>(std::move(params)));

            setSelected(tabId);
        },
        language->get("sessionArea", "cannotAddDirectConnectSession")
    );
}

void SessionArea::replaceAtTabId(int tabId, SessionSnapshot snapshot, int attempt)
{
    Log::info("SessionArea::replaceAtTabId: tabId={}, attempt={}", tabId, attempt);

    const auto sessionIdx = findSessionIndexByTabId(tabId);
    if (!sessionIdx)
    {
        Log::error("replaceAtTabId: tabId {} not found", tabId);
        return;
    }

    auto* oldSession = impl_->sessions.value()[*sessionIdx].get();
    if (impl_->isLeaving(oldSession))
    {
        Log::info("replaceAtTabId: the session at tabId {} is being removed, it is not reconnected", tabId);
        return;
    }
    const std::string name = oldSession->name();

    // First-attempt bookkeeping: stash the snapshot / per-tab retry state
    // and flip the old Session's overlay into its in-progress UI.  The old
    // Session stays rendered — only the ProtoSession probe is headless, and
    // the user sees the retry attempt counter + countdown + [Now] + [Cancel]
    // sitting on top of the lost-connection overlay they already had.
    auto [stateIter, inserted] = impl_->reconnectStates.try_emplace(tabId);
    auto& reconnectState = stateIter->second;
    reconnectState.attempt = attempt;
    if (inserted)
    {
        reconnectState.name = name;
        reconnectState.layoutName = impl_->toolbar->selectedLayout();
        reconnectState.loginUser = oldSession->loginUser();
        if (!oldSession->persistenceName())
            reconnectState.directConnectOptions = oldSession->engineOptions();
        reconnectState.snapshot = std::move(snapshot);
        oldSession->startReconnectUi();
    }
    else
    {
        // Later attempt — caller's snapshot is redundant with the stored one.
        (void)snapshot;
    }
    oldSession->setReconnectUiAttempt(attempt);
    oldSession->setReconnectUiCountdown(0);

    // Resolve the *current* engine + ui options from the state cache each
    // attempt so recent settings edits take effect (same "new tabs pick up
    // the latest settings" semantics the user asked for earlier).
    loadState(
        *impl_->stateHolder,
        impl_->confirmDialog,
        [this, tabId](bool success, Persistence::State const& state) {
            if (!success)
            {
                Log::error("replaceAtTabId: state load failed");
                abortReconnectCycle(tabId);
                return;
            }

            auto rcIter = impl_->reconnectStates.find(tabId);
            if (rcIter == impl_->reconnectStates.end())
                return; // Cancelled between loadState call and callback.
            auto& reconnectState = rcIter->second;

            if (reconnectState.directConnectOptions)
            {
                reconnectState.engineOptions = *reconnectState.directConnectOptions;
            }
            else
            {
                auto sessionIter = state.sessions.find(reconnectState.name);
                if (sessionIter == state.sessions.end())
                {
                    Log::error(
                        "replaceAtTabId: session '{}' no longer exists in settings — aborting reconnect",
                        reconnectState.name
                    );
                    abortReconnectCycle(tabId);
                    return;
                }
                reconnectState.engineOptions = sessionIter->second;
            }
            if (reconnectState.loginUser)
                selectLoginUser(reconnectState.engineOptions, *reconnectState.loginUser);
            reconnectState.uiOptions = state.uiOptions;

            // Build the ProtoSession, hook it up, start it.  The proto
            // carries a COPY of the snapshot so the stored one remains
            // available for subsequent retries; only onProtoReady's adopt
            // path drains the stored snapshot (via takeResumeSnapshot on
            // the proto, which got that copy).
            ProtoSession::Params protoParams;
            protoParams.sessionOptions = reconnectState.engineOptions;
            protoParams.uiOptions = reconnectState.uiOptions;
            protoParams.resumeFromSnapshot = reconnectState.snapshot;
            protoParams.onReady = [this, tabId](ProtoSession*) {
                onProtoReady(tabId);
            };
            protoParams.onFailed = [this, tabId](ProtoSession*, std::string const& info) {
                onProtoFailed(tabId, info);
            };
            // The next attempt would ask for the password again: the session stays lost until the user reconnects.
            protoParams.onLoginCancelled = [this, tabId](ProtoSession*) {
                abortReconnectCycle(tabId);
            };
            // A failure that is retried shows in the lost-connection overlay, the last one also as a toast.
            protoParams.failureToast = isFinalAttempt(reconnectState) ? Log::Toast::Show : Log::Toast::Skip;
            reconnectState.candidate = std::make_unique<ProtoSession>(std::move(protoParams));
            reconnectState.candidate->start();
        },
        language->get("sessionArea", "cannotReconnectSession")
    );
}

void SessionArea::onProtoReady(int tabId)
{
    Log::info("SessionArea::onProtoReady: tabId={}", tabId);

    auto rcIter = impl_->reconnectStates.find(tabId);
    if (rcIter == impl_->reconnectStates.end())
    {
        Log::warn("onProtoReady: no reconnect state for tabId {} — dropping proto", tabId);
        return;
    }
    auto& reconnectState = rcIter->second;
    auto proto = std::move(reconnectState.candidate);
    if (!proto)
    {
        Log::error("onProtoReady: candidate slot empty for tabId {}", tabId);
        return;
    }

    cancelReconnectTimers(tabId);

    const auto sessionIdx = findSessionIndexByTabId(tabId);
    if (!sessionIdx)
    {
        Log::error("onProtoReady: tabId {} vanished mid-swap", tabId);
        impl_->reconnectStates.erase(tabId);
        return;
    }

    const bool wasVisible = (impl_->tabs.selectedId() == tabId);

    // Evict local-shell channels from the OLD Session's aux engine right
    // before swap — the processes survive as backend-only state for the
    // new Session to adopt, while the old Session's frontend wrappers are
    // cleared in the same breath.  This is the destructive step we
    // deliberately kept out of Session::reconnect so that cancelling a
    // cycle leaves local shells untouched.
    reconnectState.snapshot.ejectedLocalShells =
        impl_->sessions.value()[*sessionIdx]->ejectLocalShellsForHandoff();
    // Their answers would go to the session that is replaced.
    impl_->sessions.value()[*sessionIdx]->closeFileExplorerQuestions();
    // The local sides stayed usable while the session was lost.
    reconnectState.snapshot.fileExplorer = impl_->sessions.value()[*sessionIdx]->captureFileExplorer();
    reconnectState.snapshot.operationQueue = impl_->sessions.value()[*sessionIdx]->captureOperations();

    // Hold a shared_ptr to the dying Session so its async shutdown drain
    // can outlive the local scope.  Remove it from the vector via the
    // Observed's erase (NOT value().erase) so Nui sees the modification
    // and unmounts the old Session's DOM — otherwise the lost-connection
    // overlay renders on top of the new Session and looks "stuck".
    auto draining =
        std::shared_ptr<Session>(std::move(impl_->sessions.value()[*sessionIdx]));
    impl_->sessions.erase(impl_->sessions.begin() + *sessionIdx);

    const auto name = reconnectState.name;
    const auto layoutName = reconnectState.layoutName;
    const bool isDirectConnect = reconnectState.directConnectOptions.has_value();
    // Move the enriched snapshot into a Params field so the new Session
    // sees the ejected shells via its adoption path.  The adoption ctor's
    // code path honours Params.resumeFromSnapshot when non-empty.
    auto enrichedSnapshot = std::move(reconnectState.snapshot);

    // Drop the retry state now so any stray timer callbacks bail out early.
    impl_->reconnectStates.erase(tabId);

    auto params = makeSessionParams(
        /*engineOptions=*/{},
        /*uiOptions=*/{},
        name,
        layoutName,
        wasVisible,
        tabId,
        std::move(enrichedSnapshot)
    );
    params.isDirectConnect = isDirectConnect;
    impl_->sessions.emplace_back(std::make_unique<Session>(std::move(params), std::move(proto)));
    if (wasVisible)
        setSelected(tabId);

    // Shut the old Session down after the swap.  Its snapshot has already
    // been handed off via the proto, so it owns nothing the new Session
    // depends on — the drain just walks DOM teardown and backend RPC
    // cleanup.  The lambda keeps it alive until shutdown completes.
    draining->shutdown([draining]() {
        Log::info("Preserved old Session drained after successful reconnect");
    });
}

void SessionArea::onProtoFailed(int tabId, std::string const& info)
{
    Log::warn("SessionArea::onProtoFailed: tabId={} info={}", tabId, info);
    auto rcIter = impl_->reconnectStates.find(tabId);
    if (rcIter == impl_->reconnectStates.end())
        return;
    rcIter->second.candidate.reset();
    scheduleReconnectRetry(tabId);
}

void SessionArea::abortReconnectCycle(int tabId)
{
    Log::info("SessionArea::abortReconnectCycle: tabId={}", tabId);
    cancelReconnectTimers(tabId);
    // Drop the proto before erasing the state; otherwise its destructor-
    // triggered FSM teardown could fire onFailed into a stale state.
    if (auto rcIter = impl_->reconnectStates.find(tabId); rcIter != impl_->reconnectStates.end())
        rcIter->second.candidate.reset();
    impl_->reconnectStates.erase(tabId);

    // Flip the old (preserved) Session's overlay back to its idle
    // [Reconnect] affordance.  The session itself is untouched — user can
    // re-click Reconnect to start another cycle.
    const auto sessionIdx = findSessionIndexByTabId(tabId);
    if (sessionIdx)
        impl_->sessions.value()[*sessionIdx]->stopReconnectUi();
}

void SessionArea::scheduleReconnectRetry(int tabId)
{
    auto rcIter = impl_->reconnectStates.find(tabId);
    if (rcIter == impl_->reconnectStates.end())
    {
        Log::warn("scheduleReconnectRetry: no reconnect state for tabId {}", tabId);
        return;
    }
    auto& reconnectState = rcIter->second;

    // Cap attempts against the session's max setting.
    if (isFinalAttempt(reconnectState))
    {
        Log::warn(
            "scheduleReconnectRetry: reached max attempts ({}) for tabId {}, giving up",
            maximumReconnectAttemptsOf(reconnectState.engineOptions),
            tabId
        );
        abortReconnectCycle(tabId);
        return;
    }

    const int maxBackoffMs = maximumReconnectBackoffOf(reconnectState.engineOptions);

    // Exponential backoff: 1s → 2s → 4s → 8s → 16s (capped at maxBackoffMs).
    const int clampedAttempt = std::min(reconnectState.attempt, 30); // prevent shift overflow
    const int delayMs = std::min(1000 << (clampedAttempt - 1), maxBackoffMs);
    const int initialSeconds = std::max(1, delayMs / 1000);

    // Drive the per-session overlay's attempt + countdown observables.
    const auto sessionIdx = findSessionIndexByTabId(tabId);
    if (sessionIdx)
    {
        auto& oldSession = impl_->sessions.value()[*sessionIdx];
        oldSession->setReconnectUiAttempt(reconnectState.attempt + 1);
        oldSession->setReconnectUiCountdown(initialSeconds);
    }

    // Tick the countdown once per second.  Stored as an opaque setTimeout
    // handle so cancelReconnectTimers can clear it on user Cancel or success.
    auto tick = std::make_shared<std::function<void()>>();
    *tick = [this, tabId, tick, remaining = std::make_shared<int>(initialSeconds)]() mutable {
        auto rc = impl_->reconnectStates.find(tabId);
        if (rc == impl_->reconnectStates.end())
            return;
        (*remaining) -= 1;
        const auto sessionIdx = findSessionIndexByTabId(tabId);
        if (!sessionIdx)
            return;
        auto& sess = impl_->sessions.value()[*sessionIdx];
        if (*remaining <= 0)
        {
            sess->setReconnectUiCountdown(0);
            return;
        }
        sess->setReconnectUiCountdown(*remaining);
        rc->second.countdownTimerHandle = Nui::val::global("setTimeout")(
            Nui::bind(*tick), Nui::val{1000}
        );
    };
    reconnectState.countdownTimerHandle = Nui::val::global("setTimeout")(
        Nui::bind(*tick), Nui::val{1000}
    );

    // Schedule the actual retry firing after the full backoff.
    reconnectState.retryTimerHandle = Nui::val::global("setTimeout")(
        Nui::bind([this, tabId]() {
            auto rc = impl_->reconnectStates.find(tabId);
            if (rc == impl_->reconnectStates.end())
                return;
            const int nextAttempt = rc->second.attempt + 1;
            rc->second.retryTimerHandle = Nui::val::undefined();
            if (!rc->second.countdownTimerHandle.isUndefined())
            {
                Nui::val::global("clearTimeout")(rc->second.countdownTimerHandle);
                rc->second.countdownTimerHandle = Nui::val::undefined();
            }
            auto snapshotCopy = rc->second.snapshot;
            replaceAtTabId(tabId, std::move(snapshotCopy), nextAttempt);
        }),
        Nui::val{delayMs}
    );
}

void SessionArea::fireReconnectRetryNow(int tabId)
{
    auto rcIter = impl_->reconnectStates.find(tabId);
    if (rcIter == impl_->reconnectStates.end())
    {
        Log::warn("fireReconnectRetryNow: no reconnect state for tabId {}", tabId);
        return;
    }

    cancelReconnectTimers(tabId);

    const int nextAttempt = rcIter->second.attempt + 1;
    auto snapshotCopy = rcIter->second.snapshot;
    replaceAtTabId(tabId, std::move(snapshotCopy), nextAttempt);
}

void SessionArea::cancelReconnectTimers(int tabId)
{
    auto rc = impl_->reconnectStates.find(tabId);
    if (rc == impl_->reconnectStates.end())
        return;
    if (!rc->second.retryTimerHandle.isUndefined())
    {
        Nui::val::global("clearTimeout")(rc->second.retryTimerHandle);
        rc->second.retryTimerHandle = Nui::val::undefined();
    }
    if (!rc->second.countdownTimerHandle.isUndefined())
    {
        Nui::val::global("clearTimeout")(rc->second.countdownTimerHandle);
        rc->second.countdownTimerHandle = Nui::val::undefined();
    }
}

Session* SessionArea::getActiveSession()
{
    const auto selected = impl_->tabs.selectedId();
    if (selected == -1)
        return nullptr;

    for (auto const& session : impl_->sessions.value())
    {
        if (session->tabId() == selected)
            return session.get();
    }
    return nullptr;
}

Session* SessionArea::getSessionBySide(NuiFileExplorer::SideId const& side)
{
    for (auto const& session : impl_->sessions.value())
    {
        if (session->hasSide(side))
            return session.get();
    }
    return nullptr;
}

Nui::ElementRenderer SessionArea::operator()()
{
    using namespace Nui;
    using namespace Nui::Elements;
    using namespace Nui::Attributes;
    using Nui::Elements::div; // because of the global div.

    Log::info("SessionArea::operator()");
    auto onExit = Nui::ScopeExit(
        []() noexcept
        {
            Log::info("SessionArea::operator() complete");
        }
    );

    try
    {
        // clang-format off
        return div{
            TEST_ID("session-area")
            TEST_ATTRIBUTE("sessions-on-their-way", impl_->sessionsOnTheirWay)
            TEST_ATTRIBUTE("documents", impl_->documentStore->documentCount())
            class_ = "session-area"
        }(
            impl_->tabs({
                TEST_ID("session-tabs")
                "data-class"_attr = "session-area-tabs",
            }),
            div{
                style = "position: relative; width: 100%; height: calc(100% - 30px); display: block",
                class_ = "session-area-content"
            }(
                range(impl_->sessions),
                [this](long long i, auto& session) -> Nui::ElementRenderer {
                    Log::info("Rendering session '{}'", session->name());
                    Log::info("Session number {} of {}", i + 1, impl_->sessions.value().size());
                    return (*session)();
                }
            ),
            impl_->saveProgressDialog()
        );
        // clang-format on
    }
    catch (std::exception const& e)
    {
        Log::error("Exception in SessionArea::operator(): {}", e.what());
        return div{}("Error loading session area: "s + e.what());
    }
}