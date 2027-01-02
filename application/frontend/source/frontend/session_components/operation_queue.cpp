#include <frontend/session_components/operation_queue.hpp>
#include <frontend/test_injections.hpp>
#include <frontend/session_components/local_operation_router.hpp>
#include <frontend/observed_random_access_map.hpp>
#include <frontend/state_holder_with_dialog.hpp>
#include <frontend/dialog/localized_button_labels.hpp>

#include <frontend/session_components/operation_queue/displayed_transfer_operation.hpp>
#include <frontend/session_components/operation_queue/displayed_scan_operation.hpp>
#include <frontend/session_components/operation_queue/displayed_bulk_operation.hpp>
#include <frontend/session_components/operation_queue/displayed_delete_operation.hpp>
#include <frontend/session_components/operation_queue/displayed_rename_operation.hpp>
#include <frontend/session_components/operation_queue/displayed_operation.hpp>
#include <frontend/session_components/operation_queue/transfer_limit_control.hpp>

#include <log/log.hpp>
#include <utility/language.hpp>
#include <utility/overloaded.hpp>
#include <constants/sftp.hpp>

#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/api/keyboard_event.hpp>
#include <nui/frontend/api/drag_event.hpp>
#include <nui/frontend/api/timer.hpp>
#include <nui/frontend/svg.hpp>
#include <nui/frontend/api/json.hpp>
#include <nui/rpc.hpp>
#include <fmt/format.h>

#include <nlohmann/json.hpp>

#include <script-nui-components/button.hpp>
#include <script-nui-components/switch.hpp>
#include <script-nui-components/pagination.hpp>
#include <script-nui-components/popup_menu.hpp>
#include <script-nui-components/split_button.hpp>

#include <ui5-sap-icons/icons/synchronize.hpp>

#include <emscripten/val.h>

#include <algorithm>
#include <chrono>
#include <deque>
#include <functional>
#include <iterator>
#include <memory>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using namespace std::chrono_literals;

namespace
{
    /**
     * @brief Shows @p operation as canceled, with what is to become of its partial files in @p unfinished. Ahead of the
     *        completion of a running one, so the card does not show another outcome until then.
     * @return False for an operation that ended already: a completion that came first said what became of it.
     */
    bool showCanceled(DisplayedOperation& operation, SharedData::UnfinishedState unfinished)
    {
        if (operation.isCompletedState())
            return false;
        operation.setError(std::nullopt);
        operation.card().unfinished(unfinished);
        operation.state(SharedData::OperationState::Canceled);
        return true;
    }

    SharedData::UnfinishedState leftByCancel(bool keepsPartialFiles)
    {
        return keepsPartialFiles ? SharedData::UnfinishedState::Kept : SharedData::UnfinishedState::None;
    }

    void cancelLocalOperation(
        Ids::WorkspaceId const& workspaceId,
        Ids::OperationId const& operationId,
        std::function<void()> onCanceled
    )
    {
        Nui::RpcClient::callWithBackChannel(
            "LocalOperationQueue::cancel",
            [operationId, onCanceled = std::move(onCanceled)](SharedData::ErrorOrSuccess<> const& result)
            {
                if (!result)
                    return Log::error("Failed to cancel operation id {}: {}", operationId.value(), *result.error);
                onCanceled();
            },
            workspaceId,
            operationId
        );
    }
}

struct OperationQueue::Implementation
{
    Persistence::StateHolder* stateHolder;
    FrontendEvents* events;
    std::optional<std::string> persistenceSessionName;
    Ids::WorkspaceId workspaceId;
    /** @brief The operations on the server, nullptr without a connection. */
    ServerOperations* server{nullptr};
    /** @brief Whether there is a server, for the cards. */
    std::shared_ptr<Nui::Observed<bool>> isConnected{std::make_shared<Nui::Observed<bool>>(false)};
    ConfirmDialog* confirmDialog;
    std::function<void(SideOrigin)> refreshSides;

    /** @brief The pause of the workspace, a connection takes it over. */
    Nui::Observed<bool> paused{false};
    std::shared_ptr<Nui::Observed<bool>> autoClean{std::make_shared<Nui::Observed<bool>>(false)};
    /** @brief Mirrors the backend queue, which starts every connection with it off. */
    std::shared_ptr<Nui::Observed<bool>> unsafeFast{std::make_shared<Nui::Observed<bool>>(false)};
    /** @brief The cancel options of a card or of Cancel All, opened next to the button that asked for them. */
    ScriptNuiComponents::PopupMenu cancelMenu{};
    /** @brief A transfer of the connection deletes its partial files on cancel, so Cancel All offers to keep them. */
    Nui::Observed<bool> offersToKeepPartialFiles{false};
    ObservedRandomAccessMap<Ids::OperationId, DisplayedOperation, std::map> priorityOperations;
    ObservedRandomAccessMap<Ids::OperationId, DisplayedOperation, std::map> operations;

    /**
     * @brief Where a priority card that queued first goes: in front of the first live card that did not, like the
     *        backend's queue. Local operations run in a queue of their own and are not overtaken.
     */
    std::size_t firstQueuedPlace() const
    {
        auto const& cards = priorityOperations.observedValues().value();
        const auto place = std::ranges::find_if(
            cards,
            [](auto const& card)
            {
                return !card->queuedFirst() && !card->isCompletedState() &&
                    !SharedData::isLocalOperation(card->type());
            }
        );
        return static_cast<std::size_t>(place - cards.begin());
    }

    // History tier: live-queue elements evicted after the live page overflows.
    // Shared ownership lets the same card also appear in `failed` without
    // risking dangling raw pointers when one container drops it.
    std::deque<std::shared_ptr<DisplayedOperation>> history;
    std::unordered_map<std::string, std::shared_ptr<DisplayedOperation>> historyIndex;

    // Failed copy-list: tracks failed operations so the user can review them
    // via a dedicated tab even after auto-clean removed them from the queue.
    // Shared ownership with live/history means no copy-of-card is required.
    Nui::Observed<std::deque<std::shared_ptr<DisplayedOperation>>> failed;
    std::unordered_map<std::string, std::shared_ptr<DisplayedOperation>> failedIndex;

    // Pagination / navigation state.
    Nui::Observed<int> pageCount{1};
    Nui::Observed<int> currentPage{0}; // pageCount-1 is the live page.
    Nui::Observed<int> activeTab{0}; // 0 = Queue (live + history), 1 = Failed, 2 = Priority
    // True until the user explicitly clicks a non-live history page. While
    // true, the live page follows overflow growth so the user is not yanked
    // into a stale history page when a new eviction bumps pageCount.
    bool followLive{true};
    bool isOnPage{false};
    int liveQueuePageSize{200};

    Nui::TimerHandle autoCleanTimer;
    TransferLimitControl transferLimit;
    std::unordered_map<std::string, std::function<void(bool)>> completionCallbacks;
    std::unordered_map<std::string, OperationQueue::FailedEntriesCallback> failedEntriesCallbacks;
    std::unordered_map<std::string, std::function<void(double)>> transferProgressCallbacks;
    // Keyed by the aggregate bulk operation id (first pre-generated opId for
    // bulk up/download, or the aggregate id for bulk delete).  Auto-erased on
    // completion, same as transferProgressCallbacks.
    std::unordered_map<std::string, std::function<void(SharedData::BulkProgress const&)>> bulkProgressCallbacks;

    // Minimized-sync restore button state.  `minimizedSyncVisible` drives
    // display; `minimizedSyncShine` is bumped each time we (re)minimize the
    // dialog so the Snc::button shine replays.  `minimizedSyncRestore` is the
    // callback invoked when the user clicks the restore button.
    Nui::Observed<bool> minimizedSyncVisible{false};
    Nui::Observed<int> minimizedSyncShine{0};
    std::function<void()> minimizedSyncRestore{};

    // Drag-state (regular-queue reorder).  Held outside any per-card observed
    // so the hover indicator costs zero per-card overhead and avoids extra
    // re-renders.  `currentHoverEl` is the DOM element the drop indicator is
    // currently attached to via direct classList manipulation (mirroring
    // icon_flavor's setHoverItem pattern).
    Nui::val currentHoverEl{Nui::val::null()};
    bool currentHoverBelow{false};

    void clearDragHover()
    {
        if (currentHoverEl.isNull() || currentHoverEl.isUndefined())
            return;
        auto cl = currentHoverEl["classList"];
        cl.call<void>("remove", std::string{"opq-drop-above"});
        cl.call<void>("remove", std::string{"opq-drop-below"});
        currentHoverEl = Nui::val::null();
    }

    void setDragHover(Nui::val targetEl, bool below)
    {
        if (!currentHoverEl.isNull() && !currentHoverEl.isUndefined() && currentHoverEl.equals(targetEl) &&
            currentHoverBelow == below)
            return;
        clearDragHover();
        if (targetEl.isNull() || targetEl.isUndefined())
            return;
        targetEl["classList"].call<void>("add", std::string{below ? "opq-drop-below" : "opq-drop-above"});
        currentHoverEl = std::move(targetEl);
        currentHoverBelow = below;
    }

    DisplayedOperation* findOperation(Ids::OperationId const& id)
    {
        if (auto* op = priorityOperations.at(id))
            return op;
        if (auto* op = operations.at(id))
            return op;
        if (auto it = historyIndex.find(id.value()); it != historyIndex.end())
            return it->second.get();
        if (auto it = failedIndex.find(id.value()); it != failedIndex.end())
            return it->second.get();
        return nullptr;
    }

    /**
     * @brief The card of @p id, marked running once its progress arrives: a card hears of its start no other way.
     */
    DisplayedOperation* findProgressing(Ids::OperationId const& id)
    {
        auto* operation = findOperation(id);
        if (operation && operation->state() == SharedData::OperationState::NotStarted)
            operation->state(SharedData::OperationState::Running);
        return operation;
    }

