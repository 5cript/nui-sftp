#include <frontend/dialog/confirm_dialog.hpp>
#include <frontend/dialog/localized_button_labels.hpp>
#include <frontend/documents/document_store.hpp>
#include <frontend/documents/unsaved_sequence.hpp>
#include <text_document/unsaved_sequence.hpp>
#include <utility/language.hpp>

#include <fmt/format.h>

#include <expected>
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
                    return shared->store->openDocuments().isUnsaved(id);
                },
                .ask =
                    [shared](Ids::DocumentId const& id, std::function<void(UnsavedAnswer)> answer)
                {
                    ask(*shared, id, std::move(answer));
                },
                .save =
                    [shared](Ids::DocumentId const& id, std::function<void(bool)> done)
                {
                    shared->store->save(
                        id,
                        [done = std::move(done)](std::expected<void, SaveFailure> const& saved)
                        {
                            done(saved.has_value());
                        }
                    );
                },
                .onAnswered = std::move(shared->onAnswered),
                .onStopped = std::move(shared->onStopped),
            }
        );
    }
}
