#include <frontend/dialog/confirm_dialog.hpp>
#include <frontend/dialog/localized_button_labels.hpp>
#include <frontend/documents/document_store.hpp>
#include <frontend/documents/unsaved_sequence.hpp>
#include <text_document/unsaved_sequence.hpp>
#include <utility/language.hpp>

#include <fmt/format.h>

#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

namespace Documents
{
    namespace
    {
        using TextDocument::UnsavedAnswer;

        bool isBusy(SaveState state)
        {
            return state == SaveState::Saving || state == SaveState::Reloading;
        }

        UnsavedAnswer answerOf(std::optional<ConfirmDialog::Button> button)
        {
            if (button == ConfirmDialog::Button::Yes)
                return UnsavedAnswer::Save;
            if (button == ConfirmDialog::Button::No)
                return UnsavedAnswer::Discard;
            // Cancel, Escape and a dialog replaced by another one.
            return UnsavedAnswer::Cancel;
        }

        void
        ask(std::shared_ptr<UnsavedSequenceParams> const& shared,
            Ids::DocumentId const& id,
            std::function<void(UnsavedAnswer)> answer);

        /**
         * @brief Shows the document @p id, whose save or reload is under way, and waits for its end: a failed one stops
         *        the sequence with its banner, one that left changes is asked about, else the document is answered.
         */
        void waitForIdle(
            std::shared_ptr<UnsavedSequenceParams> const& shared,
            Ids::DocumentId const& id,
            std::function<void(UnsavedAnswer)> answer
        )
        {
            if (shared->show)
                shared->show(id);
            shared->store->whenIdle(
                id,
                [shared, id, answer = std::move(answer)]() mutable
                {
                    // A way out that ended meanwhile neither shows nor asks.
                    if (shared->stillAsking && !shared->stillAsking())
                        return answer(UnsavedAnswer::Cancel);
                    auto const* const document = shared->store->find(id);
                    if (document == nullptr || !shared->store->openDocuments().isUnsaved(id))
                        return answer(UnsavedAnswer::Discard);
                    const auto state = document->saveState.value();
                    if (state == SaveState::Failed || state == SaveState::Conflict)
                    {
                        if (shared->onSaveFailed)
                            shared->onSaveFailed(id);
                        if (shared->show)
                            shared->show(id);
                        return answer(UnsavedAnswer::Cancel);
                    }
                    ask(shared, id, std::move(answer));
                }
            );
        }

        void
        ask(std::shared_ptr<UnsavedSequenceParams> const& shared,
            Ids::DocumentId const& id,
            std::function<void(UnsavedAnswer)> answer)
        {
            if (shared->stillAsking && !shared->stillAsking())
                return answer(UnsavedAnswer::Cancel);
            auto const* const document = shared->store->find(id);
            // Only known documents have unsaved changes; one closed meanwhile has nothing left to lose.
            if (document == nullptr)
                return answer(UnsavedAnswer::Discard);
            // Its save would be refused, its end tells what is left to ask.
            const auto state = document->saveState.value();
            if (isBusy(state))
                return waitForIdle(shared, id, std::move(answer));
            if (shared->show)
                shared->show(id);
            auto buttonLabels = localizedButtonLabels();
            buttonLabels.yes = language->get("documentEditor", "save");
            buttonLabels.no = language->get("documentEditor", "discard");
            if (shared->onQuestion)
                shared->onQuestion(true);
            shared->confirmDialog->open({
                .styleVariant = ScriptNuiComponents::StyleVariant::Warning,
                .headerText = fmt::format(
                    fmt::runtime(language->get("documentEditor", "unsavedHeader")), fileNameOf(document->origin)
                ),
                .text = originText(document->origin),
                .buttons = ConfirmDialog::Button::Yes | ConfirmDialog::Button::No | ConfirmDialog::Button::Cancel,
                .focusButton = ConfirmDialog::Button::Yes,
                .buttonLabels = std::move(buttonLabels),
                .onClose = [shared, answer = std::move(answer)](std::optional<ConfirmDialog::Button> button)
                {
                    if (shared->onQuestion)
                        shared->onQuestion(false);
                    answer(answerOf(button));
                },
            });
        }
    }

    void askAboutUnsaved(UnsavedSequenceParams params)
    {
        auto shared = std::make_shared<UnsavedSequenceParams>(std::move(params));
        TextDocument::askAboutUnsaved(
            shared->documents,
            {
                .isUnsaved =
                    [shared](Ids::DocumentId const& id)
                {
                    if (!shared->store->openDocuments().isUnsaved(id))
                        return false;
                    // The way out waits for a save or reload under way itself, the document is not asked about.
                    auto const* const document = shared->store->find(id);
                    return shared->waitForSaves || document == nullptr || !isBusy(document->saveState.value());
                },
                .ask =
                    [shared](Ids::DocumentId const& id, std::function<void(UnsavedAnswer)> answer)
                {
                    ask(shared, id, std::move(answer));
                },
                .save =
                    [shared](Ids::DocumentId const& id, std::function<void(bool)> done)
                {
                    // Answered once: by the save, or once it started when the sequence does not wait for it.
                    auto answer = std::make_shared<std::function<void(bool)>>(std::move(done));
                    shared->store->save(
                        id,
                        [shared, id, answer](std::expected<void, SaveFailure> const& saved)
                        {
                            auto done = std::exchange(*answer, {});
                            if (!done)
                                return;
                            if (!saved && shared->onSaveFailed)
                                shared->onSaveFailed(id);
                            done(saved.has_value());
                        }
                    );
                    if (!shared->waitForSaves && *answer)
                        std::exchange(*answer, {})(true);
                },
                .onAnswered = std::move(shared->onAnswered),
                .onStopped = std::move(shared->onStopped),
            }
        );
    }
}