    /**
     * @brief Remove the operation from every container that currently holds it.
     *        Cascades by id so the Failed copy-list stays consistent with the
     *        live/history tiers without any cross-container pointer references.
     */
    void eraseOperation(Ids::OperationId const& id)
    {
        if (priorityOperations.at(id))
            priorityOperations.erase(id);
        if (operations.at(id))
            operations.erase(id);

        bool historyChanged = false;
        if (auto it = historyIndex.find(id.value()); it != historyIndex.end())
        {
            historyIndex.erase(it);
            std::erase_if(
                history,
                [&](auto const& entry)
                {
                    return entry->key() == id;
                }
            );
            historyChanged = true;
        }
        if (auto it = failedIndex.find(id.value()); it != failedIndex.end())
        {
            failedIndex.erase(it);
            auto& deque = failed.value();
            std::erase_if(
                deque,
                [&](auto const& entry)
                {
                    return entry->key() == id;
                }
            );
            failed.modify();
        }
        if (historyChanged)
            recomputePageCount();
    }

    /**
     * @brief Marks the operations on the server that did not end: nothing works on them any more.
     */
    void interruptServerOperations()
    {
        const auto interrupt = [](auto const& cards)
        {
            for (auto const& card : cards)
            {
                if (card->isCompletedState() || SharedData::isLocalOperation(card->type()))
                    continue;
                // The next connection tries what this one refused.
                card->setError(std::nullopt);
                card->card().needsConfirmation(false);
                card->card().unfinished(SharedData::UnfinishedState::Interrupted);
            }
        };
        interrupt(priorityOperations.observedValues().value());
        interrupt(history);
        interrupt(operations.observedValues().value());
    }

    /**
     * @brief The live and history cards as a Cancel All sees them, in the order priority, live, history.
     */
    std::vector<CancelAll::Card> cancelAllCards()
    {
        std::vector<CancelAll::Card> cards{};
        const auto add = [&cards](DisplayedOperation& operation)
        {
            cards.push_back({
                .operationId = operation.key(),
                .ended = operation.isCompletedState(),
                .unfinished = operation.card().unfinished(),
                .keepsWhenAsked = operation.card().keepsPartialFilesOnCancel(true),
            });
        };
        for (auto* live : {&priorityOperations, &operations})
        {
            for (auto const& operation : live->observedValues().value())
                add(*operation);
        }
        for (auto const& entry : history)
            add(*entry);
        return cards;
    }

    /**
     * @brief Removes the live and history cards @p removes picks. The failed list stays, it is a retrospective review
     *        tool that users clear explicitly.
     */
    template <typename PredicateT>
    void eraseOperationsIf(PredicateT const& removes)
    {
        for (auto* cards : {&operations, &priorityOperations})
        {
            std::vector<Ids::OperationId> removed;
            for (auto const& operation : cards->observedValues().value())
            {
                if (removes(*operation))
                    removed.push_back(operation->key());
            }
            for (auto const& operationId : removed)
                cards->erase(operationId);
        }
        std::erase_if(
            history,
            [&](auto const& entry)
            {
                if (!removes(*entry))
                    return false;
                historyIndex.erase(entry->key().value());
                return true;
            }
        );
        recomputePageCount();
    }

    /**
     * @brief Snapshot an operation into the Failed tab. Uses shared ownership
     *        so the same card continues to render correctly in the Queue tab
     *        (live or history) without requiring a deep copy of the card.
     */
    void recordFailed(Ids::OperationId const& id)
    {
        if (failedIndex.contains(id.value()))
            return;

        std::shared_ptr<DisplayedOperation> entry;
        if (auto raam = priorityOperations.shared(id))
            entry = raam;
        else if (auto raam = operations.shared(id))
            entry = raam;
        else if (auto it = historyIndex.find(id.value()); it != historyIndex.end())
            entry = it->second;
        if (!entry)
            return;

        failedIndex.emplace(id.value(), entry);
        failed.push_back(std::move(entry));
    }

    /**
     * @brief Recompute page count from history size and clamp currentPage.
     *        Live page is always the last page (index pageCount - 1).
     */
    void recomputePageCount()
    {
        const int pageSize = std::max(1, liveQueuePageSize);
        const int historySize = static_cast<int>(history.size());
        const int newPageCount = 1 + (historySize + pageSize - 1) / pageSize;

        // Dedupe Observed assignments: Nui's operator= does NOT compare old and
        // new values, so every identical assignment fires observers. On the
        // eviction-per-insert overflow path this causes the entire .opq-list
        // subtree to re-render on every new op — unacceptable perf.
        if (pageCount.value() != newPageCount)
            pageCount = newPageCount;

        const int desiredPage = followLive ? newPageCount - 1 : std::clamp(currentPage.value(), 0, newPageCount - 1);
        if (currentPage.value() != desiredPage)
            currentPage = desiredPage;
    }

    /**
     * @brief Enforce the configured live-queue page size by moving the oldest
     *        overflow from `operations` to `history` via a single block erase
     *        (Nui emits one range-erase diff rather than N individual diffs).
     */
    void enforceLivePageSize()
    {
        auto& deque = operations.observedValues().value();
        const int overflow = static_cast<int>(deque.size()) - std::max(1, liveQueuePageSize);
        if (overflow <= 0)
            return;

        auto evicted = operations.extract_front_n(static_cast<std::size_t>(overflow));
        for (auto& entry : evicted)
        {
            const auto key = entry->key().value();
            historyIndex.emplace(key, entry);
            history.push_back(std::move(entry));
        }
        recomputePageCount();
    }

    Implementation(Params const& params, std::function<void(TransferLimit::Limits const&)> onTransferLimitChange)
        : stateHolder{params.stateHolder}
        , events{params.events}
        , persistenceSessionName{params.persistenceSessionName}
        , workspaceId{params.workspaceId}
        , confirmDialog{params.confirmDialog}
        , refreshSides{params.refreshSides}
        , operations{}
        , autoCleanTimer{}
        , transferLimit{{
              .id = fmt::format("{}", static_cast<void const*>(this)),
              .onChange = std::move(onTransferLimitChange),
          }}
    {}
};

OperationQueue::OperationQueue(Params const& params)
    : impl_{nullptr}
{
    auto const& queueOptions = params.queueOptions;
    impl_ = std::make_unique<Implementation>(
        params,
        [this](TransferLimit::Limits const& limits)
        {
            changeTransferLimit(limits);
        }
    );
    *impl_->autoClean = queueOptions.autoRemoveCompletedOperations.value_or(false);
    livePageSize(queueOptions);
    impl_->transferLimit.limits({
        .enabled = queueOptions.transferLimitEnabled.value_or(false),
        .download = TransferLimit::storedRate(queueOptions.downloadLimitKibibytesPerSecond),
        .upload = TransferLimit::storedRate(queueOptions.uploadLimitKibibytesPerSecond),
    });

    Nui::setInterval(
        1000,
        lifetime_.guarded(
            [this]()
            {
                if (impl_->autoClean->value() && (!impl_->operations.empty() || !impl_->priorityOperations.empty()))
                {
                    auto now = std::chrono::steady_clock::now();
                    bool anyRemoved = false;

                    auto cleanFront = [&](auto& queue)
                    {
                        // The ended cards at the front whose time is up go. A card that kept its partial files waits
                        // for the user to continue or discard them, one that waits for a file for another transfer.
                        // Neither holds up the ones behind it.
                        std::vector<Ids::OperationId> expired;
                        for (auto const& entry : queue.observedValues().value())
                        {
                            if (entry->card().waitsForFile())
                                continue;
                            if (!entry->isCompletedState())
                                break;
                            if (entry->isUnfinished())
                                continue;
                            if (now - entry->completionTime() < autoRemoveTime)
                                break;
                            expired.push_back(entry->key());
                        }
                        for (auto const& operationId : expired)
                            queue.erase(operationId);
                        anyRemoved = anyRemoved || !expired.empty();
                    };

                    cleanFront(impl_->priorityOperations);
                    cleanFront(impl_->operations);

                    // History can contain completed ops (either completed before
                    // being evicted or force-popped while still running and later
                    // finished). Sweep any whose completion window has elapsed.
                    const auto sizeBefore = impl_->history.size();
                    std::erase_if(
                        impl_->history,
                        [&](auto const& entry)
                        {
                            if (!entry->isCompletedState() || entry->isUnfinished())
                                return false;
                            if (now - entry->completionTime() < autoRemoveTime)
                                return false;
                            impl_->historyIndex.erase(entry->key().value());
                            return true;
                        }
                    );
                    if (impl_->history.size() != sizeBefore)
                    {
                        impl_->recomputePageCount();
                        anyRemoved = true;
                    }

                    if (anyRemoved)
                        Nui::globalEventContext.executeActiveEventsImmediately();
                }
            }
        ),
        lifetime_.guarded(
            [this](Nui::TimerHandle&& handle)
            {
                impl_->autoCleanTimer = std::move(handle);
            }
        )
    );
    if (params.startsPaused)
        setPaused(true);
    LocalOperationRouter::instance().attach(impl_->workspaceId, *this);
}

void OperationQueue::livePageSize(Persistence::QueueOptions const& options)
{
    impl_->liveQueuePageSize = std::clamp(options.liveQueuePageSize.value_or(200), 1, 1000);
    impl_->enforceLivePageSize();
}

void OperationQueue::connect(ServerOperations& server)
{
    impl_->server = &server;
    *impl_->isConnected = true;
}

void OperationQueue::disconnect(ServerOperations const& server)
{
    if (impl_->server != &server)
        return;
    impl_->server = nullptr;
    *impl_->isConnected = false;
    // The queue of the next connection starts without it.
    *impl_->unsafeFast = false;
    impl_->interruptServerOperations();
    // They belong to the session of that connection.
    impl_->completionCallbacks.clear();
    impl_->failedEntriesCallbacks.clear();
    impl_->transferProgressCallbacks.clear();
    impl_->bulkProgressCallbacks.clear();
    hideMinimizedSync();
}

TransferLimit::Limits OperationQueue::transferLimit() const
{
    return impl_->transferLimit.limits();
}

OperationQueue::~OperationQueue()
{
    LocalOperationRouter::instance().detach(impl_->workspaceId, *this);
}

