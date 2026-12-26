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
     * @brief Shows @p operation as canceled ahead of its completion, with what the completion will say of its partial
     *        files in @p keepsPartialFiles, so the card does not show the other outcome until then.
     * @return False for an operation that ended already: a completion that came first said what became of it.
     */
    bool showCanceled(DisplayedOperation& operation, bool keepsPartialFiles)
    {
        if (operation.isCompletedState())
            return false;
        operation.card().keptPartialFiles(keepsPartialFiles);
        operation.state(SharedData::OperationState::Canceled);
        return true;
    }
}

struct OperationQueue::Implementation
{
    Persistence::StateHolder* stateHolder;
    FrontendEvents* events;
    std::optional<std::string> persistenceSessionName;
    Ids::SessionId sessionId;
    bool isConnectionLost{false};
    ConfirmDialog* confirmDialog;
    std::shared_ptr<FileEngine> fileEngine;
    std::function<void(SideOrigin)> refreshSides;

    std::vector<Nui::RpcClient::AutoUnregister> onUpdate;
    Nui::Observed<bool> paused{true};
    /** @brief The profile starts the queue of every connection paused, the backend creates it paused. */
    bool startsPaused{true};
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
    // Keyed by operationId.value(); used for per-operation sync scan progress events.
    std::unordered_map<std::string, std::function<void(SharedData::ScanProgress const&)>> syncScanProgressCallbacks;

    // Keyed by syncSessionId.value(); routes the backend's phase-done / diff-progress
    // streams to the provider.  Cleared via @ref clearSyncSessionRouting.
    struct SyncSessionRouting
    {
        std::array<Ids::OperationId, 2> scanIds{}; // [0]=remote, [1]=local
        std::function<void(bool isLocal)> onScanPhaseDone;
        std::function<void(std::string const& reason)> onScanFailed;
        std::function<void(std::uint64_t)> onDiffProgress;
    };
    std::unordered_map<std::string, SyncSessionRouting> syncSessionRouting;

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
                .keptPartialFiles = operation.keptPartialFiles(),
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

    Implementation(
        Persistence::StateHolder* stateHolder,
        FrontendEvents* events,
        std::optional<std::string> persistenceSessionName,
        ConfirmDialog* confirmDialog,
        std::function<void(SideOrigin)> refreshSides,
        std::function<void(TransferLimit::Limits const&)> onTransferLimitChange
    )
        : stateHolder{stateHolder}
        , events{events}
        , persistenceSessionName{std::move(persistenceSessionName)}
        , sessionId{}
        , confirmDialog{confirmDialog}
        , fileEngine{nullptr}
        , refreshSides{std::move(refreshSides)}
        , onUpdate{}
        , operations{}
        , autoCleanTimer{}
        , transferLimit{{
              .id = fmt::format("{}", static_cast<void const*>(this)),
              .onChange = std::move(onTransferLimitChange),
          }}
    {}
};

