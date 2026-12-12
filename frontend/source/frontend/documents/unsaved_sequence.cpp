#include <frontend/dialog/confirm_dialog.hpp>
#include <frontend/dialog/localized_button_labels.hpp>
#include <frontend/documents/document_store.hpp>
#include <frontend/documents/unsaved_sequence.hpp>
#include <utility/language.hpp>

#include <fmt/format.h>

#include <cstddef>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace Documents
{
    namespace
    {
        struct Sequence
        {
            UnsavedSequenceParams params;
            std::size_t next{0u};
            std::vector<Ids::DocumentId> discarded{};
        };

        std::string fileNameOf(Paths::LocalPath const& path)
        {
            if (const auto name = path.filename(); name)
                return name->value();
            return path.toUtf8();
        }

        void askNext(std::shared_ptr<Sequence> const& sequence);

        void answer(std::shared_ptr<Sequence> const& sequence, std::optional<ConfirmDialog::Button> button)
        {
            auto const& id = sequence->params.documents[sequence->next];
            if (button == ConfirmDialog::Button::No)
            {
                sequence->discarded.push_back(id);
                ++sequence->next;
                return askNext(sequence);
            }
            if (button != ConfirmDialog::Button::Yes)
                return;
            sequence->params.store->save(
                id,
                [sequence](std::expected<void, SaveFailure> const& saved)
                {
                    if (!saved)
                        return;
                    ++sequence->next;
                    askNext(sequence);
                }
            );
        }

        void askNext(std::shared_ptr<Sequence> const& sequence)
        {
            auto& params = sequence->params;
            while (sequence->next < params.documents.size() &&
                   !params.store->openDocuments().isUnsaved(params.documents[sequence->next]))
            {
                ++sequence->next;
            }
            if (sequence->next == params.documents.size())
                return params.onAnswered(std::move(sequence->discarded));

            auto const& id = params.documents[sequence->next];
            auto const* const document = params.store->find(id);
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
                .text = document->origin.toUtf8(),
                .buttons = ConfirmDialog::Button::Yes | ConfirmDialog::Button::No | ConfirmDialog::Button::Cancel,
                .focusButton = ConfirmDialog::Button::Yes,
                .buttonLabels = std::move(buttonLabels),
                .onClose =
                    [sequence](std::optional<ConfirmDialog::Button> button)
                {
                    answer(sequence, button);
                },
            });
        }
    }

    void askAboutUnsaved(UnsavedSequenceParams params)
    {
        askNext(std::make_shared<Sequence>(Sequence{.params = std::move(params)}));
    }
}