template <typename OperationCard>
void OperationQueue::cancelOperation(OperationCard const& operation, bool keepPartialFiles)
{
    if (operation.isCompletedState())
    {
        const auto id = operation.operationId();
        impl_->eraseOperation(id);
        Nui::globalEventContext.executeActiveEventsImmediately();
        return;
    }

    auto doCancel =
        [this,
            operationId = operation.operationId(),
            isLocal = SharedData::isLocalOperation(operation.type()),
            keepPartialFiles]()
    {
        auto onCanceled = lifetime_.guarded(
            [this, operationId, keepPartialFiles]()
            {
                auto* operation = impl_->findOperation(operationId);
                if (operation &&
                    showCanceled(
                        *operation, leftByCancel(operation->card().keepsPartialFilesOnCancel(keepPartialFiles))
                    ))
                    operation->card().reveal();
                Nui::globalEventContext.executeActiveEventsImmediately();
            }
        );
        if (isLocal)
            return cancelLocalOperation(impl_->workspaceId, operationId, std::move(onCanceled));
        auto* const operation = impl_->findOperation(operationId);
        if (!impl_->server || (operation && operation->isInterrupted()))
            return cancelAfterLoss(operationId, keepPartialFiles)();
        impl_->server->cancel(
            operationId, keepPartialFiles, std::move(onCanceled), cancelAfterLoss(operationId, keepPartialFiles)
        );
    };

    // Keeping the partial files loses nothing that a confirmation would protect.
    if (!operation.keepsPartialFilesOnCancel(keepPartialFiles) && operation.warrantsCancelConfirm())
    {
        impl_->confirmDialog->open({
            .headerText = language->get("operationQueue", "cancelOperationHeader"),
            .text = language->get("operationQueue", "cancelOperationText"),
            .buttons = ConfirmDialog::Button::Yes | ConfirmDialog::Button::No,
            .onClose = lifetime_.guarded(
                [doCancel](std::optional<ConfirmDialog::Button> optButton)
                {
                    if (optButton && *optButton == ConfirmDialog::Button::Yes)
                        doCancel();
                }
            ),
        });
    }
    else
    {
        doCancel();
    }
}

std::function<void()> OperationQueue::cancelAfterLoss(Ids::OperationId const& operationId, bool keepPartialFiles)
{
    using SharedData::PartialFilesOnCancel;
    return lifetime_.guarded(
        [this, operationId, keepPartialFiles]()
        {
            cancelUnfinished(
                {operationId}, keepPartialFiles ? PartialFilesOnCancel::Kept : PartialFilesOnCancel::Deleted
            );
        }
    );
}

void OperationQueue::onOperationAdded(SharedData::OperationAdded const& added)
{
    auto makeCard = [&added, this]() -> std::unique_ptr<OperationCardInterface>
    {
        std::function<void()> localRefresh;
        std::function<void()> remoteRefresh;
        if (added.insertRefresh)
            localRefresh = [this]()
            {
                impl_->refreshSides(SideOrigin::Local);
            };
        if (added.insertRefresh)
            remoteRefresh = [this]()
            {
                impl_->refreshSides(SideOrigin::Remote);
            };

        Log::info("Operation of type '{}' added to frontend queue", Utility::enumToString(added.type));
        if (added.type == SharedData::OperationType::Download)
        {
            if (!added.localPath || !added.remotePath)
            {
                Log::error(
                    "Received OperationAdded for operation id: {} without localPath or remotePath",
                    added.operationId.value()
                );
                return {};
            }
            auto card = std::make_unique<DisplayedTransferOperation>(
                added.operationId,
                SharedData::OperationType::Download,
                *impl_->confirmDialog,
                added.totalBytes ? static_cast<long long>(*added.totalBytes) : 0,
                *added.localPath,
                *added.remotePath,
                [this](OperationCard<DisplayedTransferOperation> const& operation)
                {
                    cancelOperation(operation);
                },
                impl_->autoClean,
                localRefresh
            );
            return card;
        }
        else if (added.type == SharedData::OperationType::Upload)
        {
            // An editor's save has no local file.
            if (!added.remotePath)
            {
                Log::error(
                    "Received OperationAdded for operation id: {} without remotePath", added.operationId.value()
                );
                return {};
            }
            auto card = std::make_unique<DisplayedTransferOperation>(
                added.operationId,
                SharedData::OperationType::Upload,
                *impl_->confirmDialog,
                0,
                added.localPath.value_or(Paths::LocalPath{}),
                *added.remotePath,
                [this](OperationCard<DisplayedTransferOperation> const& operation)
                {
                    cancelOperation(operation);
                },
                impl_->autoClean,
                remoteRefresh
            );
            return card;
        }
        else if (added.type == SharedData::OperationType::Scan)
        {
            if (!added.remotePath)
            {
                Log::error(
                    "Received OperationAdded for operation id: {} without remotePath", added.operationId.value()
                );
                return {};
            }
            return std::make_unique<DisplayedScanOperation>(
                added.operationId,
                *impl_->confirmDialog,
                added.remotePath->value(),
                [this](OperationCard<DisplayedScanOperation> const& operation)
                {
                    cancelOperation(operation);
                },
                impl_->autoClean
            );
        }
        else if (added.type == SharedData::OperationType::LocalScan)
        {
            if (!added.localPath)
            {
                Log::error("Received OperationAdded for operation id: {} without localPath", added.operationId.value());
                return {};
            }
            return std::make_unique<DisplayedScanOperation>(
                added.operationId,
                *impl_->confirmDialog,
                added.localPath->toUtf8(),
                [this](OperationCard<DisplayedScanOperation> const& operation)
                {
                    cancelOperation(operation);
                },
                impl_->autoClean
            );
        }
        else if (added.type == SharedData::OperationType::Delete || added.type == SharedData::OperationType::BulkDelete)
        {
            using namespace std::string_literals;
            // BulkDelete reuses the DisplayedDeleteOperation card — its body
            // already renders BulkDeleteProgress (current file + filesDeleted
            // / totalFiles), which is exactly what the backend's bulk path
            // emits.  No new card class needed.  When remotePath is absent
            // (the bulk-files aggregate has no single root) we fall back to
            // an empty placeholder; the running progress text takes over
            // before the user sees anything else.
            Log::info(
                "Creating {} operation card for operation id: {}. path: {}",
                added.type == SharedData::OperationType::BulkDelete ? "bulk delete" : "delete",
                added.operationId.value(),
                added.remotePath ? added.remotePath->value() : "???"s
            );
            return std::make_unique<DisplayedDeleteOperation>(
                added.operationId,
                *impl_->confirmDialog,
                added.type,
                added.remotePath ? added.remotePath->value() : std::string{},
                [this](OperationCard<DisplayedDeleteOperation> const& operation)
                {
                    cancelOperation(operation);
                },
                impl_->autoClean,
                remoteRefresh,
                added.scanPhase.value_or(false)
            );
        }
        else if (added.type == SharedData::OperationType::LocalDelete)
        {
            return std::make_unique<DisplayedDeleteOperation>(
                added.operationId,
                *impl_->confirmDialog,
                added.type,
                added.localPath ? added.localPath->toUtf8() : std::string{},
                [this](OperationCard<DisplayedDeleteOperation> const& operation)
                {
                    cancelOperation(operation);
                },
                impl_->autoClean,
                localRefresh,
                added.scanPhase.value_or(false)
            );
        }
        else if (SharedData::isLocalTransfer(added.type))
        {
            return std::make_unique<DisplayedBulkOperation>(
                added.operationId,
                *impl_->confirmDialog,
                added.type,
                added.localPath ? added.localPath->toUtf8() : std::string{},
                added.localDestination ? added.localDestination->toUtf8() : std::string{},
                [this](OperationCard<DisplayedBulkOperation> const& operation)
                {
                    cancelOperation(operation);
                },
                impl_->autoClean,
                localRefresh,
                added.scanPhase.value_or(false)
            );
        }
        else if (SharedData::isTransferWithinServer(added.type))
        {
            return std::make_unique<DisplayedBulkOperation>(
                added.operationId,
                *impl_->confirmDialog,
                added.type,
                added.source.value_or(Paths::RemotePath{}).value(),
                added.destination.value_or(Paths::RemotePath{}).value(),
                [this](OperationCard<DisplayedBulkOperation> const& operation)
                {
                    cancelOperation(operation);
                },
                impl_->autoClean,
                remoteRefresh,
                added.scanPhase.value_or(false)
            );
        }
        else if (added.type == SharedData::OperationType::BulkDownload)
        {
            if (!added.localPath)
            {
                Log::error("Received OperationAdded for operation id: {} without localPath", added.operationId.value());
                return {};
            }
            if (!added.remotePath)
            {
                Log::error(
                    "Received OperationAdded for operation id: {} without remotePath", added.operationId.value()
                );
                return {};
            }
            Log::info("Creating bulk download operation card for operation id: {}", added.operationId.value());
            return std::make_unique<DisplayedBulkOperation>(
                added.operationId,
                *impl_->confirmDialog,
                SharedData::OperationType::BulkDownload,
                added.remotePath->value(),
                added.localPath->toUtf8(),
                [this](OperationCard<DisplayedBulkOperation> const& operation)
                {
                    cancelOperation(operation);
                },
                impl_->autoClean,
                localRefresh,
                added.scanPhase.value_or(false)
            );
        }
        else if (added.type == SharedData::OperationType::BulkUpload)
        {
            if (!added.localPath)
            {
                Log::error("Received OperationAdded for operation id: {} without localPath", added.operationId.value());
                return {};
            }
            if (!added.remotePath)
            {
                Log::error(
                    "Received OperationAdded for operation id: {} without remotePath", added.operationId.value()
                );
                return {};
            }
            Log::info("Creating bulk upload operation card for operation id: {}", added.operationId.value());
            return std::make_unique<DisplayedBulkOperation>(
                added.operationId,
                *impl_->confirmDialog,
                SharedData::OperationType::BulkUpload,
                added.localPath->toUtf8(),
                added.remotePath->value(),
                [this](OperationCard<DisplayedBulkOperation> const& operation)
                {
                    cancelOperation(operation);
                },
                impl_->autoClean,
                remoteRefresh,
                added.scanPhase.value_or(false)
            );
        }
        else if (added.type == SharedData::OperationType::ArchiveDownload)
        {
            if (!added.localPath)
            {
                Log::error(
                    "Received OperationAdded for ArchiveDownload id: {} without localPath (archive destination)",
                    added.operationId.value()
                );
                return {};
            }
            return std::make_unique<DisplayedTransferOperation>(
                added.operationId,
                SharedData::OperationType::ArchiveDownload,
                *impl_->confirmDialog,
                added.totalBytes ? static_cast<long long>(*added.totalBytes) : 0,
                *added.localPath,
                Paths::RemotePath{},
                [this](OperationCard<DisplayedTransferOperation> const& operation)
                {
                    cancelOperation(operation);
                },
                impl_->autoClean,
                localRefresh,
                added.scanPhase.value_or(false)
            );
        }
        else if (added.type == SharedData::OperationType::ArchiveUpload)
        {
            if (!added.remotePath)
            {
                Log::error(
                    "Received OperationAdded for ArchiveUpload id: {} without remotePath (archive destination)",
                    added.operationId.value()
                );
                return {};
            }
            return std::make_unique<DisplayedTransferOperation>(
                added.operationId,
                SharedData::OperationType::ArchiveUpload,
                *impl_->confirmDialog,
                added.totalBytes ? static_cast<long long>(*added.totalBytes) : 0,
                Paths::LocalPath{},
                *added.remotePath,
                [this](OperationCard<DisplayedTransferOperation> const& operation)
                {
                    cancelOperation(operation);
                },
                impl_->autoClean,
                remoteRefresh,
                added.scanPhase.value_or(false)
            );
        }
        else if (added.type == SharedData::OperationType::Rename)
        {
            if (!added.source || !added.destination)
            {
                Log::error(
                    "Received OperationAdded for Rename id: {} without source or destination", added.operationId.value()
                );
                return {};
            }
            return std::make_unique<DisplayedRenameOperation>(
                added.operationId,
                *impl_->confirmDialog,
                *added.source,
                *added.destination,
                [this](OperationCard<DisplayedRenameOperation> const& operation)
                {
                    cancelOperation(operation);
                },
                impl_->autoClean,
                remoteRefresh
            );
        }
        Log::error(
            "Received OperationAdded for operation id: {} with unknown type: {}",
            added.operationId.value(),
            static_cast<int>(added.type)
        );
        return {};
    };

    auto card = makeCard();
    if (!card)
    {
        Log::error("Failed to create operation card for operation id: {}", added.operationId.value());
        return;
    }
    // Kick-to-top is meaningful only for the regular queue. Priority cards do
    // not get a handler — even though the button is rendered, CSS hides it
    // when the parent is the priority list (see .opq-priority-list rule).
    if (added.mode != SharedData::OperationMode::PriorityQueued && !SharedData::isLocalOperation(added.type))
    {
        card->setKickToTopHandler(
            [this, opId = added.operationId]()
            {
                requestMoveOperation(opId, 0);
            }
        );
    }
    card->canKeepPartialFiles(added.canKeepPartialFiles);
    if (card->offersToKeepPartialFiles())
        impl_->offersToKeepPartialFiles = true;
    card->setPartialFileHandlers({
        .openCancelMenu =
            [this, opId = added.operationId](std::string const& anchorId)
        {
            openCancelMenu(
                anchorId,
                false,
                [this, opId](bool keepPartialFiles)
                {
                    // An operation that ended meanwhile has nothing left to cancel, its card stays.
                    if (auto* operation = impl_->findOperation(opId); operation && !operation->isCompletedState())
                        cancelOperation(operation->card(), keepPartialFiles);
                }
            );
        },
        .continueTransfer =
            [this, opId = added.operationId]()
        {
            continueUnfinished(opId);
        },
        .discardPartialFiles =
            [this, opId = added.operationId]()
        {
            discardKept(opId);
        },
        .openRemoveMenu =
            [this, opId = added.operationId](std::string const& anchorId)
        {
            openRemoveKeptMenu(anchorId, opId);
        },
        .isConnected = impl_->isConnected,
    });
    // A continuation comes back under the id of the card that kept its partial files and takes its place, and so does
    // an operation that a new connection goes on with.
    if (auto* before = impl_->findOperation(added.operationId);
        before && before->card().unfinished() != SharedData::UnfinishedState::None)
        impl_->eraseOperation(added.operationId);
    Log::info("Inserting operation id: {} into operation queue", added.operationId.value());
    try
    {
        if (added.mode == SharedData::OperationMode::PriorityQueued)
        {
            auto displayed = DisplayedOperation{added.operationId, added.type, std::move(card), added};
            if (added.queuedFirst)
                impl_->priorityOperations.insert(added.operationId, std::move(displayed), impl_->firstQueuedPlace());
            else
                impl_->priorityOperations.insert(added.operationId, std::move(displayed));
        }
        else
        {
            impl_->operations.insert(
                added.operationId, DisplayedOperation{added.operationId, added.type, std::move(card), added}
            );
            impl_->enforceLivePageSize();
        }
    }
    catch (std::exception const& e)
    {
        Log::error("Failed to insert operation id: {} into operation queue: {}", added.operationId.value(), e.what());
        return;
    }
    Nui::globalEventContext.executeActiveEventsImmediately();
}