OperationQueue::OperationQueue(
    Persistence::StateHolder* stateHolder,
    FrontendEvents* events,
    std::optional<std::string> persistenceSessionName,
    Persistence::QueueOptions const& queueOptions,
    ConfirmDialog* confirmDialog,
    std::function<void(SideOrigin)> refreshSides
)
    : impl_{
          std::make_unique<Implementation>(
              stateHolder,
              events,
              std::move(persistenceSessionName),
              confirmDialog,
              std::move(refreshSides),
              [this](TransferLimit::Limits const& limits) {
                  changeTransferLimit(limits);
              }
          ),
      }
{
    impl_->startsPaused = queueOptions.startInPausedState.value_or(true);
    impl_->paused = impl_->startsPaused;
    *impl_->autoClean = queueOptions.autoRemoveCompletedOperations.value_or(false);
    impl_->liveQueuePageSize = std::clamp(queueOptions.liveQueuePageSize.value_or(200), 1, 1000);
    impl_->transferLimit.limits({
        .enabled = queueOptions.transferLimitEnabled.value_or(false),
        .download = TransferLimit::storedRate(queueOptions.downloadLimitKibibytesPerSecond),
        .upload = TransferLimit::storedRate(queueOptions.uploadLimitKibibytesPerSecond),
    });

    Nui::setInterval(
        1000,
        [this]()
        {
            if (impl_->autoClean->value() && (!impl_->operations.empty() || !impl_->priorityOperations.empty()))
            {
                auto now = std::chrono::steady_clock::now();
                bool anyRemoved = false;

                auto cleanFront = [&](auto& queue)
                {
                    // The ended cards at the front whose time is up go. A card that kept its partial files waits for
                    // the user to continue or discard them, without holding up the ones behind it.
                    std::vector<Ids::OperationId> expired;
                    for (auto const& entry : queue.observedValues().value())
                    {
                        if (!entry->isCompletedState())
                            break;
                        if (entry->keptPartialFiles())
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
                        if (!entry->isCompletedState() || entry->keptPartialFiles())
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
        },
        [this](Nui::TimerHandle&& handle)
        {
            impl_->autoCleanTimer = std::move(handle);
        }
    );
    LocalOperationRouter::instance().attach(*this);
}

OperationQueue::~OperationQueue()
{
    LocalOperationRouter::instance().detach(*this);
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

    auto doCancel = [this,
                        operationId = operation.operationId(),
                        isLocal = SharedData::isLocalOperation(operation.type()),
                        keepPartialFiles]()
    {
        auto onCanceled = lifetime_.guarded(
            [this, operationId, keepPartialFiles](SharedData::ErrorOrSuccess<> const& result)
            {
                if (!result)
                {
                    return Log::error(
                        "Failed to cancel operation id {}: {}", operationId.value(), result.error.value()
                    );
                }

                auto* operation = impl_->findOperation(operationId);
                if (operation &&
                    showCanceled(*operation, operation->card().keepsPartialFilesOnCancel(keepPartialFiles)))
                    operation->card().reveal();
                Nui::globalEventContext.executeActiveEventsImmediately();
            }
        );
        if (isLocal)
            Nui::RpcClient::callWithBackChannel("LocalOperationQueue::cancel", std::move(onCanceled), operationId);
        else
            Nui::RpcClient::callWithBackChannel(
                fmt::format("OperationQueue::{}::cancel", impl_->sessionId.value()),
                std::move(onCanceled),
                operationId,
                keepPartialFiles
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

void OperationQueue::deactivate()
{
    impl_->fileEngine.reset();
    impl_->sessionId = {};
    // The queue of the next connection starts without it.
    *impl_->unsafeFast = false;
}

void OperationQueue::loseConnection()
{
    impl_->isConnectionLost = true;
}

bool OperationQueue::isConnected() const
{
    return isActive() && !impl_->isConnectionLost;
}

std::shared_ptr<FileEngine> OperationQueue::fileEngine() const
{
    return impl_->fileEngine;
}

void OperationQueue::activate(std::shared_ptr<FileEngine> fileEngine, Ids::SessionId sessionId)
{
    impl_->fileEngine = std::move(fileEngine);
    impl_->sessionId = std::move(sessionId);
    impl_->isConnectionLost = false;

    impl_->onUpdate.push_back(
        Nui::RpcClient::autoRegisterFunction(
            fmt::format("OperationQueue::{}::onOperationAdded", impl_->sessionId.value()),
            [this](SharedData::OperationAdded const& added)
            {
                onOperationAdded(added);
            }
        )
    );

    impl_->onUpdate.push_back(
        Nui::RpcClient::autoRegisterFunction(
            fmt::format("OperationQueue::{}::onDownloadProgress", impl_->sessionId.value()),
            [this](SharedData::TransferProgress const& progress)
            {
                onDownloadProgress(progress);
            }
        )
    );

    impl_->onUpdate.push_back(
        Nui::RpcClient::autoRegisterFunction(
            fmt::format("OperationQueue::{}::onUploadProgress", impl_->sessionId.value()),
            [this](SharedData::TransferProgress const& progress)
            {
                onUploadProgress(progress);
            }
        )
    );

    impl_->onUpdate.push_back(
        Nui::RpcClient::autoRegisterFunction(
            fmt::format("OperationQueue::{}::onArchiveDownloadProgress", impl_->sessionId.value()),
            [this](SharedData::TransferProgress const& progress)
            {
                onArchiveDownloadProgress(progress);
            }
        )
    );

    impl_->onUpdate.push_back(
        Nui::RpcClient::autoRegisterFunction(
            fmt::format("OperationQueue::{}::onArchiveUploadProgress", impl_->sessionId.value()),
            [this](SharedData::TransferProgress const& progress)
            {
                onArchiveUploadProgress(progress);
            }
        )
    );

    impl_->onUpdate.push_back(
        Nui::RpcClient::autoRegisterFunction(
            fmt::format("OperationQueue::{}::onBulkDownloadProgress", impl_->sessionId.value()),
            [this](SharedData::BulkProgress const& progress)
            {
                onBulkDownloadProgress(progress);
            }
        )
    );

    impl_->onUpdate.push_back(
        Nui::RpcClient::autoRegisterFunction(
            fmt::format("OperationQueue::{}::onBulkUploadProgress", impl_->sessionId.value()),
            [this](SharedData::BulkProgress const& progress)
            {
                onBulkUploadProgress(progress);
            }
        )
    );

    impl_->onUpdate.push_back(
        Nui::RpcClient::autoRegisterFunction(
            fmt::format("OperationQueue::{}::onScanProgress", impl_->sessionId.value()),
            [this](SharedData::ScanProgress const& progress)
            {
                onScanProgress(progress);
            }
        )
    );

    impl_->onUpdate.push_back(
        Nui::RpcClient::autoRegisterFunction(
            fmt::format("OperationQueue::{}::onLocalScanProgress", impl_->sessionId.value()),
            [this](SharedData::ScanProgress const& progress)
            {
                onScanProgress(progress);
            }
        )
    );

    impl_->onUpdate.push_back(
        Nui::RpcClient::autoRegisterFunction(
            fmt::format("OperationQueue::{}::onDeleteProgress", impl_->sessionId.value()),
            [this](SharedData::BulkDeleteProgress const& result)
            {
                onDeleteProgress(result);
            }
        )
    );

    impl_->onUpdate.push_back(
        Nui::RpcClient::autoRegisterFunction(
            fmt::format("OperationQueue::{}::onOperationCompleted", impl_->sessionId.value()),
            [this](Nui::val val)
            {
                onOperationCompleted(std::move(val));
            }
        )
    );

    impl_->onUpdate.push_back(
        Nui::RpcClient::autoRegisterFunction(
            fmt::format("OperationQueue::{}::onOperationsReordered", impl_->sessionId.value()),
            [this](SharedData::OperationsReordered const& evt)
            {
                onOperationsReordered(evt);
            }
        )
    );

    impl_->onUpdate.push_back(
        Nui::RpcClient::autoRegisterFunction(
            fmt::format("OperationQueue::{}::onSyncScanPhaseDone", impl_->sessionId.value()),
            [this](std::string const& sessionIdString, bool isLocal)
            {
                const auto routingIt = impl_->syncSessionRouting.find(sessionIdString);
                if (routingIt == impl_->syncSessionRouting.end())
                    return;
                // The per-operation progress entry for this side is no longer interesting.
                const auto& scanId = routingIt->second.scanIds[isLocal ? 1 : 0];
                impl_->syncScanProgressCallbacks.erase(scanId.value());
                if (routingIt->second.onScanPhaseDone)
                    routingIt->second.onScanPhaseDone(isLocal);
            }
        )
    );

    impl_->onUpdate.push_back(
        Nui::RpcClient::autoRegisterFunction(
            fmt::format("OperationQueue::{}::onSyncScanFailed", impl_->sessionId.value()),
            [this](std::string const& sessionIdString, bool isLocal, std::string const& reason)
            {
                const auto routingIt = impl_->syncSessionRouting.find(sessionIdString);
                if (routingIt == impl_->syncSessionRouting.end())
                    return;
                Log::error("Sync scan of the {} side failed: {}", isLocal ? "local" : "remote", reason);
                for (auto const& scanId : routingIt->second.scanIds)
                    impl_->syncScanProgressCallbacks.erase(scanId.value());
                if (routingIt->second.onScanFailed)
                    routingIt->second.onScanFailed(reason);
            }
        )
    );

    impl_->onUpdate.push_back(
        Nui::RpcClient::autoRegisterFunction(
            fmt::format("OperationQueue::{}::onSyncDiffProgress", impl_->sessionId.value()),
            [this](std::string const& sessionIdString, std::string const& comparedString)
            {
                const auto routingIt = impl_->syncSessionRouting.find(sessionIdString);
                if (routingIt == impl_->syncSessionRouting.end())
                    return;
                if (!routingIt->second.onDiffProgress)
                    return;
                std::uint64_t compared = 0;
                try
                {
                    compared = std::stoull(comparedString);
                }
                catch (std::exception const&)
                {
                    return;
                }
                routingIt->second.onDiffProgress(compared);
            }
        )
    );

    Nui::RpcClient::callWithBackChannel(
        fmt::format("OperationQueue::{}::isPaused", impl_->sessionId.value()),
        lifetime_.guarded(
            [this](SharedData::ErrorOrSuccess<SharedData::IsPaused> const& result)
            {
                onIsPaused(result);
            }
        )
    );

    Nui::RpcClient::callWithBackChannel(
        fmt::format("OperationQueue::{}::unsafeFastMode", impl_->sessionId.value()),
        lifetime_.guarded(
            [this](SharedData::ErrorOrSuccess<SharedData::UnsafeFastModeState> const& result)
            {
                onUnsafeFastMode(result);
            }
        )
    );

    // The connect request carries no queue options, so the limit of the server reaches the backend here.
    sendTransferLimit(impl_->transferLimit.limits());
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
            card->allowOverwrite(added.allowOverwrite.value_or(false));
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
            card->allowOverwrite(added.allowOverwrite.value_or(false));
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
                added.type == SharedData::OperationType::Delete ? added.remotePath.value_or(Paths::RemotePath{})
                                                                : Paths::RemotePath{},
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
                Paths::RemotePath{},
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
            continueKept(opId);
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
    });
    // A continuation comes back under the id of the card that kept its partial files and takes its place.
    if (auto* kept = impl_->findOperation(added.operationId); kept && kept->keptPartialFiles())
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

void OperationQueue::onLocalCopyProgress(SharedData::BulkProgress const& progress)
{
    auto* operation = impl_->findProgressing(progress.operationId);
    if (!operation)
    {
        Log::error("Received local copy progress for unknown operation id: {}", progress.operationId.value());
        return;
    }
    if (!SharedData::isLocalTransfer(operation->type()))
    {
        Log::error(
            "Received local copy progress for operation id: {} which is no local copy", progress.operationId.value()
        );
        return;
    }
    if (auto* card = operation->getCardSpecifically<DisplayedBulkOperation>(); card)
        card->setProgress(progress);
}

void OperationQueue::onDownloadProgress(SharedData::TransferProgress const& progress)
{
    auto* operation = impl_->findProgressing(progress.operationId);
    if (!operation)
    {
        Log::error("Received download progress for unknown operation id: {}", progress.operationId.value());
        return;
    }
    if (operation->type() != SharedData::OperationType::Download)
    {
        Log::error(
            "Received download progress for operation id: {} which is not a download", progress.operationId.value()
        );
        return;
    }
    auto* card = operation->getCardSpecifically<DisplayedTransferOperation>();
    if (!card)
    {
        Log::error(
            "Received download progress for operation id: {} which has no download renderer",
            progress.operationId.value()
        );
        return;
    }
    card->setProgress(progress);
    {
        const auto cbIt = impl_->transferProgressCallbacks.find(progress.operationId.value());
        if (cbIt != impl_->transferProgressCallbacks.end() && progress.max > progress.min)
            cbIt->second(static_cast<double>(progress.current - progress.min) / (progress.max - progress.min));
    }
}

void OperationQueue::onScanProgress(SharedData::ScanProgress const& progress)
{
    // Route to any registered per-operation callback (e.g. from enqueueSyncScans).
    {
        const auto cbIt = impl_->syncScanProgressCallbacks.find(progress.operationId.value());
        if (cbIt != impl_->syncScanProgressCallbacks.end())
            cbIt->second(progress);
    }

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

void OperationQueue::onBulkDownloadProgress(SharedData::BulkProgress const& progress)
{
    // Log::debug("Received bulk download progress for operation id: {}.", progress.operationId.value());

    auto* operation = impl_->findProgressing(progress.operationId);
    if (!operation)
    {
        Log::error("Received bulk download progress for unknown operation id: {}", progress.operationId.value());
        return;
    }
    if (operation->type() != SharedData::OperationType::BulkDownload)
    {
        Log::error(
            "Received bulk download progress for operation id: {} which is not a bulk download",
            progress.operationId.value()
        );
        return;
    }
    auto* card = operation->getCardSpecifically<DisplayedBulkOperation>();
    if (!card)
    {
        Log::error(
            "Received bulk download progress for operation id: {} which has no bulk download renderer",
            progress.operationId.value()
        );
        return;
    }
    card->setProgress(progress);
    {
        const auto cbIt = impl_->bulkProgressCallbacks.find(progress.operationId.value());
        if (cbIt != impl_->bulkProgressCallbacks.end())
            cbIt->second(progress);
    }
}

void OperationQueue::onUploadProgress(SharedData::TransferProgress const& progress)
{
    auto* operation = impl_->findProgressing(progress.operationId);
    if (!operation)
    {
        Log::error("Received upload progress for unknown operation id: {}", progress.operationId.value());
        return;
    }
    if (operation->type() != SharedData::OperationType::Upload)
    {
        Log::error(
            "Received upload progress for operation id: {} which is not an upload", progress.operationId.value()
        );
        return;
    }
    auto* renderer = operation->getCardSpecifically<DisplayedTransferOperation>();
    if (!renderer)
    {
        Log::error(
            "Received upload progress for operation id: {} which has no upload renderer", progress.operationId.value()
        );
        return;
    }
    renderer->setProgress(progress);
    {
        const auto cbIt = impl_->transferProgressCallbacks.find(progress.operationId.value());
        if (cbIt != impl_->transferProgressCallbacks.end() && progress.max > progress.min)
            cbIt->second(static_cast<double>(progress.current - progress.min) / (progress.max - progress.min));
    }
}

void OperationQueue::onArchiveDownloadProgress(SharedData::TransferProgress const& progress)
{
    auto* operation = impl_->findProgressing(progress.operationId);
    if (!operation)
    {
        Log::error("Received archive download progress for unknown operation id: {}", progress.operationId.value());
        return;
    }
    if (operation->type() != SharedData::OperationType::ArchiveDownload)
    {
        Log::error(
            "Received archive download progress for operation id: {} which is not an archive download",
            progress.operationId.value()
        );
        return;
    }
    auto* card = operation->getCardSpecifically<DisplayedTransferOperation>();
    if (!card)
    {
        Log::error(
            "Received archive download progress for operation id: {} which has no transfer renderer",
            progress.operationId.value()
        );
        return;
    }
    card->setProgress(progress);
    {
        const auto cbIt = impl_->transferProgressCallbacks.find(progress.operationId.value());
        if (cbIt != impl_->transferProgressCallbacks.end() && progress.max > progress.min)
            cbIt->second(static_cast<double>(progress.current - progress.min) / (progress.max - progress.min));
    }
}

void OperationQueue::onArchiveUploadProgress(SharedData::TransferProgress const& progress)
{
    auto* operation = impl_->findProgressing(progress.operationId);
    if (!operation)
    {
        Log::error("Received archive upload progress for unknown operation id: {}", progress.operationId.value());
        return;
    }
    if (operation->type() != SharedData::OperationType::ArchiveUpload)
    {
        Log::error(
            "Received archive upload progress for operation id: {} which is not an archive upload",
            progress.operationId.value()
        );
        return;
    }
    auto* card = operation->getCardSpecifically<DisplayedTransferOperation>();
    if (!card)
    {
        Log::error(
            "Received archive upload progress for operation id: {} which has no transfer renderer",
            progress.operationId.value()
        );
        return;
    }
    card->setProgress(progress);
    {
        const auto cbIt = impl_->transferProgressCallbacks.find(progress.operationId.value());
        if (cbIt != impl_->transferProgressCallbacks.end() && progress.max > progress.min)
            cbIt->second(static_cast<double>(progress.current - progress.min) / (progress.max - progress.min));
    }
}

void OperationQueue::onBulkUploadProgress(SharedData::BulkProgress const& progress)
{
    // Log::debug("Received bulk upload progress for operation id: {}.", progress.operationId.value());

    auto* operation = impl_->findProgressing(progress.operationId);
    if (!operation)
    {
        Log::error("Received bulk upload progress for unknown operation id: {}", progress.operationId.value());
        return;
    }
    if (operation->type() != SharedData::OperationType::BulkUpload)
    {
        Log::error(
            "Received bulk upload progress for operation id: {} which is not a bulk upload",
            progress.operationId.value()
        );
        return;
    }
    auto* renderer = operation->getCardSpecifically<DisplayedBulkOperation>();
    if (!renderer)
    {
        Log::error(
            "Received bulk upload progress for operation id: {} which has no bulk upload renderer",
            progress.operationId.value()
        );
        return;
    }
    renderer->setProgress(progress);
    {
        const auto cbIt = impl_->bulkProgressCallbacks.find(progress.operationId.value());
        if (cbIt != impl_->bulkProgressCallbacks.end())
            cbIt->second(progress);
    }
}

void OperationQueue::onOperationCompleted(Nui::val val)
{
    SharedData::OperationCompleted completed{};
    try
    {
        Nui::WebApi::Console::log(val);
        Nui::convertFromVal(val, completed);
    }
    catch (std::exception const& e)
    {
        Log::error("Failed to convert OperationCompleted: {}", e.what());
        return;
    }
    onOperationCompleted(std::move(completed));
}

void OperationQueue::onOperationCompleted(SharedData::OperationCompleted completed)
{
    Log::info("Received operation completed for operation id: {}", completed.operationId.value());
    auto* operation = impl_->findOperation(completed.operationId);
    if (!operation)
    {
        // The card of a canceled transfer may have been removed before its completion came, nothing to tell the user.
        Log::error(
            Log::Toast::Skip,
            "Received operation completed for unknown operation id: {}",
            completed.operationId.value()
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
    // A card that a cancel showed as ended already was revealed then, or belongs to a Cancel All.
    const bool endsNow = !operation->isCompletedState();
    // A cancel may have shown the card as keeping its partial files, a transfer that ended otherwise kept none.
    operation->card().keptPartialFiles(
        completed.reason == SharedData::OperationCompletionReason::Canceled && completed.keptPartialFiles
    );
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
    std::vector<Paths::LocalPath> const& targets,
    std::function<void(std::optional<std::string> const& error)> onAck
)
{
    std::vector<std::string> paths;
    paths.reserve(targets.size());
    std::ranges::transform(targets, std::back_inserter(paths), &Paths::LocalPath::toUtf8);
    Log::info("Frontend Operation Queue local delete: {} items", paths.size());

    const auto operationId = Ids::generateOperationId();
    LocalOperationRouter::instance().host(operationId, *this);
    // With a connection the delete is held while the queue of the connection is paused.
    const auto rpcName = isConnected() ? fmt::format("Session::{}::addLocalDelete", impl_->sessionId.value())
                                       : std::string{"LocalOperationQueue::addDelete"};
    Nui::RpcClient::callWithBackChannel(
        rpcName,
        [onAck = std::move(onAck), operationId](SharedData::ErrorOrSuccess<> const& result)
        {
            if (!result)
            {
                LocalOperationRouter::instance().forget(operationId);
                return onAck(result.error);
            }
            onAck(std::nullopt);
        },
        operationId.value(),
        paths
    );
}

void OperationQueue::enqueueLocalCopy(
    SharedData::LocalCopyRequest request,
    std::function<void(std::optional<std::string> const& error)> onAck
)
{
    Log::info("Frontend Operation Queue local {}: {} items", request.move ? "move" : "copy", request.entries.size());

    const auto operationId = Ids::generateOperationId();
    LocalOperationRouter::instance().host(operationId, *this);
    // With a connection the copy is held while the queue of the connection is paused.
    const auto rpcName = isConnected() ? fmt::format("Session::{}::addLocalCopy", impl_->sessionId.value())
                                       : std::string{"LocalOperationQueue::addCopy"};
    Nui::RpcClient::callWithBackChannel(
        rpcName,
        [onAck = std::move(onAck), operationId](SharedData::ErrorOrSuccess<> const& result)
        {
            if (!result)
            {
                LocalOperationRouter::instance().forget(operationId);
                return onAck(result.error);
            }
            onAck(std::nullopt);
        },
        operationId.value(),
        request
    );
}

bool OperationQueue::isActive() const
{
    return impl_->sessionId.isValid();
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

std::vector<ResumableOp> OperationQueue::snapshotInFlight()
{
    std::vector<ResumableOp> out;
    using Map = ObservedRandomAccessMap<Ids::OperationId, DisplayedOperation, std::map>;
    out.reserve(
        impl_->priorityOperations.observedValues().value().size() + impl_->operations.observedValues().value().size()
    );
    std::size_t scanned = 0;
    std::size_t skippedCompleted = 0;
    auto harvest = [&out, &scanned, &skippedCompleted](Map& container)
    {
        for (auto const& entry : container.observedValues().value())
        {
            if (!entry)
                continue;
            ++scanned;
            auto descriptor = entry->resumableDescriptor();
            if (descriptor)
                out.push_back(std::move(*descriptor));
            else if (auto kept = entry->keptDescriptor(); kept)
                out.push_back(*std::move(kept));
            else
                ++skippedCompleted;
        }
    };
    harvest(impl_->priorityOperations);
    harvest(impl_->operations);
    // A card that kept its partial files may have moved on to the history.
    for (auto const& entry : impl_->history)
    {
        if (auto kept = entry->keptDescriptor(); kept)
            out.push_back(*std::move(kept));
    }
    Log::info(
        "OperationQueue::snapshotInFlight: priority={} normal={} scanned={} skippedCompleted={} captured={}",
        impl_->priorityOperations.observedValues().value().size(),
        impl_->operations.observedValues().value().size(),
        scanned,
        skippedCompleted,
        out.size()
    );
    return out;
}

void OperationQueue::unpause()
{
    if (!impl_->paused.value())
        return;
    Nui::RpcClient::callWithBackChannel(
        fmt::format("OperationQueue::{}::pauseUnpause", impl_->sessionId.value()),
        lifetime_.guarded(
            [this](SharedData::ErrorOrSuccess<> const& result)
            {
                if (result)
                {
                    impl_->paused = false;
                    Nui::globalEventContext.executeActiveEventsImmediately();
                }
            }
        ),
        false
    );
}

void OperationQueue::openSyncSession(
    Ids::SyncSessionId syncSessionId,
    std::filesystem::path localPath,
    std::filesystem::path remotePath,
    bool respectIgnoreFiles,
    bool recursive,
    bool ignoreHidden,
    std::function<void(SharedData::ScanProgress const&)> onRemoteProgress,
    std::function<void(SharedData::ScanProgress const&)> onLocalProgress,
    std::function<void(bool)> onScanPhaseDone,
    std::function<void(std::string const&)> onScanFailed,
    std::function<void(std::uint64_t)> onDiffProgress
)
{
    if (!impl_->fileEngine)
    {
        Log::error("No file engine set for operation queue, cannot open sync session");
        return;
    }

    const auto remoteScanId = Ids::generateOperationId();
    const auto localScanId = Ids::generateOperationId();

    // Register per-operation scan-progress + per-session routing before hitting the
    // backend so no events are missed.
    impl_->syncScanProgressCallbacks[remoteScanId.value()] = std::move(onRemoteProgress);
    impl_->syncScanProgressCallbacks[localScanId.value()] = std::move(onLocalProgress);
    impl_->syncSessionRouting[syncSessionId.value()] = Implementation::SyncSessionRouting{
        .scanIds = {remoteScanId, localScanId},
        .onScanPhaseDone = std::move(onScanPhaseDone),
        .onScanFailed = std::move(onScanFailed),
        .onDiffProgress = std::move(onDiffProgress),
    };

    impl_->fileEngine->openSyncSession(
        localPath,
        remotePath,
        syncSessionId,
        remoteScanId,
        localScanId,
        respectIgnoreFiles,
        recursive,
        ignoreHidden,
        lifetime_.guarded(
            [this, syncSessionId, remoteScanId, localScanId](bool success, std::string const& info)
            {
                if (success)
                    return;
                Log::error(
                    "Failed to open sync session (remoteId={}, localId={}): {}",
                    remoteScanId.value(),
                    localScanId.value(),
                    info
                );
                // No scan runs, so neither phase would ever report back.
                const auto routingIt = impl_->syncSessionRouting.find(syncSessionId.value());
                if (routingIt != impl_->syncSessionRouting.end() && routingIt->second.onScanFailed)
                    routingIt->second.onScanFailed(info);
            }
        )
    );
}

void OperationQueue::clearSyncSessionRouting(Ids::SyncSessionId syncSessionId)
{
    const auto routingIt = impl_->syncSessionRouting.find(syncSessionId.value());
    if (routingIt == impl_->syncSessionRouting.end())
        return;
    // Drop the per-scan-operation progress entries too in case a phase-done never fired.
    for (auto const& scanId : routingIt->second.scanIds)
        impl_->syncScanProgressCallbacks.erase(scanId.value());
    impl_->syncSessionRouting.erase(routingIt);
}

void OperationQueue::recomputeSyncDiff(
    Ids::SyncSessionId syncSessionId,
    SharedData::Sync::DiffOptions options,
    SharedData::Sync::LoadedParents loadedParents,
    std::function<void(SharedData::Sync::DiffSnapshot)> onSnapshot
)
{
    if (!impl_->fileEngine)
        return;
    impl_->fileEngine->recomputeSyncDiff(
        syncSessionId, std::move(options), std::move(loadedParents), std::move(onSnapshot)
    );
}

void OperationQueue::loadSyncDiffChildren(
    Ids::SyncSessionId syncSessionId,
    SharedData::Sync::DiffSection section,
    std::string const& parentRelKey,
    std::uint64_t generation,
    std::function<void(std::vector<SharedData::Sync::DiffTreeNode>)> onResolved,
    std::function<void(std::string const&)> onRejected
)
{
    if (!impl_->fileEngine)
        return;
    impl_->fileEngine->loadSyncDiffChildren(
        syncSessionId, section, parentRelKey, generation, std::move(onResolved), std::move(onRejected)
    );
}

void OperationQueue::executeSyncSelection(
    SharedData::Sync::SyncExecutionRequest request,
    std::function<void(SharedData::Sync::SyncExecutionResult)> onResolved,
    std::function<void(std::string const&)> onRejected
)
{
    if (!impl_->fileEngine)
        return onRejected("No file engine set");
    const auto localDeleteId = request.localDeleteId;
    LocalOperationRouter::instance().host(localDeleteId, *this);
    impl_->fileEngine->executeSyncSelection(
        std::move(request),
        [onResolved = std::move(onResolved), localDeleteId](SharedData::Sync::SyncExecutionResult result)
        {
            if (result.localDeletes.empty())
                LocalOperationRouter::instance().forget(localDeleteId);
            onResolved(std::move(result));
        },
        [onRejected = std::move(onRejected), localDeleteId](std::string const& reason)
        {
            LocalOperationRouter::instance().forget(localDeleteId);
            onRejected(reason);
        }
    );
}

void OperationQueue::cancelSyncDiff(Ids::SyncSessionId syncSessionId)
{
    if (!impl_->fileEngine)
        return;
    impl_->fileEngine->cancelSyncDiff(syncSessionId);
}

void OperationQueue::closeSyncSession(Ids::SyncSessionId syncSessionId)
{
    if (!impl_->fileEngine)
        return;
    impl_->fileEngine->closeSyncSession(syncSessionId);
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
        !isActive() || (operation && SharedData::isLocalOperation(operation->type())))
        return;
    Nui::RpcClient::callWithBackChannel(
        fmt::format("OperationQueue::{}::moveOperation", impl_->sessionId.value()),
        [opId](SharedData::ErrorOrSuccess<> const& result)
        {
            if (!result)
                Log::error("moveOperation RPC failed for op {}: {}", opId.value(), result.error.value());
        },
        opId,
        static_cast<std::int32_t>(newIndex)
    );
}

void OperationQueue::onIsPaused(SharedData::ErrorOrSuccess<SharedData::IsPaused> const& result)
{
    if (result)
    {
        Log::info("Initial pause state of operation queue is: {}", result.paused ? "paused" : "running");
        impl_->paused = result.paused;
        Nui::globalEventContext.executeActiveEventsImmediately();
        if (result.paused && !impl_->startsPaused)
            unpause();
    }
    else
    {
        Log::error("Failed to get initial paused state: {}", result.error.value());
    }
}

void OperationQueue::onUnsafeFastMode(SharedData::ErrorOrSuccess<SharedData::UnsafeFastModeState> const& result)
{
    if (!result)
    {
        Log::error("Failed to get the unsafe fast mode of the operation queue: {}", result.error.value());
        return;
    }
    *impl_->unsafeFast = result.enabled;
    Nui::globalEventContext.executeActiveEventsImmediately();
}

void OperationQueue::changeUnsafeFast(bool enable)
{
    if (!isActive())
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
    Nui::RpcClient::callWithBackChannel(
        fmt::format("OperationQueue::{}::setUnsafeFastMode", impl_->sessionId.value()),
        lifetime_.guarded(
            [this, enable](SharedData::ErrorOrSuccess<> const& result)
            {
                if (!result)
                {
                    Log::error("Failed to turn the unsafe fast mode {}: {}", enable ? "on" : "off", result.error.value());
                    return;
                }
                *impl_->unsafeFast = enable;
                Nui::globalEventContext.executeActiveEventsImmediately();
            }
        ),
        enable
    );
}

void OperationQueue::togglePause()
{
    Nui::RpcClient::callWithBackChannel(
        fmt::format("OperationQueue::{}::pauseUnpause", impl_->sessionId.value()),
        lifetime_.guarded(
            [this, requestToPauseUnpauseWas = !impl_->paused.value()](SharedData::ErrorOrSuccess<> const& result)
            {
                if (result)
                {
                    Log::info("{} operation queue successfully", requestToPauseUnpauseWas ? "Paused" : "Unpaused");
                    impl_->paused = !impl_->paused.value();
                    Nui::globalEventContext.executeActiveEventsImmediately();
                }
                else
                    Log::error(
                        "Failed to {} operation queue: {}",
                        requestToPauseUnpauseWas ? "pause" : "unpause",
                        result.error.value()
                    );
            }
        ),
        !impl_->paused.value()
    );
}

void OperationQueue::askBackendToCancelAll(CancelAll::Variant variant)
{
    if (!isActive())
    {
        LocalOperationRouter::instance().cancelHostedBy(*this);
        showCancelAll(CancelAll::outcomeWithoutSession(variant, impl_->cancelAllCards()));
        Nui::globalEventContext.executeActiveEventsImmediately();
        return;
    }
    Nui::RpcClient::callWithBackChannel(
        fmt::format("OperationQueue::{}::cancelAll", impl_->sessionId.value()),
        lifetime_.guarded(
            [this,
                variant,
                before = CancelAll::cardsBefore(impl_->cancelAllCards())](SharedData::ErrorOrSuccess<> const& result)
            {
                if (result)
                {
                    Log::info("Operation queue all was canceled");
                    showCancelAll(CancelAll::outcome(variant, before, impl_->cancelAllCards()));
                    Nui::globalEventContext.executeActiveEventsImmediately();
                }
                else
                    Log::error("Failed to cancel all operation queue: {}", result.error.value());
            }
        ),
        Utility::enumToString(CancelAll::partialFilesOnCancel(variant))
    );
}

void OperationQueue::showCancelAll(CancelAll::Outcome const& outcome)
{
    const CancelAll::OperationIds removed{outcome.removed.begin(), outcome.removed.end()};
    impl_->eraseOperationsIf(
        [&removed](DisplayedOperation& operation)
        {
            return removed.contains(operation.key());
        }
    );

    std::vector<Ids::OperationId> canceled{};
    canceled.reserve(outcome.canceled.size());
    for (auto const& card : outcome.canceled)
    {
        canceled.push_back(card.operationId);
        if (auto* operation = impl_->findOperation(card.operationId))
            showCanceled(*operation, card.keepsPartialFiles);
    }
    // The local operations among them are not in the queue of the session, their cards hear of the end as well.
    LocalOperationRouter::instance().cancelShownIn(*this, canceled);

    forgetKeptInBackend(outcome.forgotten);
    discardKept(outcome.discarded);
}

void OperationQueue::forgetKeptInBackend(std::vector<Ids::OperationId> operationIds)
{
    if (operationIds.empty())
        return;
    const auto count = operationIds.size();
    if (isActive())
    {
        Nui::RpcClient::callWithBackChannel(
            fmt::format("OperationQueue::{}::forgetKept", impl_->sessionId.value()),
            [count](SharedData::ErrorOrSuccess<> const& result)
            {
                if (!result)
                    Log::error("Cannot forget {} canceled transfer(s): {}", count, result.error.value());
            },
            std::move(operationIds)
        );
        return;
    }
    Nui::val ids = Nui::val::array();
    for (auto const& operationId : operationIds)
        ids.call<void>("push", operationId.value());
    Nui::val parameters = Nui::val::object();
    parameters.set("operationIds", ids);
    Nui::RpcClient::callWithBackChannel(
        "SessionManager::forgetKeptTransfers",
        [count](Nui::val reply)
        {
            if (reply.hasOwnProperty("error"))
                Log::error("Cannot forget {} canceled transfer(s): {}", count, reply["error"].as<std::string>());
        },
        parameters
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

void OperationQueue::continueKept(Ids::OperationId const& operationId)
{
    if (!impl_->fileEngine)
        return;
    // The transfer comes back under its id and replaces the card, see onOperationAdded. A failure leaves the card.
    impl_->fileEngine->continueKept(
        operationId,
        [operationId](bool success, std::string const& info)
        {
            if (!success)
                Log::error("Cannot continue the transfer {}: {}", operationId.value(), info);
        }
    );
}

void OperationQueue::discardKept(Ids::OperationId const& operationId)
{
    discardKept(std::vector<Ids::OperationId>{operationId});
}

void OperationQueue::discardKept(std::vector<Ids::OperationId> operationIds)
{
    if (operationIds.empty())
        return;
    const auto count = operationIds.size();
    const auto removeCards = [this](std::vector<Ids::OperationId> const& discarded)
    {
        const CancelAll::OperationIds gone{discarded.begin(), discarded.end()};
        impl_->eraseOperationsIf(
            [&gone](DisplayedOperation& operation)
            {
                return gone.contains(operation.key());
            }
        );
        Nui::globalEventContext.executeActiveEventsImmediately();
    };

    if (isActive())
    {
        if (!impl_->fileEngine)
            return Log::error("Cannot delete the partial files of {} canceled transfer(s): no file engine", count);
        impl_->fileEngine->discardKept(
            operationIds,
            lifetime_.guarded(
                [operationIds, count, removeCards](bool success, std::string const& info)
                {
                    if (!success)
                        return Log::error("Cannot delete the partial files of {} canceled transfer(s): {}", count, info);
                    removeCards(operationIds);
                }
            )
        );
        return;
    }

    Nui::val ids = Nui::val::array();
    for (auto const& operationId : operationIds)
        ids.call<void>("push", operationId.value());
    Nui::val parameters = Nui::val::object();
    parameters.set("operationIds", ids);
    Nui::RpcClient::callWithBackChannel(
        "SessionManager::discardKeptTransfers",
        lifetime_.guarded(
            [count, removeCards](Nui::val reply)
            {
                if (reply.hasOwnProperty("error"))
                {
                    return Log::error(
                        "Cannot delete the partial files of {} canceled transfer(s): {}",
                        count,
                        reply["error"].as<std::string>()
                    );
                }
                std::vector<Ids::OperationId> discarded{};
                for (auto const& operationId : emscripten::vecFromJSArray<std::string>(reply["discarded"]))
                    discarded.push_back(Ids::makeOperationId(operationId));
                if (discarded.size() < count)
                {
                    Log::warn(
                        "{} canceled transfer(s) keep their partial files on the server until a session is connected",
                        count - discarded.size()
                    );
                }
                removeCards(discarded);
            }
        ),
        parameters
    );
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
                // A card that kept its partial files waits for the user to continue or discard them.
                if (!entry->isCompletedState() || entry->keptPartialFiles())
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

void OperationQueue::sendTransferLimit(TransferLimit::Limits const& limits)
{
    if (impl_->sessionId.value().empty())
        return;
    Nui::RpcClient::callWithBackChannel(
        fmt::format("OperationQueue::{}::setTransferRateLimits", impl_->sessionId.value()),
        lifetime_.guarded(
            [](SharedData::ErrorOrSuccess<> const& result)
            {
                if (!result)
                    Log::error("Failed to set the transfer rate limit: {}", result.error.value());
            }
        ),
        limits.enabled,
        limits.download,
        limits.upload
    );
}

void OperationQueue::changeTransferLimit(TransferLimit::Limits const& limits)
{
    sendTransferLimit(limits);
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
                        togglePause();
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

void OperationQueue::enqueueDownload(
    Paths::RemotePath const& source,
    Paths::LocalPath const& destination,
    std::uint64_t sizeBytes,
    std::function<void(std::optional<Ids::OperationId> const&, std::string const& info)> onComplete,
    bool allowOverwrite,
    bool insertRefresh,
    bool createMissingDirectories,
    SharedData::OperationMode mode
)
{
    if (!impl_->fileEngine)
    {
        Log::error("No file engine set for operation queue, cannot enqueue download");
        onComplete(std::nullopt, "No file engine set");
        return;
    }

    Log::info("Frontend Operation Queue download: {} -> {}", source.value(), destination.toUtf8());
    impl_->fileEngine->addDownload(
        source,
        destination,
        sizeBytes,
        std::move(onComplete),
        allowOverwrite,
        insertRefresh,
        createMissingDirectories,
        mode
    );
}
void OperationQueue::enqueueUpload(
    Paths::LocalPath const& source,
    Paths::RemotePath const& destination,
    std::uint64_t sizeBytes,
    std::function<void(std::optional<Ids::OperationId> const&, std::string const& info)> onComplete,
    bool allowOverwrite,
    bool insertRefresh,
    bool createMissingDirectories,
    SharedData::OperationMode mode
)
{
    if (!impl_->fileEngine)
    {
        Log::error("No file engine set for operation queue, cannot enqueue upload");
        onComplete(std::nullopt, "No file engine set");
        return;
    }

    Log::info("Frontend Operation Queue upload: {} -> {}", source.toUtf8(), destination.value());
    impl_->fileEngine->addUpload(
        source,
        destination,
        sizeBytes,
        std::move(onComplete),
        allowOverwrite,
        insertRefresh,
        createMissingDirectories,
        mode
    );
}
void OperationQueue::enqueueArchiveDownload(
    std::vector<SharedData::ArchiveDownloadRoot> roots,
    Paths::LocalPath const& localArchivePath,
    int compressionCodec,
    int compressionLevel,
    bool xzExtreme,
    bool mayOverwrite,
    SharedData::OperationMode mode,
    std::function<void(std::optional<Ids::OperationId> const&, std::string const& info)> onOperationCreated
)
{
    if (!impl_->fileEngine)
    {
        Log::error("No file engine set for operation queue, cannot enqueue archive download");
        onOperationCreated(std::nullopt, "No file engine set");
        return;
    }

    Log::info(
        "Frontend Operation Queue archive download: {} roots → {} (codec={}, level={}, extreme={})",
        roots.size(),
        localArchivePath.toUtf8(),
        compressionCodec,
        compressionLevel,
        xzExtreme
    );
    impl_->fileEngine->addArchiveDownload(
        std::move(roots),
        localArchivePath,
        compressionCodec,
        compressionLevel,
        xzExtreme,
        mayOverwrite,
        mode,
        [onOperationCreated =
                std::move(onOperationCreated)](std::optional<Ids::OperationId> opId, std::string const& info)
        {
            onOperationCreated(opId, info);
        }
    );
}

void OperationQueue::enqueueArchiveUpload(
    std::vector<Paths::LocalPath> localPaths,
    Paths::RemotePath const& remoteArchivePath,
    int compressionCodec,
    int compressionLevel,
    bool xzExtreme,
    bool mayOverwrite,
    SharedData::OperationMode mode,
    std::function<void(std::optional<Ids::OperationId> const&, std::string const& info)> onOperationCreated
)
{
    if (!impl_->fileEngine)
    {
        Log::error("No file engine set for operation queue, cannot enqueue archive upload");
        onOperationCreated(std::nullopt, "No file engine set");
        return;
    }

    Log::info(
        "Frontend Operation Queue archive upload: {} paths → {} (codec={}, level={}, extreme={})",
        localPaths.size(),
        remoteArchivePath.value(),
        compressionCodec,
        compressionLevel,
        xzExtreme
    );
    impl_->fileEngine->addArchiveUpload(
        std::move(localPaths),
        remoteArchivePath,
        compressionCodec,
        compressionLevel,
        xzExtreme,
        mayOverwrite,
        mode,
        [onOperationCreated =
                std::move(onOperationCreated)](std::optional<Ids::OperationId> opId, std::string const& info)
        {
            onOperationCreated(opId, info);
        }
    );
}

void OperationQueue::enqueueRename(
    Paths::RemotePath const& oldPath,
    Paths::RemotePath const& newPath,
    std::function<void(std::optional<Ids::OperationId> const&, std::string const& info)> onComplete,
    SharedData::OperationMode mode
)
{
    if (!impl_->fileEngine)
    {
        Log::error("No file engine set for operation queue, cannot enqueue rename");
        onComplete(std::nullopt, "No file engine set");
        return;
    }

    Log::info("Frontend Operation Queue rename: {} -> {}", oldPath.value(), newPath.value());
    impl_->fileEngine->addRename(oldPath, newPath, std::move(onComplete), mode);
}
void OperationQueue::enqueueDelete(
    std::vector<Paths::RemotePath> const& paths,
    bool recursive,
    std::function<void(std::optional<std::vector<Ids::OperationId>> const&, std::string const& info)> onComplete,
    SharedData::OperationMode mode
)
{
    if (!impl_->fileEngine)
    {
        Log::error("No file engine set for operation queue, cannot enqueue delete");
        onComplete(std::nullopt, "No file engine set");
        return;
    }
    impl_->fileEngine->removeOnQueueUnchecked(paths, recursive, std::move(onComplete), mode);
}

void OperationQueue::enqueueBulkDownload(
    std::vector<SharedData::BulkDownloadEntry> entries,
    bool allowOverwrite,
    bool insertRefresh,
    SharedData::OperationMode mode,
    std::function<void(Ids::OperationId const& opId, bool success)> onEachComplete,
    std::function<void(bool success, std::string const& info)> onBulkAck,
    std::function<void(std::vector<Ids::OperationId> const&)> onEnqueued
)
{
    if (!impl_->fileEngine)
    {
        Log::error("No file engine set for operation queue, cannot enqueue bulk download");
        if (onBulkAck)
            onBulkAck(false, "No file engine set");
        return;
    }

    // Pre-allocate the OperationIds so per-entry completion callbacks can be
    // registered BEFORE the RPC returns.  Otherwise progress events for the
    // first entries might arrive and be dropped before their callbacks exist.
    // We reserve one extra id at the back for the aggregate bulk-download card
    // so it cannot collide with any per-entry id.
    std::vector<Ids::OperationId> operationIds;
    operationIds.reserve(entries.size() + 1);
    for (std::size_t idx = 0; idx < entries.size(); ++idx)
        operationIds.push_back(Ids::generateOperationId());
    operationIds.push_back(Ids::generateOperationId()); // aggregate bulk-card id

    if (onEachComplete)
    {
        // Register completion callbacks only for the per-entry ids — the
        // aggregate card's completion surfaces through the operation-queue
        // observer, not this per-entry callback.
        for (std::size_t idx = 0; idx < entries.size(); ++idx)
        {
            auto const& opId = operationIds[idx];
            impl_->completionCallbacks.emplace(
                opId.value(),
                [onEachComplete, opId](bool success)
                {
                    onEachComplete(opId, success);
                }
            );
        }
    }

    if (onEnqueued)
        onEnqueued(operationIds);

    Log::info("Frontend Operation Queue bulk download: {} entries, one RPC", entries.size());
    impl_->fileEngine->addBulkDownload(
        std::move(entries), std::move(operationIds), allowOverwrite, insertRefresh, mode, std::move(onBulkAck)
    );
}

void OperationQueue::enqueueBulkUpload(
    std::vector<SharedData::BulkUploadEntry> entries,
    bool allowOverwrite,
    bool insertRefresh,
    SharedData::OperationMode mode,
    std::function<void(Ids::OperationId const& opId, bool success)> onEachComplete,
    std::function<void(bool success, std::string const& info)> onBulkAck,
    std::function<void(std::vector<Ids::OperationId> const&)> onEnqueued
)
{
    if (!impl_->fileEngine)
    {
        Log::error("No file engine set for operation queue, cannot enqueue bulk upload");
        if (onBulkAck)
            onBulkAck(false, "No file engine set");
        return;
    }

    // Reserve one extra id at the back for the aggregate bulk-upload card —
    // see enqueueBulkDownload for rationale.
    std::vector<Ids::OperationId> operationIds;
    operationIds.reserve(entries.size() + 1);
    for (std::size_t idx = 0; idx < entries.size(); ++idx)
        operationIds.push_back(Ids::generateOperationId());
    operationIds.push_back(Ids::generateOperationId()); // aggregate bulk-card id

    if (onEachComplete)
    {
        for (std::size_t idx = 0; idx < entries.size(); ++idx)
        {
            auto const& opId = operationIds[idx];
            impl_->completionCallbacks.emplace(
                opId.value(),
                [onEachComplete, opId](bool success)
                {
                    onEachComplete(opId, success);
                }
            );
        }
    }

    if (onEnqueued)
        onEnqueued(operationIds);

    Log::info("Frontend Operation Queue bulk upload: {} entries, one RPC", entries.size());
    impl_->fileEngine->addBulkUpload(
        std::move(entries), std::move(operationIds), allowOverwrite, insertRefresh, mode, std::move(onBulkAck)
    );
}

void OperationQueue::enqueueResumable(ResumableOp const& op)
{
    if (!impl_->fileEngine)
    {
        Log::error("OperationQueue::enqueueResumable: no file engine, cannot resume an operation");
        return;
    }

    auto report = [](std::string description)
    {
        return
            [description = std::move(description)](std::optional<Ids::OperationId> const& opId, std::string const& info)
        {
            if (opId)
                Log::info("Resumed {} as id {}", description, opId->value());
            else
                Log::error("Failed to resume {}: {}", description, info);
        };
    };

    // Resumes take the big-file path, the small-file path does not honour tryContinue.
    constexpr auto resumeSize = static_cast<std::uint64_t>(Constants::bigFileCutOff) + 1;

    std::visit(
        Utility::overloaded{
            [&](Resumable::Download const& download)
            {
                enqueueDownload(
                    download.source,
                    download.destination,
                    resumeSize,
                    report(fmt::format("download {} -> {}", download.source.value(), download.destination.toUtf8())),
                    download.allowOverwrite,
                    /*insertRefresh=*/true,
                    /*createMissingDirectories=*/false,
                    SharedData::OperationMode::Queued
                );
            },
            [&](Resumable::Upload const& upload)
            {
                enqueueUpload(
                    upload.source,
                    upload.destination,
                    resumeSize,
                    report(fmt::format("upload {} -> {}", upload.source.toUtf8(), upload.destination.value())),
                    upload.allowOverwrite,
                    /*insertRefresh=*/true,
                    /*createMissingDirectories=*/false,
                    SharedData::OperationMode::Queued
                );
            },
            [&](Resumable::Rename const& rename)
            {
                enqueueRename(
                    rename.source,
                    rename.destination,
                    report(fmt::format("rename {} -> {}", rename.source.value(), rename.destination.value())),
                    SharedData::OperationMode::Queued
                );
            },
            [&](Resumable::Delete const& remove)
            {
                enqueueDelete(
                    {remove.target},
                    remove.recursive,
                    [target = remove.target](
                        std::optional<std::vector<Ids::OperationId>> const& ids, std::string const& info
                    )
                    {
                        if (ids)
                            Log::info("Resumed delete of {} ({} op(s) created)", target.value(), ids->size());
                        else
                            Log::error("Failed to re-enqueue delete of {}: {}", target.value(), info);
                    },
                    SharedData::OperationMode::Queued
                );
            },
            [](Resumable::Bulk const&)
            {
                // Bulks are adopted through SessionManager::adoptBulkResume, see SessionSnapshotManager::apply.
            },
            [&](Resumable::Kept const& kept)
            {
                restoreKept(kept);
            },
        },
        op
    );
}

void OperationQueue::restoreKept(Resumable::Kept const& kept)
{
    onOperationAdded(kept.added);
    auto* operation = impl_->findOperation(kept.added.operationId);
    if (!operation)
        return;
    operation->card().barPosition(kept.progress, kept.maximum);
    operation->card().keptPartialFiles(true);
    operation->state(SharedData::OperationState::Canceled);
    Nui::globalEventContext.executeActiveEventsImmediately();
}

void OperationQueue::enqueueBulkDelete(
    std::vector<SharedData::BulkDeleteEntry> entries,
    bool insertRefresh,
    SharedData::OperationMode mode,
    std::function<void(bool success)> onBulkComplete,
    std::function<void(bool success, std::string const& info)> onBulkAck,
    std::function<void(Ids::OperationId const&)> onEnqueued
)
{
    if (!impl_->fileEngine)
    {
        Log::error("No file engine set for operation queue, cannot enqueue bulk delete");
        if (onBulkAck)
            onBulkAck(false, "No file engine set");
        return;
    }

    // Single OperationId for the aggregate file-bulk card so the per-bulk
    // completion callback can be registered before the RPC returns.  Per-
    // directory cards (created backend-side for directory entries) use
    // their own ids and aren't tracked here — those are normal Delete
    // operations the user can monitor in the queue.
    const auto bulkOperationId = Ids::generateOperationId();
    if (onBulkComplete)
    {
        impl_->completionCallbacks.emplace(
            bulkOperationId.value(),
            [onBulkComplete](bool success)
            {
                onBulkComplete(success);
            }
        );
    }

    if (onEnqueued)
        onEnqueued(bulkOperationId);

    Log::info("Frontend Operation Queue bulk delete: {} entries, one RPC", entries.size());
    impl_->fileEngine->addBulkDelete(std::move(entries), bulkOperationId, insertRefresh, mode, std::move(onBulkAck));
}