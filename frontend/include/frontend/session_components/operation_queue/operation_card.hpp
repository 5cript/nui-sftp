#pragma once

#include <frontend/session_components/operation_queue.hpp>
#include <frontend/dialog/confirm_dialog.hpp>

#include <frontend/session_components/operation_queue/operation_card_interface.hpp>

#include <ids/ids.hpp>

#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/api/timer.hpp>
#include <nui/frontend/svg.hpp>
#include <frontend/components/svg/scan.hpp>
#include <frontend/components/svg/pause.hpp>
#include <frontend/components/svg/play.hpp>
#include <frontend/components/svg/cancel.hpp>
#include <frontend/components/svg/delete.hpp>
#include <frontend/components/svg/scan_animated.hpp>
#include <frontend/components/icon_panel.hpp>
#include <script-nui-components/progress_bar.hpp>
#include <script-nui-components/button.hpp>

#include <ui5-sap-icons/icons/download.hpp>
#include <ui5-sap-icons/icons/upload.hpp>
#include <ui5-sap-icons/icons/delete.hpp>
#include <ui5-sap-icons/icons/refresh.hpp>
#include <ui5-sap-icons/icons/edit.hpp>
#include <ui5-sap-icons/icons/drill-up.hpp>
#include <ui5-sap-icons/icons/attachment-zip-file.hpp>
#include <ui5-sap-icons/icons/copy.hpp>
#include <ui5-sap-icons/icons/move.hpp>
#include <ui5-sap-icons/icons/media-play.hpp>
#include <ui5-sap-icons/icons/slim-arrow-down.hpp>

#include <utility/language.hpp>
#include <utility/convert_naming_convention.hpp>
#include <utility/visit_overloaded.hpp>
#include <utility/format_bytes.hpp>

#include <fmt/format.h>
#include <fmt/ranges.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <utility>
#include <string>
#include <string_view>

constexpr static std::string_view progressHeight{"11px"};

namespace Svgs = Components::Svg;

template <typename Derived>
class OperationCard : public OperationCardInterface
{
  public:
    explicit OperationCard(
        SharedData::OperationType type,
        ConfirmDialog& confirmDialog,
        Ids::OperationId operationId,
        std::function<void(OperationCard const& operation)> doRemoveSelf,
        std::shared_ptr<Nui::Observed<bool>> doDeletionCountdown,
        std::function<void()> onCompleteAction
    )
        : type_{type}
        , confirmDialog_{&confirmDialog}
        , operationId_{std::move(operationId)}
        , doRemoveSelf_{std::move(doRemoveSelf)}
        , doDeletionCountdown_{std::move(doDeletionCountdown)}
        , onCompleteAction_{std::move(onCompleteAction)}
    {}

    std::string formattedState() const
    {
        return Utility::splitByPascalCase(Utility::enumToString(state_.value())).joined(" ");
    }

    void state(SharedData::OperationState newState) override
    {
        state_ = newState;
        if (isCompletedState())
        {
            completionTime_ = std::chrono::steady_clock::now();
            if (onCompleteAction_)
            {
                onCompleteAction_();
                onCompleteAction_ = {};
            }
        }
    }

    SharedData::OperationState state() const override
    {
        return state_.value();
    }

    void reveal() const override
    {
        if (const auto element = cardElement_.lock())
            element->val().call<void>("scrollIntoView");
    }

    SharedData::OperationType type() const override
    {
        return type_;
    }

    void setError(std::optional<SharedData::OperationError> error) override
    {
        error_ = std::move(error);
    }

    Nui::ElementRenderer operator()() const override
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        namespace svg = Nui::Elements::Svg;
        namespace svga = Nui::Attributes::Svg;
        using Nui::Elements::div;
        using Nui::Elements::span;