void OperationQueue::onDeleteProgress(SharedData::BulkDeleteProgress const& progress)
{
    // Log::debug("Received delete progress for operation id: {}.", progress.operationId.value());

    auto* operation = impl_->findProgressing(progress.operationId);
    if (!operation)
    {
        Log::error("Received delete progress for unknown operation id: {}", progress.operationId.value());
        return;
    }
    // Both Delete (per-directory recursive) and BulkDelete (the file/empty-dir
    // aggregate) cards render via DisplayedDeleteOperation and emit onDeleteProgress.
    if (operation->type() != SharedData::OperationType::Delete &&
        operation->type() != SharedData::OperationType::BulkDelete &&
        operation->type() != SharedData::OperationType::LocalDelete)
    {
        Log::error("Received delete progress for operation id: {} which is not a delete", progress.operationId.value());
        return;
    }
    auto* renderer = operation->getCardSpecifically<DisplayedDeleteOperation>();
    if (!renderer)
    {
        Log::error(
            "Received delete progress for operation id: {} which has no delete renderer", progress.operationId.value()
        );
        return;
    }
    renderer->setProgress(progress);
}

void OperationQueue::onTransferProgress(SharedData::TransferProgress const& progress)
{
    auto* const operation = impl_->findProgressing(progress.operationId);
    auto* const card = operation ? operation->getCardSpecifically<DisplayedTransferOperation>() : nullptr;
    if (!card)
        return Log::error("Received progress of an unknown transfer: {}", progress.operationId.value());
    card->setProgress(progress);
    const auto callback = impl_->transferProgressCallbacks.find(progress.operationId.value());
    if (callback != impl_->transferProgressCallbacks.end() && progress.max > progress.min)
        callback->second(static_cast<double>(progress.current - progress.min) / (progress.max - progress.min));
}

void OperationQueue::onScanProgress(SharedData::ScanProgress const& progress)
{
    auto* operation = impl_->findProgressing(progress.operationId);
    if (!operation)
        return; // Scan-only operations (for sync) may not be in the display map — that is fine.

    // Bulk, delete and archive operations report their own scan phase under their id.
    switch (operation->type())
    {
        case SharedData::OperationType::Scan:
        case SharedData::OperationType::LocalScan:
        {
            if (auto* card = operation->getCardSpecifically<DisplayedScanOperation>(); card)
                card->setProgress(progress.totalBytes, progress.currentIndex, progress.totalScanned);
            break;
        }
        case SharedData::OperationType::BulkDownload:
        case SharedData::OperationType::BulkUpload:
        case SharedData::OperationType::LocalCopy:
        case SharedData::OperationType::LocalMove:
        case SharedData::OperationType::RemoteCopy:
        case SharedData::OperationType::RemoteMove:
        {
            if (auto* card = operation->getCardSpecifically<DisplayedBulkOperation>(); card)
                card->setScanProgress(progress.totalBytes, progress.totalScanned);
            break;
        }
        case SharedData::OperationType::Delete:
        case SharedData::OperationType::BulkDelete:
        case SharedData::OperationType::LocalDelete:
        {
            if (auto* card = operation->getCardSpecifically<DisplayedDeleteOperation>(); card)
                card->setScanProgress(progress.totalBytes, progress.totalScanned);
            break;
        }
        case SharedData::OperationType::ArchiveDownload:
        case SharedData::OperationType::ArchiveUpload:
        {
            if (auto* card = operation->getCardSpecifically<DisplayedTransferOperation>(); card)
                card->setScanProgress(progress.totalBytes, progress.totalScanned);
            break;
        }
        default:
            break;
    }
}

void OperationQueue::onBulkProgress(SharedData::BulkProgress const& progress)
{
    auto* const operation = impl_->findProgressing(progress.operationId);
    auto* const card = operation ? operation->getCardSpecifically<DisplayedBulkOperation>() : nullptr;
    // The server may finish a canceled copy after its card was removed.
    if (!card)
        return Log::debug("Received progress of an unknown bulk operation: {}", progress.operationId.value());
    card->setProgress(progress);
    if (const auto callback = impl_->bulkProgressCallbacks.find(progress.operationId.value());
        callback != impl_->bulkProgressCallbacks.end())
        callback->second(progress);
}

