#include <frontend/session_area.hpp>
#include <frontend/test_injections.hpp>
#include <frontend/close_tab_shortcut.hpp>
#include <frontend/workspace.hpp>
#include <frontend/dialog/localized_button_labels.hpp>
#include <frontend/documents/document_origin.hpp>
#include <frontend/documents/document_store.hpp>
#include <frontend/documents/unsaved_sequence.hpp>
#include <frontend/classes.hpp>
#include <frontend/state_holder_with_dialog.hpp>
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

namespace
{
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
    Workspace::Services services;
    Toolbar* toolbar;
    Nui::Observed<std::vector<std::unique_ptr<Workspace>>> workspaces{};
    /**
     * @brief The workspaces whose tab closed. They go once nothing of them is on the call stack any more.
     */
    std::vector<std::unique_ptr<Workspace>> closed{};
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

#ifdef NUI_SFTP_TEST_INJECTIONS
    /**
     * @brief How many sessions were asked for and are not in workspaces yet, the settings are loaded first. It starts
     *        with those that open with the start, which count as one until the settings tell which they are.
     */
    Nui::Observed<std::size_t> sessionsOnTheirWay{1u};

    void sessionAskedFor()
    {
        sessionsOnTheirWay = sessionsOnTheirWay.value() + 1u;
        Nui::globalEventContext.executeActiveEventsImmediately();
    }

