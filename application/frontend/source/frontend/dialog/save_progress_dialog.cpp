#include <frontend/dialog/localized_button_labels.hpp>
#include <frontend/dialog/save_progress_dialog.hpp>
#include <frontend/test_injections.hpp>
#include <utility/format_bytes.hpp>
#include <utility/language.hpp>

#include <script-nui-components/dialog.hpp>
#include <script-nui-components/progress_bar.hpp>

#include <nui/event_system/observed_value.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/val.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <limits>
#include <optional>
#include <utility>

namespace Snc = ScriptNuiComponents;
using Button = Snc::Dialog::Button;

namespace
{
    /**
     * @brief A save or reload the dialog lists, with what it shows of it.
     */
    struct Row
    {
        SaveProgressDialog::Save save;
        /** @brief The bytes its upload sent, what the bar shows. */
        std::shared_ptr<Nui::Observed<std::int64_t>> sent = std::make_shared<Nui::Observed<std::int64_t>>(0);
        /** @brief The bytes it uploads in all, 0 before its first progress. */
        std::shared_ptr<Nui::Observed<std::int64_t>> total = std::make_shared<Nui::Observed<std::int64_t>>(0);
        /** @brief The line below the bar: saving, how far, saved; or reloading, reloaded. */
        Nui::Observed<std::string> status{};
        Nui::Observed<bool> done{false};
    };

    std::int64_t asSize(std::uint64_t bytes)
    {
        return static_cast<std::int64_t>(std::min<std::uint64_t>(bytes, std::numeric_limits<std::int64_t>::max()));
    }
}

struct SaveProgressDialog::Implementation
{
    std::string id;
    std::unique_ptr<Snc::Dialog> dialog{};
    Nui::Observed<std::vector<std::shared_ptr<Row>>> rows{};
    /** @brief Empty once the dialog closed or close() ran. */
    std::function<void(Answer)> onAnswer{};
    /** @brief Whether the dialog is on screen. */
    bool shown{false};
    /** @brief Alternates between "a" and "b", each change starts the pulse anew. */
    Nui::Observed<std::string> attentionPulse{};
    /** @brief Above the list, empty without saves. */
    Nui::Observed<std::string> text{};
    /** @brief Whether it says that the running operations are being aborted. */
    Nui::Observed<bool> aborting{false};

    explicit Implementation(std::string id)
        : id{std::move(id)}
    {}

    Row* rowOf(Ids::DocumentId const& documentId)
    {
        for (auto const& row : rows.value())
            if (row->save.id == documentId)
                return row.get();
        return nullptr;
    }
};

SaveProgressDialog::SaveProgressDialog(std::string id)
    : impl_{std::make_unique<Implementation>(std::move(id))}
{
    using namespace Nui::Elements;
    using namespace Nui::Attributes;
    using Nui::Elements::div;

    // clang-format off
    impl_->dialog = std::make_unique<Snc::Dialog>(
        impl_->id,
        section{
            TEST_ID("save-progress")
            TEST_ATTRIBUTE("attention", impl_->attentionPulse)
            TEST_ATTRIBUTE("aborting", impl_->aborting)
            class_ = "save-progress-dialog dialog-attention",
            "data-attention-pulse"_attr = impl_->attentionPulse,
        }(
            div{class_ = "save-progress-dialog-text"}(impl_->text),
            fragment(
                observe(impl_->aborting).generate([implementation = impl_.get()]() -> Nui::ElementRenderer {
                    if (!implementation->aborting.value())
                        return Nui::nil();
                    return div{
                        TEST_ID("aborting-operations")
                        class_ = "save-progress-dialog-aborting",
                    }(language->get("documentEditor", "abortingOperations"));
                })
            ),
            div{class_ = "save-progress-dialog-list"}(
                Nui::range(impl_->rows),
                [](long long, auto const& row) -> Nui::ElementRenderer {
                    return div{
                        TEST_ID("saving-document")
                        TEST_ATTRIBUTE("name", row->save.name)
                        TEST_ATTRIBUTE("sent", *row->sent)
                        TEST_ATTRIBUTE("done", row->done)
                        class_ = "save-progress-dialog-row",
                    }(
                        div{class_ = "save-progress-dialog-name"}(row->save.name),
                        div{class_ = "save-progress-dialog-origin"}(row->save.origin),
                        Snc::progressBar({
                            .current = row->sent,
                            .maximum = row->total,
                            .textMode = Snc::ProgressBarTextMode::None,
                            .colorMode = Snc::ProgressColorMode::Theme,
                            .height = "8px",
                        }),
                        div{class_ = "save-progress-dialog-status"}(row->status)
                    );
                }
            )
        )
    );
    // clang-format on
}