void OperationQueue::onOperationCompleted(SharedData::OperationCompleted completed)
{
    Log::info("Received operation completed for operation id: {}", completed.operationId.value());
    auto* operation = impl_->findOperation(completed.operationId);
    if (!operation)
    {
        // The card of a canceled transfer may have been removed before its completion came, nothing to tell the user.
        Log::error(
            Log::Toast::Skip, "Received operation completed for unknown operation id: {}", completed.operationId.value()
        );
        return;
    }

    if (const auto failedIt = impl_->failedEntriesCallbacks.find(completed.operationId.value());
        failedIt != impl_->failedEntriesCallbacks.end())
    {
        auto callback = std::move(failedIt->second);
        impl_->failedEntriesCallbacks.erase(failedIt);
        if (!completed.failedEntries.empty() || !completed.indexedFailures.empty())
            callback(completed.failedEntries, completed.indexedFailures);
    }

    bool partial = false;
    if (!completed.failedEntries.empty())
    {
        partial = true;
        Log::warn(
            "Operation id: {} has {} failed entries.", completed.operationId.value(), completed.failedEntries.size()
        );
        operation->failedEntries(std::move(completed.failedEntries));
    }
    if (auto* const card = operation->getCardSpecifically<DisplayedBulkOperation>(); card && completed.entryCount)
        card->setEntryCount(*completed.entryCount);
    // A card that a cancel showed as ended already was revealed then, or belongs to a Cancel All.
    const bool endsNow = !operation->isCompletedState();
    // A cancel may have shown the card as keeping its partial files. Only now it is known whether there are any.
    operation->card().unfinished(completed.unfinished);
    switch (completed.reason)
    {
        case (SharedData::OperationCompletionReason::Completed):
        {
            if (partial)
            {
                operation->state(SharedData::OperationState::PartialSuccess);
                impl_->recordFailed(completed.operationId);
            }
            else
                operation->state(SharedData::OperationState::Completed);
            break;
        }
        case (SharedData::OperationCompletionReason::Canceled):
        {
            operation->state(SharedData::OperationState::Canceled);
            if (partial)
                impl_->recordFailed(completed.operationId);
            break;
        }
        case (SharedData::OperationCompletionReason::Failed):
        {
            operation->state(SharedData::OperationState::Failed);
            operation->setError(completed.error.value_or(
                SharedData::OperationError{
                    .type = SharedData::OperationErrorType::UnknownError,
                    .remoteError = std::nullopt,
                    .extraInfo = language->get("operationQueue", "unknownError")
                }
            ));
            impl_->recordFailed(completed.operationId);
            break;
        }
        default:
            Log::warn(
                "Received operation completed for operation id: {} with unknown reason: {}",
                completed.operationId.value(),
                static_cast<int>(completed.reason)
            );
    }
    if (endsNow && operation->isCompletedState())
        operation->card().reveal();
    impl_->transferProgressCallbacks.erase(completed.operationId.value());
    impl_->bulkProgressCallbacks.erase(completed.operationId.value());
    auto cbIt = impl_->completionCallbacks.find(completed.operationId.value());
    if (cbIt != impl_->completionCallbacks.end())
    {
        bool success = completed.reason == SharedData::OperationCompletionReason::Completed;
        cbIt->second(success);
        impl_->completionCallbacks.erase(cbIt);
    }

    Nui::globalEventContext.executeActiveEventsImmediately();
}

void OperationQueue::enqueueLocalDelete(
    SharedData::LocalDeleteRequest const& request,
    std::function<void(std::optional<std::string> const& error)> onAck
)
{
    Log::info("Frontend Operation Queue local delete: {} items", request.items.size());

    const auto operationId = Ids::generateOperationId();
    LocalOperationRouter::instance().expect(operationId, impl_->workspaceId);
    Nui::RpcClient::callWithBackChannel(
        "LocalOperationQueue::addDelete",
        [onAck = std::move(onAck), operationId](SharedData::ErrorOrSuccess<> const& result)
        {
            if (!result)
            {
                LocalOperationRouter::instance().forget(operationId);
                return onAck(result.error);
            }
            onAck(std::nullopt);
        },
        impl_->workspaceId,
        operationId,
        request
    );
}

void OperationQueue::enqueueLocalCopy(
    SharedData::LocalCopyRequest request,
    std::function<void(std::optional<std::string> const& error)> onAck
)
{
    Log::info("Frontend Operation Queue local {}: {} items", request.move ? "move" : "copy", request.entries.size());

    const auto operationId = Ids::generateOperationId();
    LocalOperationRouter::instance().expect(operationId, impl_->workspaceId);
    Nui::RpcClient::callWithBackChannel(
        "LocalOperationQueue::addCopy",
        [onAck = std::move(onAck), operationId](SharedData::ErrorOrSuccess<> const& result)
        {
            if (!result)
            {
                LocalOperationRouter::instance().forget(operationId);
                return onAck(result.error);
            }
            onAck(std::nullopt);
        },
        impl_->workspaceId,
        operationId,
        request
    );
}

void OperationQueue::addCompletionCallback(Ids::OperationId const& opId, std::function<void(bool success)> callback)
{
    impl_->completionCallbacks[opId.value()] = std::move(callback);
}

void OperationQueue::addFailedEntriesCallback(Ids::OperationId const& opId, FailedEntriesCallback callback)
{
    impl_->failedEntriesCallbacks[opId.value()] = std::move(callback);
}

void OperationQueue::addTransferProgressCallback(
    Ids::OperationId const& opId,
    std::function<void(double fraction)> callback
)
{
    impl_->transferProgressCallbacks[opId.value()] = std::move(callback);
}

void OperationQueue::addBulkProgressCallback(
    Ids::OperationId const& aggregateOpId,
    std::function<void(SharedData::BulkProgress const&)> callback
)
{
    impl_->bulkProgressCallbacks[aggregateOpId.value()] = std::move(callback);
}

Nui::Observed<bool>& OperationQueue::pausedState()
{
    return impl_->paused;
}

void OperationQueue::unpause()
{
    setPaused(false);
}

void OperationQueue::removeCallbacks(Ids::OperationId const& opId)
{
    impl_->completionCallbacks.erase(opId.value());
    impl_->failedEntriesCallbacks.erase(opId.value());
    impl_->bulkProgressCallbacks.erase(opId.value());
}

void OperationQueue::showMinimizedSync(std::function<void()> onRestore)
{
    impl_->minimizedSyncRestore = std::move(onRestore);
    impl_->minimizedSyncVisible = true;
    impl_->minimizedSyncShine = impl_->minimizedSyncShine.value() + 1;
    Nui::globalEventContext.executeActiveEventsImmediately();
}

void OperationQueue::hideMinimizedSync()
{
    impl_->minimizedSyncVisible = false;
    impl_->minimizedSyncRestore = {};
    Nui::globalEventContext.executeActiveEventsImmediately();
}

void OperationQueue::onOperationsReordered(SharedData::OperationsReordered const& evt)
{
    if (!evt.applied)
    {
        // Backend refused or no-oped (queue not paused, op completed, priority
        // op, etc.). Frontend never optimistically reorders, so there is
        // nothing to roll back; this branch exists so the frontend has a
        // definitive resolution signal it can hook into later if needed.
        return;
    }
    impl_->operations.move(evt.operationId, static_cast<std::size_t>(evt.newIndex));
    Nui::globalEventContext.executeActiveEventsImmediately();
}

void OperationQueue::requestMoveOperation(Ids::OperationId const& opId, std::size_t newIndex)
{
    if (!impl_->paused.value())
    {
        // Local guard — backend has its own pause check, but failing fast here
        // avoids a wasted round trip and a refused log on the backend side.
        return;
    }
    // Local operations run in the backend's local operation queue, which keeps its own order.
    if (const auto* operation = impl_->findOperation(opId);
        !impl_->server || (operation && SharedData::isLocalOperation(operation->type())))
        return;
    impl_->server->move(opId, newIndex);
}

void OperationQueue::changeUnsafeFast(bool enable)
{
    if (!impl_->server)
        return;
    if (!enable)
        return setUnsafeFast(false);

    const auto lost = [](std::string const& what, std::string const& why)
    {
        return ConfirmDialog::OpenOptions::ListElement{.text = fmt::format("{}: {}", what, why)};
    };
    impl_->confirmDialog->open({
        .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
        .headerText = language->get("operationQueue", "unsafeFastHeader"),
        .text = fmt::format(
            fmt::runtime(language->get("operationQueue", "unsafeFastText")), Constants::unsafeFastSizeLimit / (1024u * 1024u)
        ),
        .buttons = ConfirmDialog::Button::Yes | ConfirmDialog::Button::No,
        .focusButton = ConfirmDialog::Button::No,
        .listItems =
            {
                lost(
                    language->get("operationQueue", "unsafeFastConcurrentChanges"),
                    language->get("operationQueue", "unsafeFastConcurrentChangesDescription")
                ),
                lost(
                    language->get("operationQueue", "unsafeFastOverwrites"),
                    language->get("operationQueue", "unsafeFastOverwritesDescription")
                ),
                lost(
                    language->get("operationQueue", "unsafeFastPartialFiles"),
                    language->get("operationQueue", "unsafeFastPartialFilesDescription")
                ),
            },
        .onClose = lifetime_.guarded(
            [this](std::optional<ConfirmDialog::Button> button)
            {
                if (button && *button == ConfirmDialog::Button::Yes)
                    setUnsafeFast(true);
            }
        ),
    });
}

void OperationQueue::setUnsafeFast(bool enable)
{
    if (!impl_->server)
        return;
    impl_->server->unsafeFast(
        enable,
        lifetime_.guarded(
            [this, enable]()
            {
                *impl_->unsafeFast = enable;
                Nui::globalEventContext.executeActiveEventsImmediately();
            }
        )
    );
}

void OperationQueue::setPaused(bool doPause)
{
    impl_->paused = doPause;
    Nui::RpcClient::callWithBackChannel(
        "LocalOperationQueue::pause",
        [doPause](SharedData::ErrorOrSuccess<> const& result)
        {
            if (!result)
                Log::error("Failed to {} the local operations: {}", doPause ? "pause" : "continue", *result.error);
        },
        impl_->workspaceId,
        doPause
    );
    if (impl_->server)
        impl_->server->pause(doPause);
    Nui::globalEventContext.executeActiveEventsImmediately();
}

