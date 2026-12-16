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
        ask(UnsavedSequenceParams const& params, Ids::DocumentId const& id, std::function<void(UnsavedAnswer)> answer)
        {
            if (params.stillAsking && !params.stillAsking())
                return answer(UnsavedAnswer::Cancel);
            auto const* const document = params.store->find(id);
            // Only known documents have unsaved changes; one closed meanwhile has nothing left to lose.
            if (document == nullptr)
                return answer(UnsavedAnswer::Discard);
            if (params.show)
                params.show(id);
            auto buttonLabels = localizedButtonLabels();
            buttonLabels.yes = language->get("documentEditor", "save");
            buttonLabels.no = language->get("documentEditor", "discard");
            params.confirmDialog->open({
                .styleVariant = ScriptNuiComponents::StyleVariant::Warning,
                .headerText = fmt::format(
                    fmt::runtime(language->get("documentEditor", "unsavedHeader")), fileNameOf(document->origin)
                ),
                .text = originText(document->origin),
                .buttons = ConfirmDialog::Button::Yes | ConfirmDialog::Button::No | ConfirmDialog::Button::Cancel,
                .focusButton = ConfirmDialog::Button::Yes,
                .buttonLabels = std::move(buttonLabels),
                .onClose = [answer = std::move(answer)](std::optional<ConfirmDialog::Button> button)
                {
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
                    // The way out waits for a save under way itself, the document is not asked about again.
                    auto const* const document = shared->store->find(id);
                    return shared->waitForSaves || document == nullptr ||
                        document->saveState.value() != SaveState::Saving;
                },
                .ask =
                    [shared](Ids::DocumentId const& id, std::function<void(UnsavedAnswer)> answer)
                {
                    ask(*shared, id, std::move(answer));
                },
                .save =
                    [shared](Ids::DocumentId const& id, std::function<void(bool)> done)
                {
                    // Answered once: by the save, or once it started when the sequence does not wait for it.
                    auto answer = std::make_shared<std::function<void(bool)>>(std::move(done));
                    shared->store->save(
                        id,
                        [answer](std::expected<void, SaveFailure> const& saved)
                        {
                            if (auto done = std::exchange(*answer, {}))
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