ROAR_PIMPL_SPECIAL_FUNCTIONS_IMPL(SaveProgressDialog);

void SaveProgressDialog::open(
    std::vector<Save> saves,
    bool abortingOperations,
    bool offerLocalCopy,
    std::function<void(Answer)> onAnswer
)
{
    impl_->text = saves.empty() ? std::string{} : language->get("documentEditor", "saveProgressText");
    impl_->aborting = abortingOperations;
    std::vector<std::shared_ptr<Row>> rows;
    for (auto& save : saves)
    {
        auto row = std::make_shared<Row>();
        row->save = std::move(save);
        row->status =
            language->get("documentEditor", row->save.reloading ? "saveProgressReloading" : "saveProgressSaving");
        rows.push_back(std::move(row));
    }
    impl_->rows = std::move(rows);
    impl_->onAnswer = std::move(onAnswer);
    impl_->shown = true;
    auto labels = localizedButtonLabels();
    labels.yes = language->get("documentEditor", "quitWithoutWaiting");
    labels.no = language->get("documentEditor", "keepLocalCopyAndQuit");
    labels.cancel = language->get("documentEditor", "backToTheApp");
    impl_->dialog->setButtonLabels(labels);
    impl_->dialog->open({
        .headerText =
            language->get("documentEditor", impl_->rows.value().empty() ? "abortProgressHeader" : "saveProgressHeader"),
        .buttons = offerLocalCopy ? Button::Yes | Button::No | Button::Cancel : Button::Yes | Button::Cancel,
        .initialFocus = Button::Cancel,
        .onClose =
            [implementation = impl_.get()](std::optional<Button>)
        {
            implementation->shown = false;
            if (auto onAnswer = std::exchange(implementation->onAnswer, {}))
                onAnswer(Answer::BackToTheApp);
        },
        // Quit asks first, the dialog stays below its question.
        .onButton =
            [implementation = impl_.get()](Button button)
        {
            if (button != Button::Yes && button != Button::No)
                return true;
            // A copy, the answer may close the dialog.
            if (auto onAnswer = implementation->onAnswer)
                onAnswer(button == Button::Yes ? Answer::QuitWithoutWaiting : Answer::KeepLocalCopyAndQuit);
            return false;
        },
        .modal = true,
        .mayCloseWithoutButton = true,
    });
    Nui::globalEventContext.executeActiveEventsImmediately();
}

void SaveProgressDialog::setProgress(Ids::DocumentId const& id, std::uint64_t bytesSent, std::uint64_t bytesTotal)
{
    auto* const row = impl_->rowOf(id);
    if (row == nullptr || row->done.value())
        return;
    *row->total = asSize(bytesTotal);
    *row->sent = asSize(bytesSent);
    row->status = fmt::format(
        fmt::runtime(language->get("documentEditor", "saveProgressBytes")),
        Utility::formatBytes(asSize(bytesSent)),
        Utility::formatBytes(asSize(bytesTotal))
    );
    Nui::globalEventContext.executeActiveEventsImmediately();
}

void SaveProgressDialog::setDone(Ids::DocumentId const& id)
{
    auto* const row = impl_->rowOf(id);
    if (row == nullptr)
        return;
    // A save without progress, a local one, fills the bar too.
    if (row->total->value() == 0)
        *row->total = 1;
    *row->sent = row->total->value();
    row->status = language->get("documentEditor", row->save.reloading ? "saveProgressReloaded" : "saved");
    row->done = true;
    Nui::globalEventContext.executeActiveEventsImmediately();
}

void SaveProgressDialog::abortingDone()
{
    impl_->aborting = false;
    Nui::globalEventContext.executeActiveEventsImmediately();
}

void SaveProgressDialog::close()
{
    impl_->onAnswer = {};
    if (impl_->shown)
        impl_->dialog->close();
    impl_->shown = false;
}

bool SaveProgressDialog::isOpen() const
{
    return impl_->shown;
}

void SaveProgressDialog::drawAttention()
{
    if (!impl_->shown)
        return;
    impl_->attentionPulse = impl_->attentionPulse.value() == "a" ? "b" : "a";
    Nui::globalEventContext.executeActiveEventsImmediately();
    auto backButton = Nui::val::global("document").call<Nui::val>("getElementById", impl_->id + "_cancel");
    if (!backButton.isNull() && !backButton.isUndefined())
        backButton.call<void>("focus");
}

Nui::ElementRenderer SaveProgressDialog::operator()()
{
    return (*impl_->dialog)();
}
