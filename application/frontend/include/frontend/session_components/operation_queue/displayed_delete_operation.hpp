#pragma once

#include <frontend/session_components/operation_queue/operation_card.hpp>
#include <frontend/session_components/operation_queue/scan_phase_status.hpp>

#include <script-nui-components/progress_bar.hpp>
#include <shared_data/file_operations/bulk_delete_progress.hpp>
#include <utility/language.hpp>

struct DisplayedDeleteOperation
    : public OperationCard<DisplayedDeleteOperation>
    , public ScanningCard
{
  public:
    DisplayedDeleteOperation(
        Ids::OperationId operationId,
        ConfirmDialog& confirmDialog,
        SharedData::OperationType type,
        std::string displayPath,
        std::function<void(OperationCard const& operation)> doRemoveSelf,
        std::shared_ptr<Nui::Observed<bool>> doDeletionCountdown,
        std::function<void()> onCompleteAction,
        bool scanning = false
    )
        : OperationCard{
              type,
              confirmDialog,
              std::move(operationId),
              std::move(doRemoveSelf),
              std::move(doDeletionCountdown),
              std::move(onCompleteAction)
          }
        , ScanningCard{scanning}
        , displayPath_{std::move(displayPath)}
        , progressBar_({
              .height = std::string{progressHeight},
              .minimum = 0,
              .maximum = 0,
              .texts = {.percent = "{:.0f}%"},
          })
    {}

    bool warrantsCancelConfirm() const override
    {
        return false;
    }

    void state(SharedData::OperationState newState) override
    {
        OperationCard::state(newState);
        if (isCompletedState())
        {
            progressBar_.setTextMode(ScriptNuiComponents::ProgressBarTextMode::Counts);
            progressBar_.setZeroAsComplete();
        }
    }

    void waitsFor(std::optional<Awaited> awaited) override
    {
        using ScriptNuiComponents::ProgressBarTextMode;
        const auto from = awaited ? ProgressBarTextMode::Percent : ProgressBarTextMode::None;
        if (progressBar_.textMode() == from)
            progressBar_.setTextMode(awaited ? ProgressBarTextMode::None : ProgressBarTextMode::Percent);
        OperationCard::waitsFor(std::move(awaited));
    }

    void setProgress(SharedData::BulkDeleteProgress const& progress)
    {
        scanPhase_.end();
        if (currentFile.value() != progress.currentFile)
            currentFile = progress.currentFile;

        if (filesDeleted_.value() != progress.filesDeleted)
            filesDeleted_ = progress.filesDeleted;
        if (totalFiles_.value() != progress.totalFiles)
            totalFiles_ = progress.totalFiles;

        progressBar_.setTextMode(ScriptNuiComponents::ProgressBarTextMode::Counts);
        progressBar_.setProgress(progress.filesDeleted);
        progressBar_.setMaximum(static_cast<long long>(progress.totalFiles));

        Nui::globalEventContext.executeActiveEventsImmediately();
    }

    Nui::ElementRenderer body() const override
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;
        using Nui::Elements::span;

        // clang-format off
        return div{
            class_ = "opq-body opq-single"
        }(
            div{}(
                div{
                    class_ = "opq-transfer-route",
                    alt = displayPath_
                }(
                    span{
                        class_ = "opq-route-segment"
                    }(
                        observe(currentFile),
                        [this](){
                            if (type_ == SharedData::OperationType::BulkDelete)
                                return fmt::format(fmt::runtime(language->get("operationQueue", "deletingSelectedIn")), displayPath_);
                            if (type_ == SharedData::OperationType::LocalDelete)
                                return fmt::format(fmt::runtime(language->get("operationQueue", "deletingLocallyIn")), displayPath_);
                            if (currentFile.value().empty())
                                return fmt::format(fmt::runtime(language->get("operationQueue", "deletingItem")), displayPath_);
                            return fmt::format(fmt::runtime(language->get("operationQueue", "deletingItem")), currentFile.value());
                        }
                    )
                ),
                span{
                    class_ = "opq-status-text"
                }(
                    observe(
                        filesDeleted_, totalFiles_, state_, scanPhase_.scanning, scanPhase_.totalScanned, unfinished_,
                        error_, waitsFor_, needsConfirmation_
                    ),
                    [this]() -> std::string {
                        if (isInterrupted())
                            return interruptedText();
                        // It waits before its first step, the note says for what.
                        if (waitsForFile())
                            return {};
                        if (scanPhase_.scanning.value() && !isCompletedState())
                            return scanPhase_.text();
                        return fmt::format("{}/{}", filesDeleted_.value(), totalFiles_.value());
                    }
                )
            ),
            progressBar_(),
            waitingNote()
        );
        // clang-format on
    }

  private:
    Nui::Observed<std::string> currentFile{""};
    Nui::Observed<std::uint64_t> filesDeleted_{0ull};
    Nui::Observed<std::uint64_t> totalFiles_{0ull};
    std::string displayPath_;
    /** @brief Shows "0%" until the first progress or the end, then counts. */
    ScriptNuiComponents::ProgressBar progressBar_;
};