    /**
     * @brief A session that was asked for is in workspaces now, or it will not come.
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

    Utility::LifetimeToken lifetime{};
    std::optional<CloseTabShortcut> closeTabShortcut{};

    Implementation(Workspace::Services services, Toolbar* toolbar)
        : services{services}
        , toolbar{toolbar}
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
        (index && impl_->workspaces.value()[*index]->isClosing()))
        return;
    askBeforeSessionEnd(tabId, {});
}

void SessionArea::askBeforeSessionEnd(int tabId, std::vector<Ids::DocumentId> kept)
{
    auto unsaved = impl_->services.documentStore->openDocuments().unsavedDocuments(tabId);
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
                impl_->services.documentStore->lostItsServer(**failedSave))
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
    auto const* const document = impl_->services.documentStore->find(id);
    if (document == nullptr)
        return;
    auto buttonLabels = localizedButtonLabels();
    buttonLabels.yes = language->get("documentEditor", "keepLocalCopyAndEndSession");
    buttonLabels.cancel = language->get("documentEditor", "backToTheApp");
    impl_->asking.insert(tabId);
    impl_->services.confirmDialog->open({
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
                impl_->services.documentStore->keepLocalCopy(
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
    if (impl_->services.confirmDialog->isOpen() && (closeQuestion || !impl_->questioning.empty()))
        return impl_->services.confirmDialog->drawAttention();
    if (impl_->appClose)
        return impl_->saveProgressDialog.drawAttention();
    // Session and tab closes waiting for their saves ask nothing while it runs.
    ++impl_->appCloseRun;
    impl_->appClose = AppCloseState{.onAnswered = std::move(onAnswered)};
    impl_->services.documentStore->followSaves(impl_->lifetime.guarded(
        [this](Ids::DocumentId const& id)
        {
            followAppCloseSave(id);
        }
    ));
    continueAppClose();
}

bool SessionArea::isSaving(Ids::DocumentId const& id) const
{
    auto const* const document = impl_->services.documentStore->find(id);
    return document != nullptr && document->saveState.value() == Documents::SaveState::Saving;
}

bool SessionArea::isBusy(Ids::DocumentId const& id) const
{
    auto const* const document = impl_->services.documentStore->find(id);
    return document != nullptr &&
        (document->saveState.value() == Documents::SaveState::Saving ||
            document->saveState.value() == Documents::SaveState::Reloading);
}

std::vector<Ids::DocumentId> SessionArea::savingDocuments() const
{
    auto saving = impl_->services.documentStore->openDocuments().documents();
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
    auto busy = impl_->services.documentStore->openDocuments().documents();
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
    for (auto const& workspace : impl_->workspaces.value())
    {
        auto const* const session = workspace->session();
        if (session && session->remoteSessionId() == sessionId)
            return workspace->title().value();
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
    impl_->services.confirmDialog->open({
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
    auto const* const document = impl_->services.documentStore->find(id);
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
    if (saveState == Documents::SaveState::Failed && impl_->services.documentStore->lostItsServer(id))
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
        if (auto const* const document = impl_->services.documentStore->find(id))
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
                auto const* const document = impl_->services.documentStore->find(id);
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
        auto const* const document = impl_->services.documentStore->find(id);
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
        if (auto const* const document = impl_->services.documentStore->find(id))
            lost.push_back({.text = Documents::originText(document->origin)});
    }
    auto buttonLabels = localizedButtonLabels();
    buttonLabels.yes = language->get("documentEditor", "quit");
    impl_->services.confirmDialog->open({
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
        if (auto const* const document = impl_->services.documentStore->find(id))
            unreachable.push_back({.text = Documents::originText(document->origin)});
    }
    auto buttonLabels = localizedButtonLabels();
    buttonLabels.yes = language->get("documentEditor", "keepLocalCopyAndQuit");
    buttonLabels.cancel = language->get("documentEditor", "backToTheApp");
    // Before open(): the question it replaces, an earlier list of this one, is not answered.
    const auto question = ++impl_->keepQuestionRun;
    impl_->services.confirmDialog->open({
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
        impl_->services.documentStore->keepLocalCopy(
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
    auto const* const document = impl_->services.documentStore->find(id);
    const auto origin = document == nullptr ? std::string{} : Documents::originText(document->origin);
    impl_->services.confirmDialog->open({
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
        impl_->services.confirmDialog->close();
    impl_->services.documentStore->followSaves({});
    impl_->saveProgressDialog.close();
}

void SessionArea::askAboutUnsaved(Documents::UnsavedSequenceParams params)
{
    params.store = impl_->services.documentStore;
    params.confirmDialog = impl_->services.confirmDialog;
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
    auto const& openDocuments = impl_->services.documentStore->openDocuments();
    std::vector<Ids::DocumentId> unsaved{};
    for (auto const& workspace : impl_->workspaces.value())
    {
        if (workspace->isClosing())
            continue;
        const auto ofSession = openDocuments.unsavedDocuments(workspace->tabId());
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
    const auto owner = impl_->services.documentStore->openDocuments().ownerOf(id);
    if (!owner)
        return;
    const auto index = findSessionIndexByTabId(*owner);
    if (!index)
        return;
    setSelected(*owner);
    if (auto* const session = impl_->workspaces.value()[*index]->session())
        session->showDocument(id);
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
          Workspace::Services{
              .stateHolder = stateHolder,
              .events = events,
              .newItemAskDialog = newItemAskDialog,
              .confirmDialog = confirmDialog,
              .filePropertyDialog = filePropertyDialog,
              .archiveTransferDialog = archiveTransferDialog,
              .snippetImportDialog = snippetImportDialog,
              .snippetPresetsDialog = snippetPresetsDialog,
              .commandStoreClient = commandStoreClient,
              .documentStore = documentStore,
          },
          toolbar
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
        impl_->services.confirmDialog,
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

            LocalSession* session = getSessionBySide(targetSide);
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
    auto* const workspace = impl_->workspaces.value()[index].get();
    if (workspace->isClosing())
        return;

    Log::info("Closing the workspace '{}'", workspace->name());

    if (workspace->isVisible().value())
    {
        if (const auto shown = tabShownWithout(index))
            setSelected(*shown);
    }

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
    workspace->shutdown(
        [this, tabId]()
        {
            removeWorkspace(tabId);
            impl_->services.documentStore->closeDocumentsOf(tabId);
            impl_->tabs.remove(tabId);
            updateHasActiveSession();
            Nui::globalEventContext.executeActiveEventsImmediately();
        }
    );
}

void SessionArea::removeWorkspace(int tabId)
{
    // The shutdown took its time and other tabs may have closed meanwhile, so the index is looked up again.
    const auto index = findSessionIndexByTabId(tabId);
    if (!index)
        return;
    impl_->closed.push_back(std::move(impl_->workspaces.value()[*index]));
    impl_->workspaces.erase(impl_->workspaces.begin() + static_cast<std::ptrdiff_t>(*index));
    Nui::globalEventContext.executeActiveEventsImmediately();

    // The workspace itself is on the call stack.
    std::function<void()> destroy = impl_->lifetime.guarded(
        [this]()
        {
            impl_->closed.clear();
        }
    );
    Nui::val::global("setTimeout")(Nui::bind(std::move(destroy)), Nui::val{0});
}

std::optional<int> SessionArea::tabShownWithout(std::size_t index) const
{
    auto const& workspaces = impl_->workspaces.value();
    const auto stays = [&workspaces, index](std::size_t candidate)
    {
        return candidate != index && !workspaces[candidate]->isClosing();
    };

    if (const auto first = findSessionIndexByTabId(impl_->tabs.firstTabId()); first && stays(*first))
        return workspaces[*first]->tabId();
    for (auto after = index + 1u; after < workspaces.size(); ++after)
    {
        if (stays(after))
            return workspaces[after]->tabId();
    }
    for (auto before = index; before > 0u; --before)
    {
        if (stays(before - 1u))
            return workspaces[before - 1u]->tabId();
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
            impl_->workspaces.value()[*previousSessionIndex]->visible(false);
    }
    impl_->tabs.select(tabId);
    const auto newIndex = findSessionIndexByTabId(tabId);
    if (!newIndex)
    {
        Log::error("Tab with id '{}' not found for selection.", tabId);
        return;
    }
    Log::info("Selected session: {}", *newIndex);
    impl_->workspaces.value()[*newIndex]->visible(true);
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
    auto const& workspaces = impl_->workspaces.value();
    const auto found = std::ranges::find(
        workspaces,
        tabId,
        [](std::unique_ptr<Workspace> const& workspace)
        {
            return workspace->tabId();
        }
    );
    if (found == workspaces.end())
        return std::nullopt;
    return static_cast<std::size_t>(std::ranges::distance(workspaces.begin(), found));
}

std::string SessionArea::takeTitle(int tabId, std::string const& desired)
{
    const auto isTaken = [this, tabId](std::string const& title)
    {
        return std::ranges::any_of(
            impl_->workspaces.value(),
            [tabId, &title](std::unique_ptr<Workspace> const& workspace)
            {
                return workspace->tabId() != tabId && workspace->title().value() == title;
            }
        );
    };
    auto title = desired;
    for (int suffix = 1; isTaken(title); ++suffix)
        title = fmt::format("{} ({})", desired, suffix);

    impl_->tabs.modifyTabById(
        tabId,
        [&title](ScriptNuiComponents::Tabs::Tab* tab)
        {
            if (!tab)
                return Log::error("Tab not found for modifying title.");
            tab->title = title;
        }
    );
    return title;
}

void SessionArea::addWorkspace(
    std::string const& name,
    bool isDirectConnect,
    Persistence::SessionOptions sessionOptions,
    Persistence::UiOptions const& uiOptions,
    std::function<void(bool success, std::string const& info)> onOpened
)
{
    const auto tabId = impl_->tabs.add(name, true);
    const auto layoutName = impl_->toolbar->selectedLayout();
    Log::info("Adding workspace: {} with layout {}. Tab ID: {}", name, layoutName, tabId);
    impl_->workspaces.push_back(
        std::make_unique<Workspace>(Workspace::Params{
            .services = impl_->services,
            .tabId = tabId,
            .name = name,
            .isDirectConnect = isDirectConnect,
            .layoutName = layoutName,
            .visible = impl_->workspaces.size() == 0,
            .sessionOptions = std::move(sessionOptions),
            .uiOptions = uiOptions,
            .onOpened = std::move(onOpened),
            .closeSelf =
                [this, tabId]()
            {
                removeSession(tabId);
            },
            .requestClose =
                [this, tabId]()
            {
                requestClose(tabId);
            },
            .mayAsk =
                [this]()
            {
                return !impl_->appClose.has_value();
            },
            .takeTitle =
                [this, tabId](std::string const& desired)
            {
                return takeTitle(tabId, desired);
            },
        })
    );
    impl_->workspaces.value().back()->open();
    setSelected(tabId);
}

void SessionArea::addSession(
    std::string const& name,
    std::size_t userIndex,
    std::function<void(bool success, std::string const& info)> onOpened
)
{
    TEST_ONLY(impl_->sessionAskedFor();)
    loadState(
        *impl_->services.stateHolder,
        impl_->services.confirmDialog,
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

            addWorkspace(name, /*isDirectConnect=*/false, std::move(engine), state.uiOptions, onOpened);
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
        *impl_->services.stateHolder,
        impl_->services.confirmDialog,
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

            addWorkspace(displayName, /*isDirectConnect=*/true, std::move(engine), state.uiOptions, {});
        },
        language->get("sessionArea", "cannotAddDirectConnectSession")
    );
}

LocalSession* SessionArea::getActiveSession()
{
    const auto index = findSessionIndexByTabId(impl_->tabs.selectedId());
    return index ? impl_->workspaces.value()[*index]->session() : nullptr;
}

LocalSession* SessionArea::getSessionBySide(NuiFileExplorer::SideId const& side)
{
    for (auto const& workspace : impl_->workspaces.value())
    {
        if (auto* const session = workspace->session(); session && session->hasSide(side))
            return session;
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
            TEST_ATTRIBUTE("documents", impl_->services.documentStore->documentCount())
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
                range(impl_->workspaces),
                [](long long, auto& workspace) -> Nui::ElementRenderer {
                    return (*workspace)();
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