void OperationQueue::askBackendToCancelAll(CancelAll::Variant variant)
{
    const auto before = CancelAll::cardsBefore(impl_->cancelAllCards());
    // First: a local delete that waits for a download into its directory would go on once that is canceled.
    LocalOperationRouter::instance().cancel({before.active.begin(), before.active.end()});
    auto onCanceled = lifetime_.guarded(
        [this, variant, before]()
        {
            showCancelAll(variant, CancelAll::outcome(variant, before, impl_->cancelAllCards()));
            Nui::globalEventContext.executeActiveEventsImmediately();
        }
    );
    if (!impl_->server)
        return onCanceled();
    // After a loss the cards are the interrupted ones it cancels in the workspace.
    impl_->server->cancelAll(variant, onCanceled, onCanceled);
}

void OperationQueue::showCancelAll(CancelAll::Variant variant, CancelAll::Outcome const& outcome)
{
    const CancelAll::OperationIds removed{outcome.removed.begin(), outcome.removed.end()};
    impl_->eraseOperationsIf(
        [&removed](DisplayedOperation& operation)
        {
            return removed.contains(operation.key());
        }
    );

    for (auto const& card : outcome.canceled)
    {
        if (auto* operation = impl_->findOperation(card.operationId))
            showCanceled(*operation, leftByCancel(card.keepsPartialFiles));
    }

    cancelUnfinished(outcome.interrupted, CancelAll::partialFilesOnCancel(variant));
    forgetKeptInBackend(outcome.forgotten);
    discardKept(outcome.discarded);
}

void OperationQueue::forgetKeptInBackend(std::vector<Ids::OperationId> operationIds)
{
    if (operationIds.empty())
        return;
    if (impl_->server)
        return impl_->server->forgetKept(std::move(operationIds));
    const auto count = operationIds.size();
    Nui::RpcClient::callWithBackChannel(
        "Workspace::forgetUnfinished",
        [count](SharedData::ErrorOrSuccess<> const& result)
        {
            if (!result)
                Log::error("Cannot forget {} canceled transfer(s): {}", count, *result.error);
        },
        impl_->workspaceId,
        operationIds
    );
}

void OperationQueue::openCancelMenu(
    std::string const& anchorId,
    bool forAll,
    std::function<void(bool keepPartialFiles)> onChoice
)
{
    namespace Snc = ScriptNuiComponents;
    impl_->cancelMenu.setItems({
        Snc::PopupMenu::item(
            language->get("operationQueue", forAll ? "cancelAllDeletingPartialFiles" : "cancelDeletingPartialFiles"),
            Svgs::deleteIcon(),
            [onChoice]()
            {
                onChoice(false);
            }
        ),
        Snc::PopupMenu::item(
            language->get("operationQueue", forAll ? "cancelAllKeepingPartialFiles" : "cancelKeepingPartialFiles"),
            Svgs::pause(),
            [onChoice]()
            {
                onChoice(true);
            }
        ),
    });
    impl_->cancelMenu.openNextTo(anchorId);
}

void OperationQueue::continueUnfinished(Ids::OperationId const& operationId)
{
    auto* const operation = impl_->findOperation(operationId);
    if (!impl_->server || !operation)
        return;
    // It comes back under its id and replaces the card, see onOperationAdded. A failure leaves the card.
    if (!operation->isInterrupted())
        return impl_->server->continueKept(operationId);
    operation->setError(std::nullopt);
    operation->card().needsConfirmation(false);
    impl_->server->resume(operationId);
}

void OperationQueue::discardKept(Ids::OperationId const& operationId)
{
    discardKept(std::vector<Ids::OperationId>{operationId});
}

void OperationQueue::discardKept(std::vector<Ids::OperationId> operationIds)
{
    if (operationIds.empty())
        return;
    if (impl_->server)
        return impl_->server->discardKept(std::move(operationIds));
    cancelUnfinished(std::move(operationIds), SharedData::PartialFilesOnCancel::Deleted);
}

void OperationQueue::removeKept(Ids::OperationId const& operationId)
{
    impl_->eraseOperation(operationId);
    forgetKeptInBackend({operationId});
    Nui::globalEventContext.executeActiveEventsImmediately();
}

void OperationQueue::openRemoveKeptMenu(std::string const& anchorId, Ids::OperationId const& operationId)
{
    namespace Snc = ScriptNuiComponents;
    impl_->cancelMenu.setItems({
        Snc::PopupMenu::item(
            language->get("operationQueue", "discardKept"),
            Svgs::deleteIcon(),
            [this, operationId]()
            {
                discardKept(operationId);
            }
        ),
        Snc::PopupMenu::item(
            language->get("operationQueue", "removeKeepingPartialFiles"),
            Svgs::pause(),
            [this, operationId]()
            {
                removeKept(operationId);
            }
        ),
    });
    impl_->cancelMenu.openNextTo(anchorId);
}

void OperationQueue::changeAutoClean(bool doClean)
{
    *impl_->autoClean = doClean;
    if (doClean)
    {
        // History may still hold not-yet-completed operations that were
        // force-popped because the live page overflowed; only completed cards
        // are eligible for the auto-clean sweep.  The periodic autoCleanTimer
        // below will keep whittling away any further completions.
        std::erase_if(
            impl_->history,
            [&](auto const& entry)
            {
                // An unfinished one waits for the user to continue or discard it.
                if (!entry->isCompletedState() || entry->isUnfinished())
                    return false;
                impl_->historyIndex.erase(entry->key().value());
                return true;
            }
        );
        impl_->recomputePageCount();
    }
    saveQueueOptions(
        [autoRemove = impl_->autoClean->value(), pageSize = impl_->liveQueuePageSize](Persistence::QueueOptions& options)
        {
            options.autoRemoveCompletedOperations = autoRemove;
            options.liveQueuePageSize = pageSize;
        }
    );
}

void OperationQueue::changeTransferLimit(TransferLimit::Limits const& limits)
{
    if (impl_->server)
        impl_->server->limitTransfers(limits);
    saveQueueOptions([limits](Persistence::QueueOptions& options) {
        options.transferLimitEnabled = limits.enabled;
        options.downloadLimitKibibytesPerSecond = limits.download;
        options.uploadLimitKibibytesPerSecond = limits.upload;
    });
}

void OperationQueue::saveQueueOptions(std::function<void(Persistence::QueueOptions&)> change)
{
    if (!impl_->persistenceSessionName)
        return;
    // Not bound to the queue: a session that ends right after the change still saves it. The state holder and the
    // dialog are those of the main page.
    loadState(
        *impl_->stateHolder,
        impl_->confirmDialog,
        [stateHolder = impl_->stateHolder,
         confirmDialog = impl_->confirmDialog,
         name = *impl_->persistenceSessionName,
         change = std::move(change)](bool success, Persistence::State const&)
        {
            if (!success)
                return;

            auto iter = stateHolder->stateCache().sessions.find(name);
            if (iter == stateHolder->stateCache().sessions.end())
                return;
            change(*iter->second.queueOptions);
            stateHolder->save(
                [confirmDialog](std::optional<std::string> const& error)
                {
                    if (error)
                    {
                        confirmDialog->open({
                            .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
                            .headerText = language->get("persistence", "errorSavingState"),
                            .text = fmt::format(
                                fmt::runtime(language->get("persistence", "saveFailed")), language->translate(*error)
                            ),
                            .buttons = ConfirmDialog::Button::Ok,
                        });
                    }
                }
            );
        }
    );
}

bool OperationQueue::isOnPage() const
{
    return impl_->isOnPage;
}

void OperationQueue::isOnPage(bool value)
{
    impl_->isOnPage = value;
}

bool OperationQueue::shows(Ids::OperationId const& operationId) const
{
    return impl_->findOperation(operationId) != nullptr;
}

std::vector<Ids::OperationId> OperationQueue::operationsToResume() const
{
    std::vector<Ids::OperationId> operationIds{};
    const auto add = [&operationIds](auto const& entries)
    {
        for (auto const& entry : entries)
        {
            if (entry->isInterrupted() || entry->card().unfinished() == SharedData::UnfinishedState::ToDelete)
                operationIds.push_back(entry->key());
        }
    };
    add(impl_->priorityOperations.observedValues().value());
    add(impl_->history);
    add(impl_->operations.observedValues().value());
    return operationIds;
}

void OperationQueue::onResumed(SharedData::ResumedOperations const& resumed)
{
    for (auto const& operationId : resumed.ended)
        endUnfinished(operationId);
    for (auto const& [operationId, error] : resumed.refused)
    {
        if (auto* const operation = impl_->findOperation(operationId); operation && operation->isInterrupted())
            operation->setError(error);
    }
    for (auto const& operationId : resumed.toConfirm)
    {
        if (auto* const operation = impl_->findOperation(operationId); operation && operation->isInterrupted())
            operation->card().needsConfirmation(true);
    }
    onUnfinishedOperations(resumed.canceled);
}

void OperationQueue::endUnfinished(Ids::OperationId const& operationId)
{
    auto* const operation = impl_->findOperation(operationId);
    if (!operation)
        return;
    // Its partial file is gone, a loss swallowed the report.
    if (operation->card().unfinished() == SharedData::UnfinishedState::ToDelete)
        return impl_->eraseOperation(operationId);
    if (!operation->isInterrupted())
        return;
    const auto isWithinServer = SharedData::isTransferWithinServer(operation->type());
    if (!isWithinServer && !SharedData::isArchiveTransfer(operation->type()))
        return impl_->eraseOperation(operationId);
    operation->card().unfinished(SharedData::UnfinishedState::None);
    operation->setError(
        SharedData::OperationError{
            .type = SharedData::OperationErrorType::ChannelClosed,
            .extraInfo = language->get("operationQueue", isWithinServer ? "serverCopyCannotGoOn" : "archiveCannotGoOn"),
        }
    );
    operation->state(SharedData::OperationState::Failed);
    impl_->recordFailed(operationId);
}