        // clang-format off
        return div{
            reference = [this](std::weak_ptr<Nui::Dom::BasicElement>&& element){
                cardElement_ = std::move(element);
            },
            class_ = observe(state_, unfinished_, error_, waitsFor_).generate([this](){
                const auto state = state_.value();
                const auto isSubgridOperation = type_ == SharedData::OperationType::Scan || type_ == SharedData::OperationType::LocalScan;
                return fmt::format("opq-card {} {}", [this, &state]() -> std::string {
                    if (isInterrupted())
                        return isRefused() ? "opq-refused" : "opq-interrupted";
                    if (waitsForFile())
                        return "opq-waiting";
                    if (state == SharedData::OperationState::Completed)
                        return "opq-completed";
                    else if (state == SharedData::OperationState::Failed)
                        return "opq-failed";
                    else if (state == SharedData::OperationState::Canceled)
                        return isUnfinished() ? "opq-canceled opq-kept" : "opq-canceled";
                    else if (state == SharedData::OperationState::PartialSuccess)
                        return "opq-partial-success";
                    else if (state == SharedData::OperationState::Running)
                        return "opq-running";
                    else
                        return "";
                }(), !isSubgridOperation ? "opq-card-gridspan": "opq-card-subgrid");
            }),
            // Stable per-card identity: lets the queue's delegated drag handlers
            // resolve which card a dragstart/drop targets via closest("[data-op-id]").
            "data-op-id"_attr = operationId_.value(),
            // Always draggable; the dragstart handler at the list level rejects
            // non-paused drags via preventDefault — keeps gating in one place.
            "draggable"_attr = "true",
        }(
            // Kick-to-top button. Visibility gated purely by CSS using
            // .operation-queue[data-paused] selector — no per-card observed
            // state, so cost stays O(1) per card no matter the queue length.
            div{
                class_ = "op-kick-up",
                onClick = [this](Nui::val event){
                    // Stop the click from bubbling to the card root (which is
                    // also a drag source / potential parent click target).
                    event.call<void>("stopPropagation");
                    if (kickToTopHandler_)
                        kickToTopHandler_();
                },
                Nui::Attributes::title = language->get("operationQueue", "kickToTopTitle"),
            }(Ui5Icons::drill_up()),
            // Icon
            div{}(
                observe(state_, unfinished_, waitsFor_),
                [this]() -> Nui::ElementRenderer {
                    if (waitsForFile())
                        return Svgs::pause();
                    if (type_ == SharedData::OperationType::Download || type_ == SharedData::OperationType::BulkDownload)
                        return Svgs::download();
                    else if (type_ == SharedData::OperationType::Upload || type_ == SharedData::OperationType::BulkUpload)
                        return Svgs::upload();
                    else if (type_ == SharedData::OperationType::ArchiveDownload ||
                        type_ == SharedData::OperationType::ArchiveUpload)
                        return Ui5Icons::attachment_zip_file();
                    else if (type_ == SharedData::OperationType::Scan || type_ == SharedData::OperationType::LocalScan)
                    {
                        if (isCompletedState())
                            return Svgs::scan();
                        else
                            return Svgs::scanAnimated();
                    }
                    else if (type_ == SharedData::OperationType::Rename)
                    {
                        return Ui5Icons::edit();
                    }
                    else if (type_ == SharedData::OperationType::Delete ||
                        type_ == SharedData::OperationType::BulkDelete ||
                        type_ == SharedData::OperationType::LocalDelete)
                    {
                        return Ui5Icons::delete_();
                    }
                    else if (type_ == SharedData::OperationType::LocalCopy ||
                        type_ == SharedData::OperationType::RemoteCopy)
                    {
                        return Ui5Icons::copy();
                    }
                    else if (type_ == SharedData::OperationType::LocalMove ||
                        type_ == SharedData::OperationType::RemoteMove)
                    {
                        return Ui5Icons::move();
                    }
                    else if (type_ == SharedData::OperationType::CustomAction)
                    {
                        return Ui5Icons::refresh();
                    }
                    else
                        return div{}("UnknownType");
                }
            ),
            // Body
            static_cast<Derived const*>(this)->body(),
            // Clock
            div{
                class_ = "opq-clock"
            }(
                observe(completionTime_, doDeletionCountdown_, unfinished_).generate([this]() -> Nui::ElementRenderer {
                    // A card that kept its partial files waits for continue or discard, auto clean leaves it.
                    if (isCompletedState() && *doDeletionCountdown_ && !isUnfinished())
                    {
                        constexpr auto radius = 10;
                        constexpr auto circumference = 2 * 3.14159 * radius;
                        return svg::svg{
                            svga::viewBox = "0 0 24 24",
                            svga::fill = "none",
                            svga::width = "24",
                            svga::height = "24",
                        }(
                            svg::circle{
                                svga::r = "10",
                                svga::cx = "12",
                                svga::cy = "12",
                                svga::fill = "none",
                                svga::stroke = "white",
                                svga::strokeWidth = "2",
                                svga::strokeDasharray = std::to_string(circumference),
                                svga::strokeLinecap = "round",
                                svga::transform = "rotate(-90 12 12)",
                            }(
                                svg::animate{
                                    svga::attributeName = "stroke-dashoffset",
                                    svga::values = fmt::format("{};0", circumference),
                                    svga::dur = fmt::format("{}s", OperationQueue::autoRemoveTime.count()),
                                    svga::repeatCount = "1",
                                }()
                            )
                        );
                    }
                    return Nui::nil();
                })
            ),
            // Fail info
            button {
                class_ = "opq-error-btn",
                onClick = [this](){
                    auto transformedItems = decltype(ConfirmDialog::OpenOptions::listItems){};
                    if (!failedEntries_.value().empty())
                    {
                        transformedItems.reserve(failedEntries_.value().size());
                        for (const auto& [path, entryError] : failedEntries_.value())
                            transformedItems.push_back({.text = fmt::format("{}: {}", path, errorText(entryError))});
                    }

                    confirmDialog_->open(ConfirmDialog::OpenOptions{
                        .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
                        .headerText = "",
                        .text = makeError(),
                        .buttons = ConfirmDialog::Button::Ok,
                        .listItems = transformedItems,
                    });
                },
                style = observe(state_, unfinished_, error_, failedEntries_).generate([this](){
                    return showsError() ? "" : "display: none;";
                })
            }(
                observe(state_, unfinished_, error_, failedEntries_).generate([this]() -> std::string {
                    if (showsError())
                        return language->get("operationQueue", "errorButton");
                    return "?";
                })
            ),
            // Cancel / Remove, or continue and discard what a cancel kept
            div{
                class_ = "opq-actions"
            }(
                observe(state_, canKeepPartialFiles_, unfinished_, error_, waitsFor_, needsConfirmation_),
                [this]() -> Nui::ElementRenderer {
                    return actions();
                }
            )
        );
        // clang-format on
    }

    bool isCompletedState() const override
    {
        const auto state = state_.value();
        return state == SharedData::OperationState::Completed || state == SharedData::OperationState::Failed ||
            state == SharedData::OperationState::Canceled || state == SharedData::OperationState::PartialSuccess;
    }

    void cancel() const
    {
        doRemoveSelf_(*this);
    }

    Ids::OperationId operationId() const override
    {
        return operationId_;
    }

    void setPartialFileHandlers(PartialFileHandlers handlers) override
    {
        partialFileHandlers_ = std::move(handlers);
    }

    void canKeepPartialFiles(bool canKeep) override
    {
        canKeepPartialFiles_ = canKeep;
    }

    bool offersToKeepPartialFiles() const override
    {
        return canKeepPartialFiles_.value();
    }

    bool keepsPartialFilesOnCancel(bool keepRequested) const override
    {
        return keepRequested && canKeepPartialFiles_.value();
    }

    void unfinished(SharedData::UnfinishedState state) override
    {
        unfinished_ = state;
    }

    void needsConfirmation(bool needsIt) override
    {
        needsConfirmation_ = needsIt;
    }

    SharedData::UnfinishedState unfinished() const override
    {
        return unfinished_.value();
    }

    /**
     * @brief How many entries of a cancelled operation arrived, for its note.
     */
    void arrived(SharedData::EntryCount const& count)
    {
        arrived_ = count;
    }

    void waitsFor(std::optional<Awaited> awaited) override
    {
        waitsFor_ = std::move(awaited);
    }

    bool waitsForFile() const override
    {
        return waitsFor_.value().has_value() && !isCompletedState() && !isInterrupted();
    }

    Nui::ElementRenderer elapsedTime() const
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;

        return div{style = "margin-top: 8px, font-size: 13px; color: var(--color);"}(
            // TODO:
            "Elapsed: 0s"
        );
    }

    std::chrono::steady_clock::time_point completionTime() const override
    {
        return completionTime_.value();
    }

    std::chrono::steady_clock::time_point startTime() const
    {
        return startTime_;
    }

    std::string makeError() const
    {
        std::string error;
        // The list next to it has the reasons already.
        const auto isListed = !failedEntries_.value().empty() && error_.value() &&
            error_.value()->type == SharedData::OperationErrorType::CopyFailed;
        if (!error_.value().has_value() || isListed)
        {
            if (failedEntries_.value().empty())
                return language->get("operationQueue", "noError");
            else
                error = fmt::format(fmt::runtime(language->get("operationQueue", "entriesFailed")), failedEntries_.value().size());
        }
        else
            error = errorText(*error_.value());
        return error;

        // std::vector<std::string> formattedIndividualEntries;
        // formattedIndividualEntries.reserve(failedEntries_.value().size());
        // for (const auto& [path, entryError] : failedEntries_.value())
        // {
        //     formattedIndividualEntries.push_back(fmt::format("{}: {}", path.string(), entryError.toString()));
        // }

        // // Format failed entries to list:
        // error = fmt::format("{}\n{}", error, fmt::join(formattedIndividualEntries, "\n"));
        // return error;
    }

    void failedEntries(std::vector<std::pair<std::string, SharedData::OperationError>> entries) override
    {
        failedEntries_ = std::move(entries);
    }

    void setKickToTopHandler(std::function<void()> handler) override
    {
        kickToTopHandler_ = std::move(handler);
    }

  private:
    std::string cancelMenuAnchorId() const
    {
        return fmt::format("opq-cancel-more-{}", operationId_.value());
    }

    std::string removeMenuAnchorId() const
    {
        return fmt::format("opq-remove-more-{}", operationId_.value());
    }

    static std::string errorText(SharedData::OperationError const& error)
    {
        if (error.type == SharedData::OperationErrorType::CannotMoveWithoutCopy)
            return language->get("operationQueue", "cannotMoveWithoutCopy");
        return error.toString();
    }

    bool showsError() const
    {
        return state_.value() == SharedData::OperationState::Failed ||
            state_.value() == SharedData::OperationState::PartialSuccess || isRefused() ||
            (state_.value() == SharedData::OperationState::Canceled && !failedEntries_.value().empty());
    }

    Nui::ElementRenderer continueButton() const
    {
        using namespace Nui::Attributes;

        const auto isConnected = partialFileHandlers_.isConnected;
        // clang-format off
        // Sized by the queue's stylesheet, a class here would replace the one of the component.
        return ScriptNuiComponents::button({
            .text = language->get("operationQueue", "continueKept"),
            .icon = Ui5Icons::media_play(),
            .attributes = {
                disabled = observe(isConnected).generate([isConnected](){
                    return !isConnected->value();
                }),
                Nui::Attributes::title = observe(isConnected).generate([this, isConnected]() -> std::string {
                    if (!isConnected->value())
                        return language->get("fileExplorer", "origin", "notWhileConnectionLost");
                    const bool hasPartialFiles = unfinished_.value() == SharedData::UnfinishedState::Kept;
                    return language->get("operationQueue", hasPartialFiles ? "continueKeptTitle" : "continueKept");
                }),
                onClick = [this](){
                    if (partialFileHandlers_.continueTransfer)
                        partialFileHandlers_.continueTransfer();
                }
            },
            .styleVariant = ScriptNuiComponents::StyleVariant::Success,
        });
        // clang-format on
    }

    /**
     * @brief Deletes the partial files with the card, with the menu to remove the card alone next to it.
     */
    Nui::ElementRenderer discardButtons() const
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;

        // clang-format off
        return div{
            class_ = "opq-cancel-split"
        }(
            button{
                class_ = "opq-btn opq-discard-btn",
                Nui::Attributes::title = language->get("operationQueue", "discardKept"),
                "aria-label"_attr = language->get("operationQueue", "discardKept"),
                onClick = [this](){
                    if (partialFileHandlers_.discardPartialFiles)
                        partialFileHandlers_.discardPartialFiles();
                }
            }(Ui5Icons::delete_()),
            button{
                class_ = "opq-cancel-more",
                id = removeMenuAnchorId(),
                Nui::Attributes::title = language->get("operationQueue", "moreRemoveOptions"),
                "aria-label"_attr = language->get("operationQueue", "moreRemoveOptions"),
                onClick = [this](Nui::val event){
                    event.call<void>("stopPropagation");
                    if (partialFileHandlers_.openRemoveMenu)
                        partialFileHandlers_.openRemoveMenu(removeMenuAnchorId());
                }
            }(Ui5Icons::slim_arrow_down())
        );
        // clang-format on
    }

    /**
     * @brief Takes an ended card out of the queue that has no partial files.
     */
    Nui::ElementRenderer removeButton() const
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;

        // clang-format off
        return button{
            class_ = "opq-dismiss-btn",
            Nui::Attributes::title = language->get("operationQueue", "removeFromList"),
            "aria-label"_attr = language->get("operationQueue", "removeFromList"),
            onClick = [this](){
                // The backend remembers one that can continue.
                if (isUnfinished() && partialFileHandlers_.discardPartialFiles)
                    return partialFileHandlers_.discardPartialFiles();
                cancel();
            }
        }(Svgs::deleteIcon());
        // clang-format on
    }

    /**
     * @brief The buttons at the end of the card:
     *        a canceled transfer that kept its partial files can be continued or discarded,
     *        one that left none can be continued or removed,
     *        one whose files are to be deleted has no button before a connection can delete them,
     *        an ended operation has a quiet remove,
     *        one that a connection refused to go on with can be continued or canceled,
     *        so can an interrupted delete once the connection is back,
     *        any other has cancel, with the cancel menu next to it for a transfer that deletes its partial files.
     *        The label of cancel hides in a narrow queue, see operation_queue.css.
     */
    Nui::ElementRenderer actions() const
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using SharedData::UnfinishedState;

        // clang-format off
        if (isCompletedState() && unfinished_.value() == UnfinishedState::ToDelete)
        {
            const auto isConnected = partialFileHandlers_.isConnected;
            return fragment(
                observe(isConnected),
                [this, isConnected]() -> Nui::ElementRenderer {
                    return isConnected->value() ? discardButtons() : Nui::nil();
                }
            );
        }
        if (isCompletedState() && unfinished_.value() == UnfinishedState::Kept)
            return fragment(continueButton(), discardButtons());
        if (isCompletedState() && unfinished_.value() == UnfinishedState::Stopped)
            return fragment(continueButton(), removeButton());
        if (isCompletedState())
            return removeButton();
        if (isRefused() || waitsForConfirmation())
            return fragment(continueButton(), cancelButtons());
        return cancelButtons();
        // clang-format on
    }

    Nui::ElementRenderer cancelButtons() const
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;
        using Nui::Elements::span;

        // clang-format off
        const auto cancelContent = [](){
            return fragment(
                Svgs::cancel(),
                span{class_ = "opq-cancel-label"}(language->get("operationQueue", "cancel"))
            );
        };
        if (offersToKeepPartialFiles())
        {
            return div{
                class_ = "opq-cancel-split"
            }(
                button{
                    class_ = "opq-cancel-main",
                    Nui::Attributes::title = language->get("operationQueue", "cancelDeletingPartialFiles"),
                    onClick = [this](){
                        cancel();
                    }
                }(cancelContent()),
                button{
                    class_ = "opq-cancel-more",
                    id = cancelMenuAnchorId(),
                    Nui::Attributes::title = language->get("operationQueue", "moreCancelOptions"),
                    "aria-label"_attr = language->get("operationQueue", "moreCancelOptions"),
                    onClick = [this](Nui::val event){
                        event.call<void>("stopPropagation");
                        if (partialFileHandlers_.openCancelMenu)
                            partialFileHandlers_.openCancelMenu(cancelMenuAnchorId());
                    }
                }(Ui5Icons::slim_arrow_down())
            );
        }
        return button{
            class_ = "opq-cancel-main",
            Nui::Attributes::title = SharedData::isArchiveTransfer(type_)
                ? language->get("operationQueue", "cancelDeletesPartialArchive")
                : language->get("operationQueue", "cancel"),
            onClick = [this](){
                cancel();
            }
        }(cancelContent());
        // clang-format on
    }

  protected:
    /**
     * @brief Whether the operation lost its connection. In place of its progress the card shows interruptedText().
     */
    bool isInterrupted() const
    {
        return unfinished_.value() == SharedData::UnfinishedState::Interrupted;
    }

    /**
     * @brief Whether the new connection could not go on with the interrupted operation, the error says why.
     */
    bool isRefused() const
    {
        return isInterrupted() && error_.value().has_value();
    }

    bool waitsForConfirmation() const
    {
        return isInterrupted() && needsConfirmation_.value();
    }

    bool isUnfinished() const
    {
        return isCompletedState() && unfinished_.value() != SharedData::UnfinishedState::None;
    }

    std::string interruptedText() const
    {
        if (isRefused())
            return language->get("operationQueue", "couldNotGoOn");
        if (SharedData::isTransferWithinServer(type_) || SharedData::isArchiveTransfer(type_))
            return language->get("operationQueue", "interruptedForGood");
        return language->get(
            "operationQueue", waitsForConfirmation() ? "deleteNeedsConfirmation" : "waitsForConnection"
        );
    }

    /**
     * @brief The format of the note of a cancelled transfer: partial files kept, deleted, or none to speak of.
     *        Nobody knows yet whether the server deleted the ones of an upload.
     */
    std::string cancelNoteFormat() const
    {
        if (unfinished_.value() == SharedData::UnfinishedState::ToDelete)
            return language->get("operationQueue", "cancelledAtDeletedLater");
        if (unfinished_.value() == SharedData::UnfinishedState::Kept)
            return language->get("operationQueue", "cancelledAtKept");
        if (SharedData::isDownload(type_) && unfinished_.value() != SharedData::UnfinishedState::Stopped)
            return language->get("operationQueue", "cancelledAtDeleted");
        return language->get("operationQueue", "cancelledAt");
    }

    std::string cancelNote(double percent) const
    {
        const auto count = arrived_.value();
        if (count && count->total > 1u && unfinished_.value() == SharedData::UnfinishedState::None)
        {
            return fmt::format(
                fmt::runtime(language->get("operationQueue", "cancelledAtArrived")),
                percent,
                count->arrived,
                count->total
            );
        }
        return fmt::format(fmt::runtime(cancelNoteFormat()), percent);
    }

    std::string waitingText() const
    {
        auto const& [source, state] = *waitsFor_.value();
        if (source.empty())
            return language->get("operationQueue", "waitsForOperation");
        return fmt::format(fmt::runtime(language->get("operationQueue", waitingTextKey(state))), source);
    }

    static char const* waitingTextKey(SharedData::AwaitedState state)
    {
        switch (state)
        {
            case SharedData::AwaitedState::Interrupted:
                return "waitsForInterruptedOperationOf";
            case SharedData::AwaitedState::Failed:
                return "waitsForFailedOperationOf";
            case SharedData::AwaitedState::Running:
                break;
        }
        return "waitsForOperationOf";
    }

    /**
     * @brief The line that tells what a card without partial files waits for, else empty and so hidden.
     */
    Nui::ElementRenderer waitingNote() const
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;

        // clang-format off
        return div{
            class_ = "opq-note"
        }(
            observe(state_, unfinished_, waitsFor_).generate([this]() -> std::string {
                return waitsForFile() ? waitingText() : std::string{};
            })
        );
        // clang-format on
    }

    /**
     * @brief The line under @p bar: how far a cancelled transfer got and what became of its partial files, or what a
     *        transfer waits for. Empty, and so hidden, for any other.
     */
    Nui::ElementRenderer note(ScriptNuiComponents::ProgressBar const& bar) const
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;

        // clang-format off
        return div{
            class_ = "opq-note"
        }(
            observe(state_, unfinished_, waitsFor_, arrived_).generate([this, &bar]() -> std::string {
                if (waitsForFile())
                    return waitingText();
                if (state_.value() != SharedData::OperationState::Canceled)
                    return {};
                const auto percent = bar.maximum() > 0
                    ? 100.0 * static_cast<double>(bar.progress()) / static_cast<double>(bar.maximum())
                    : 0.0;
                return cancelNote(percent);
            })
        );
        // clang-format on
    }

    mutable std::weak_ptr<Nui::Dom::BasicElement> cardElement_;
    std::chrono::steady_clock::time_point startTime_{std::chrono::steady_clock::now()};
    Nui::Observed<std::chrono::steady_clock::time_point> completionTime_{};
    Nui::Observed<SharedData::OperationState> state_{SharedData::OperationState::NotStarted};
    Nui::Observed<std::optional<SharedData::OperationError>> error_{std::nullopt};
    SharedData::OperationType type_;
    ConfirmDialog* confirmDialog_;
    Ids::OperationId operationId_;
    std::function<void(OperationCard const& operation)> doRemoveSelf_;
    std::shared_ptr<Nui::Observed<bool>> doDeletionCountdown_;
    std::function<void()> onCompleteAction_;
    Nui::Observed<std::vector<std::pair<std::string, SharedData::OperationError>>> failedEntries_;
    std::function<void()> kickToTopHandler_;
    PartialFileHandlers partialFileHandlers_{};
    Nui::Observed<bool> canKeepPartialFiles_{false};
    Nui::Observed<SharedData::UnfinishedState> unfinished_{SharedData::UnfinishedState::None};
    Nui::Observed<bool> needsConfirmation_{false};
    /** @brief See arrived(). */
    Nui::Observed<std::optional<SharedData::EntryCount>> arrived_{std::nullopt};
    /** @brief See waitsFor(). */
    Nui::Observed<std::optional<Awaited>> waitsFor_{std::nullopt};
};