void OperationQueue::cancelUnfinished(
    std::vector<Ids::OperationId> operationIds,
    SharedData::PartialFilesOnCancel partialFiles
)
{
    if (operationIds.empty())
        return;
    Nui::RpcClient::callWithBackChannel(
        "Workspace::cancelUnfinished",
        lifetime_.guarded(
            [this, partialFiles, count = operationIds.size()](
                SharedData::ErrorOrSuccess<SharedData::UnfinishedOperationStates> const& answer
            )
            {
                if (!answer)
                {
                    return Log::error(
                        "Cannot cancel {} unfinished operation(s): {}", count, answer.error.value_or("unknown")
                    );
                }
                std::vector<Ids::OperationId> toDelete{};
                for (auto const& [operationId, state] : answer.operations)
                {
                    auto* const operation = impl_->findOperation(operationId);
                    // A new connection went on with it while the cancel was on its way.
                    if (operation && !operation->isCompletedState() && !operation->isInterrupted() && impl_->server)
                    {
                        const auto keeps = partialFiles == SharedData::PartialFilesOnCancel::Kept;
                        impl_->server->cancel(operationId, keeps, {}, cancelAfterLoss(operationId, keeps));
                    }
                    if (state == SharedData::UnfinishedState::ToDelete)
                        toDelete.push_back(operationId);
                }
                onUnfinishedOperations(answer.operations);
                if (impl_->server)
                    discardKept(std::move(toDelete));
            }
        ),
        impl_->workspaceId,
        operationIds,
        partialFiles
    );
}

void OperationQueue::onUnfinishedOperations(std::vector<SharedData::UnfinishedOperationState> const& operations)
{
    for (auto const& operation : operations)
        showUnfinished(operation);
    Nui::globalEventContext.executeActiveEventsImmediately();
}

void OperationQueue::showUnfinished(SharedData::UnfinishedOperationState const& unfinished)
{
    using SharedData::UnfinishedState;
    auto* const operation = impl_->findOperation(unfinished.operationId);
    if (!operation || operation->card().unfinished() == UnfinishedState::None)
        return;
    // The connection that queues it cancels it then, and its end says so.
    if (unfinished.state == UnfinishedState::Resuming || unfinished.state == UnfinishedState::Interrupted)
        return;
    if (operation->isInterrupted())
        showCanceled(*operation, unfinished.state);
    else if (unfinished.state == UnfinishedState::None)
        impl_->eraseOperation(unfinished.operationId);
    else
        operation->card().unfinished(unfinished.state);
}

void OperationQueue::onOperationWaits(SharedData::OperationWaits const& waits)
{
    auto* const operation = impl_->findOperation(waits.operationId);
    if (!operation)
        return;
    using Awaited = OperationCardInterface::Awaited;
    operation->card().waitsFor(
        waits.waits ? std::optional{Awaited{.source = waits.source, .state = waits.state}} : std::nullopt
    );
    Nui::globalEventContext.executeActiveEventsImmediately();
}

void OperationQueue::closeMenus()
{
    impl_->cancelMenu.close();
}

Nui::ElementRenderer OperationQueue::makeRegularLiveList()
{
    using namespace Nui::Elements;
    using namespace Nui::Attributes;
    using Nui::Elements::div;

    // Resolve the card element (and its op id) for an arbitrary event target
    // by walking up through `closest("[data-op-id]")`.  Mirrors the resolver
    // in flavor_implementation.cpp:79-88.
    auto resolveCard = [](Nui::val target) -> std::pair<Nui::val, std::string>
    {
        if (target.isNull() || target.isUndefined())
            return {Nui::val::null(), {}};
        auto node = target.call<Nui::val>("closest", std::string{"[data-op-id]"});
        if (node.isNull() || node.isUndefined())
            return {Nui::val::null(), {}};
        auto attr = node.call<Nui::val>("getAttribute", std::string{"data-op-id"});
        if (attr.isNull() || attr.isUndefined())
            return {Nui::val::null(), {}};
        return {std::move(node), attr.as<std::string>()};
    };

    // Look up an op's current index in the live regular queue.  Returns -1
    // if the op completed/was removed between drag start and drop.
    auto findIndex = [this](std::string const& opId) -> int
    {
        auto const& deque = impl_->operations.observedValues().value();
        for (std::size_t idx = 0; idx < deque.size(); ++idx)
        {
            if (deque[idx]->key().value() == opId)
                return static_cast<int>(idx);
        }
        return -1;
    };

    return div{
        // `opq-reorderable` marks this list as the only surface where drag and
        // kick-to-top are valid.  Failed / Priority / history pages all reuse
        // .opq-regular-list for their grid layout, but those surfaces must NOT
        // show the affordance — the CSS gate uses .opq-reorderable to scope it.
        class_ = "opq-regular-list opq-reorderable",
        // Delegated drag handlers — one set for the entire list, regardless
        // of card count.  Each handler resolves the affected card via
        // resolveCard().  This is the "many items" optimization the user
        // pointed at in icon_flavor.cpp.
        "dragstart"_event =
            [this, resolveCard](Nui::WebApi::DragEvent event)
        {
            if (!impl_->paused.value())
            {
                event.val().call<void>("preventDefault");
                return;
            }
            auto [el, opId] = resolveCard(event.val()["target"]);
            if (opId.empty())
            {
                event.val().call<void>("preventDefault");
                return;
            }
            auto dt = event.val()["dataTransfer"];
            if (dt.isNull() || dt.isUndefined())
                return;
            dt.call<void>("setData", std::string{"text/plain"}, opId);
            dt.set("effectAllowed", std::string{"move"});
            // Visual cue on the dragged card itself (separate from drop target).
            el["classList"].call<void>("add", std::string{"opq-dragging"});
        },
        "dragend"_event =
            [this, resolveCard](Nui::WebApi::DragEvent event)
        {
            // Always clear visuals — fires whether the drop succeeded or not.
            auto [el, _opId] = resolveCard(event.val()["target"]);
            if (!el.isNull() && !el.isUndefined())
                el["classList"].call<void>("remove", std::string{"opq-dragging"});
            impl_->clearDragHover();
        },
        "dragover"_event =
            [this, resolveCard](Nui::WebApi::DragEvent event)
        {
            if (!impl_->paused.value())
                return;
            // Always preventDefault on dragover or the drop event will not fire.
            event.val().call<void>("preventDefault");
            auto [el, _opId] = resolveCard(event.val()["target"]);
            if (el.isNull() || el.isUndefined())
            {
                impl_->clearDragHover();
                return;
            }
            const auto rect = el.call<Nui::val>("getBoundingClientRect");
            const auto top = rect["top"].as<double>();
            const auto height = rect["height"].as<double>();
            const auto y = event.val()["clientY"].as<double>();
            const bool below = (y - top) > (height * 0.5);
            impl_->setDragHover(std::move(el), below);
        },
        "dragleave"_event =
            [this](Nui::WebApi::DragEvent event)
        {
            // Only clear when leaving the list container as a whole (not when
            // moving between cards inside it).  Same guard as
            // flavor_implementation.cpp:144-153.
            auto related = event.val()["relatedTarget"];
            auto current = event.val()["currentTarget"];
            if (!related.isNull() && !related.isUndefined() && !current.isNull() && !current.isUndefined() &&
                current.call<bool>("contains", related))
            {
                return;
            }
            impl_->clearDragHover();
        },
        "drop"_event =
            [this, resolveCard, findIndex](Nui::WebApi::DragEvent event)
        {
            if (!impl_->paused.value())
                return;
            event.val().call<void>("preventDefault");

            auto dt = event.val()["dataTransfer"];
            std::string draggedId;
            if (!dt.isNull() && !dt.isUndefined())
            {
                draggedId = dt.call<Nui::val>("getData", std::string{"text/plain"}).as<std::string>();
            }

            const bool below = impl_->currentHoverBelow;
            impl_->clearDragHover();

            if (draggedId.empty())
                return;

            auto [_el, targetId] = resolveCard(event.val()["target"]);
            if (targetId.empty() || targetId == draggedId)
                return;

            const int oldIndex = findIndex(draggedId);
            const int targetIndex = findIndex(targetId);
            if (oldIndex < 0 || targetIndex < 0)
                return;

            // Translate (above|below target) into an absolute desired index.
            // Compensates for the deque shrinking by one when oldIndex < targetIndex.
            int newIndex = below ? (targetIndex + 1) : targetIndex;
            if (oldIndex < newIndex)
                newIndex -= 1;

            const int size = static_cast<int>(impl_->operations.observedValues().value().size());
            if (newIndex < 0)
                newIndex = 0;
            if (newIndex >= size)
                newIndex = size - 1;
            if (newIndex == oldIndex)
                return;

            requestMoveOperation(Ids::makeOperationId(draggedId), static_cast<std::size_t>(newIndex));
        },
    }(impl_->operations.observedValues().map(
        [](auto, auto const& element)
        {
            return (*element)();
        }
    ));
}

Nui::ElementRenderer OperationQueue::operator()()
{
    using namespace Nui::Elements;
    using namespace Nui::Attributes;
    using Nui::Elements::div;
    using Nui::Elements::span;
    namespace Snc = ScriptNuiComponents;

    auto makeSummaryText = [this]() -> std::string
    {
        return fmt::format(
            fmt::runtime(language->get("operationQueue", "totalOperations")),
            static_cast<int>(
                impl_->operations.observedValues().value().size() +
                impl_->priorityOperations.observedValues().value().size() + impl_->history.size()
            )
        );
    };

    const auto cancelAllMenuAnchorId = fmt::format("opq-cancel-all-more-{}", static_cast<void const*>(this));

    // clang-format off
    return div{
        TEST_ID("operation-queue")
        class_ = "operation-queue",
        // Single source of truth for "kick-to-top + drag are active".  Optional
        // returning nullopt removes the attribute entirely so CSS rules like
        // `.operation-queue[data-paused] .op-kick-up` only match while paused.
        // Avoids putting an Observed<bool> on every card.
        "data-paused"_attr = observe(impl_->paused).generate([this]() -> std::optional<std::string> {
            if (impl_->paused.value())
                return std::optional<std::string>{"true"};
            return std::nullopt;
        }),
        "data-unsafe-fast"_attr = observe(*impl_->unsafeFast).generate([this]() -> std::optional<std::string> {
            if (impl_->unsafeFast->value())
                return std::optional<std::string>{"true"};
            return std::nullopt;
        }),
        tabIndex = 0,
        "keydown"_event = [this](Nui::WebApi::KeyboardEvent event) {
            const auto key = event.key();
            if (key != "PageUp" && key != "PageDown")
                return;
            const auto total = impl_->pageCount.value();
            if (total <= 1)
                return;
            event.stopPropagation();
            event.preventDefault();
            const int current = impl_->currentPage.value();
            const int next = key == "PageDown"
                ? std::min(total - 1, current + 1)
                : std::max(0, current - 1);
            if (next == current)
                return;
            impl_->followLive = (next == total - 1);
            impl_->currentPage = next;
            Nui::globalEventContext.executeActiveEventsImmediately();
        },
    }(
        header{
            class_ = "opq-controls"
        }(
            Snc::button({
                // Label and icon derive from the same observed so they flip in the same update.
                .text = Nui::observe(impl_->paused).generate([](bool paused) -> std::string {
                    return paused ? language->get("operationQueue", "continue")
                                  : language->get("operationQueue", "pause");
                }),
                .icon = [this]() -> Nui::ElementRenderer {
                    return fragment(
                        observe(impl_->paused).generate([](bool paused)
                        {
                            if (paused)
                                return Svgs::play();
                            return Svgs::pause();
                        })
                    );
                }(),
                .attributes = {
                    onClick = [this](){
                        setPaused(!impl_->paused.value());
                    }
                },
            }),
            Snc::splitButton({
                .text = language->getObserved("operationQueue", "cancelAll"),
                .dropdownAttributes = {
                    id = cancelAllMenuAnchorId,
                },
                .onClick = [this](Nui::WebApi::MouseEvent const&) {
                    askBackendToCancelAll();
                },
                .onDropdownClick = [this, cancelAllMenuAnchorId](Nui::WebApi::MouseEvent const& event) {
                    // The outside click listener of the menu opened before would close this one at once.
                    event.val().call<void>("stopPropagation");
                    openCancelMenu(cancelAllMenuAnchorId, true, [this](bool keepPartialFiles) {
                        askBackendToCancelAll(
                            keepPartialFiles ? CancelAll::Variant::KeepingPartialFiles
                                             : CancelAll::Variant::DeletingPartialFiles
                        );
                    });
                },
                .dropdownTitle = language->get("operationQueue", "moreCancelOptions"),
                .dropdown = impl_->offersToKeepPartialFiles,
            }),
            impl_->cancelMenu(),
            impl_->transferLimit(),
            // Conditional render: avoid creating the button in the DOM until
            // a minimize actually happens.  If we instead toggled visibility
            // via `style=display:none`, the button's shine-color `style` and
            // the visibility `style` would both bind to the element's `style`
            // attribute and the last-wins merge clobbered `display:none`,
            // leaving the button visible on page load.
            fragment(
                observe(impl_->minimizedSyncVisible),
                [this]() -> Nui::ElementRenderer {
                    if (!impl_->minimizedSyncVisible.value())
                        return Nui::nil();
                    namespace Snc = ScriptNuiComponents;
                    return Snc::button({
                        .text = language->getObserved("operationQueue", "resumeMinimizedSync"),
                        .icon = Ui5Icons::synchronize(),
                        .attributes = {
                            style = "align-self: stretch;",
                            Nui::Attributes::title = language->get("operationQueue", "restoreMinimizedSyncTitle"),
                            onClick = [this]() {
                                if (impl_->minimizedSyncRestore)
                                    impl_->minimizedSyncRestore();
                            },
                        },
                        .styleVariant = Snc::StyleVariant::Regular,
                        .shine = Snc::ShineOptions{
                            .trigger = &impl_->minimizedSyncShine,
                            .color = "rgba(80, 220, 120, 0.9)",
                        },
                    });
                }
            ),
            div{
                class_ = "opq-summary"
            }(
                observe(impl_->operations.observedValues(), impl_->priorityOperations.observedValues())
                    .generate(makeSummaryText)
            )
        ),
        // Tab bar — Queue (live + history via pagination) vs Failed vs Priority.
        // Priority lives in its own tab (rather than on top of the live page)
        // because it's intentionally non-reorderable — keeping it on the same
        // surface as the drag-reorderable regular queue would be confusing UX.
        div{class_ = "opq-tabs"}(
            div{
                class_ = observe(impl_->activeTab).generate([this]() {
                    return std::string{"opq-tab"} + (impl_->activeTab.value() == 0 ? " selected" : "");
                }),
                onClick = [this](Nui::val) { impl_->activeTab = 0; },
            }(span{}(language->getObserved("operationQueue", "tabQueue"))),
            div{
                class_ = observe(impl_->activeTab).generate([this]() {
                    return std::string{"opq-tab"} + (impl_->activeTab.value() == 2 ? " selected" : "");
                }),
                onClick = [this](Nui::val) { impl_->activeTab = 2; },
            }(span{}(language->getObserved("operationQueue", "tabPriority")))
            ,
            div{
                class_ = observe(impl_->activeTab).generate([this]() {
                    return std::string{"opq-tab"} + (impl_->activeTab.value() == 1 ? " selected" : "");
                }),
                onClick = [this](Nui::val) { impl_->activeTab = 1; },
            }(
                span{}(language->getObserved("operationQueue", "tabFailed")),
                span{class_ = "opq-tab-count"}(
                    observe(impl_->failed).generate([this]() {
                        return fmt::format("{}", impl_->failed.value().size());
                    })
                )
            )
        ),
        // Pagination bar — hidden when pageCount == 1 or when Failed tab is active.
        div{
            class_ = observe(impl_->activeTab, impl_->pageCount).generate([this]() {
                const bool hidden = impl_->activeTab.value() != 0 || impl_->pageCount.value() <= 1;
                return std::string{"opq-pagination-host"} + (hidden ? " hidden" : "");
            }),
        }(
            Snc::pagination({
                .pageCount = &impl_->pageCount,
                .currentPage = &impl_->currentPage,
                .onPageChange = [this](int newPage) {
                    // Auto-follow live only while the user is viewing the live
                    // page; clicking any history page opts them out until they
                    // return to the live page.
                    impl_->followLive = (newPage == impl_->pageCount.value() - 1);
                    impl_->currentPage = newPage;
                    Nui::globalEventContext.executeActiveEventsImmediately();
                },
                .liveLabel = language->get("operationQueue", "livePage"),
            })
        ),
        // Main content — switches between live regular-queue page, a static
        // history-page slice, the Failed tab, or the new Priority tab.
        div{
            class_ = "opq-list"
        }(
            // Only subscribe to tab + paging state here.  `failed` and
            // `priorityOperations` mutations must NOT tear down the live
            // regular-queue ranges below, or every new addition would wipe
            // the live list and re-create all card nodes.
            Nui::observe(impl_->activeTab, impl_->currentPage, impl_->pageCount),
            [this]() -> Nui::ElementRenderer
            {
                if (impl_->activeTab.value() == 1)
                {
                    // Failed tab: render the current snapshot.  We pass the
                    // Observed deque into Nui::range so Failed-list updates
                    // diff incrementally while the user is viewing this tab.
                    return div{class_ = "opq-regular-list"}(
                        Nui::range(impl_->failed),
                        [](long long, auto const& entry) -> Nui::ElementRenderer {
                            return (*entry)();
                        }
                    );
                }

                if (impl_->activeTab.value() == 2)
                {
                    // Priority tab: non-reorderable.  Cards still render with
                    // the kick-to-top button DOM, but no handler is installed
                    // (see onOperationAdded) and CSS hides the button on this
                    // surface via .opq-priority-list .op-kick-up { display:none }.
                    return div{class_ = "opq-priority-list"}(
                        Nui::range(impl_->priorityOperations.observedValues()),
                        [](long long, auto const& element) -> Nui::ElementRenderer {
                            return (*element)();
                        }
                    );
                }

                const int page = impl_->currentPage.value();
                const int pageMax = impl_->pageCount.value() - 1;

                if (page >= pageMax)
                {
                    // Live regular-queue page.  Drag handlers are delegated at
                    // this list level (not per-card) — see icon_flavor.cpp /
                    // flavor_implementation.cpp for the same pattern in the
                    // file explorer.  This keeps DnB cost O(1) regardless of
                    // queue size.
                    return makeRegularLiveList();
                }

                // History page: static slice of evicted cards.  Not reorderable;
                // the .opq-regular-list class still applies but no draggable
                // attribute is set on history cards' wrapping (the cards
                // themselves carry draggable=true but the parent has no drag
                // handler so it fizzles).
                const int pageSize = std::max(1, impl_->liveQueuePageSize);
                const int begin = page * pageSize;
                const int end = std::min(begin + pageSize, static_cast<int>(impl_->history.size()));
                std::vector<Nui::ElementRenderer> cards;
                cards.reserve(static_cast<std::size_t>(std::max(0, end - begin)));
                for (int idx = begin; idx < end; ++idx)
                    cards.push_back((*impl_->history[idx])());
                return div{class_ = "opq-regular-list"}(
                    Nui::range(std::move(cards)),
                    [](long long, auto const& card) -> Nui::ElementRenderer { return card; }
                );
            }
        ),
        // Footer
        div{
            class_ = "opq-footer"
        }(
            Snc::switch_({
                .isChecked = impl_->autoClean,
                .onChange = [this](bool doClean, auto const&) {
                    changeAutoClean(doClean);
                },
                .dontUpdateValue = true,
            }),
            div{
                style = "font-size: 14px; color: var(--color);"
            }(language->getObserved("operationQueue", "autoCleanCompleted")),
            Snc::switch_({
                .isChecked = impl_->unsafeFast,
                .colorActive = "var(--script-nui-components-toast-warning, #e0a02e)",
                .onChange = [this](bool enable, auto const&) {
                    changeUnsafeFast(enable);
                },
                .dontUpdateValue = true,
            }),
            div{
                class_ = "opq-unsafe-fast-label",
                Nui::Attributes::title = language->get("operationQueue", "unsafeFastTitle"),
            }(language->getObserved("operationQueue", "unsafeFast"))
        )
    );
    // clang-format on
}

