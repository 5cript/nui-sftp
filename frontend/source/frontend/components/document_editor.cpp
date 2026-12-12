#include <frontend/components/document_editor.hpp>
#include <frontend/documents/document_store.hpp>
#include <frontend/test_injections.hpp>
#include <utility/language.hpp>

#include <script-nui-components/button.hpp>
#include <script-nui-components/message_strip.hpp>
#include <script-nui-components/spinner.hpp>
#include <ui5-sap-icons/icons/locked.hpp>
#include <ui5-sap-icons/icons/save.hpp>
#include <ui5-sap-icons/icons/sys-monitor.hpp>

#include <fmt/format.h>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/utility/functions.hpp>
#include <nui/frontend/val.hpp>

#include <string>
#include <utility>

namespace Components
{
    namespace
    {
        namespace Snc = ScriptNuiComponents;

        Nui::val codeEditorUtility()
        {
            return Nui::val::global("codeEditor");
        }

        bool isSet(Nui::val const& value)
        {
            return !value.isUndefined() && !value.isNull();
        }

        std::string fileNameOf(Paths::LocalPath const& path)
        {
            if (const auto name = path.filename(); name)
                return name->value();
            return path.toUtf8();
        }

        std::string readOnlyTooltip(SharedData::DocumentReadOnlyReason reason)
        {
            switch (reason)
            {
                case SharedData::DocumentReadOnlyReason::OwnedByAnotherUser:
                    return language->get("documentEditor", "readOnlyOwnedByAnotherUser");
                case SharedData::DocumentReadOnlyReason::WriteProtected:
                    return language->get("documentEditor", "readOnlyWriteProtected");
            }
            return {};
        }
    }

    struct DocumentEditor::Implementation
    {
        Documents::DocumentStore* store;
        Ids::DocumentId id;
        Nui::val editor{Nui::val::undefined()};
        /** @brief Ctrl+S of this editor, disposed before it. */
        Nui::val saveAction{Nui::val::undefined()};

        Implementation(Documents::DocumentStore* store, Ids::DocumentId id)
            : store{store}
            , id{std::move(id)}
        {}

        ~Implementation()
        {
            if (isSet(saveAction))
                saveAction.call<void>("dispose");
            if (isSet(editor))
                codeEditorUtility().call<void>("dispose", editor);
        }

        Implementation(Implementation const&) = delete;
        Implementation(Implementation&&) = delete;
        Implementation& operator=(Implementation const&) = delete;
        Implementation& operator=(Implementation&&) = delete;

        void attach(Nui::val host, Documents::Document const& document, std::function<void()> onSaveKey)
        {
            if (!document.model || isSet(editor))
                return;
            editor = document.model->attach(host, document.readOnly.has_value());
            saveAction = codeEditorUtility().call<Nui::val>("onSaveKey", editor, Nui::bind(std::move(onSaveKey)));
        }

        Nui::ElementRenderer saveStateMark(Documents::Document const& document)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Attributes::title;
            using Nui::Elements::div;
            using Nui::Elements::span;

            // clang-format off
            return span{
                class_ = "document-editor-save-state",
                TEST_ID("document-save-state")
            }(
                observe(document.dirty, document.saveState),
                [&document]() -> Nui::ElementRenderer {
                    if (document.saveState.value() == Documents::SaveState::Saving)
                        return span{class_ = "document-editor-save-state-saving"}(
                            Snc::spinner({.size = "12px", .thickness = "2px", .color = std::nullopt}),
                            span{class_ = "document-editor-save-state-text"}(language->get("documentEditor", "saving"))
                        );
                    if (document.dirty.value())
                        return span{class_ = "document-editor-save-state-unsaved"}(
                            span{class_ = "document-editor-unsaved-dot"}(),
                            span{class_ = "document-editor-save-state-text"}(language->get("documentEditor", "unsaved"))
                        );
                    return Nui::nil();
                }
            );
            // clang-format on
        }

        Nui::ElementRenderer saveButton(Documents::Document const& document, std::function<void()> onSave)
        {
            using namespace Nui::Attributes;
            using Nui::Attributes::title;

            const auto tooltip = language->get("documentEditor", "saveTooltip");
            // clang-format off
            return Snc::button({
                .text = language->get("documentEditor", "save"),
                .icon = Ui5Icons::save(),
                .attributes = {
                    TEST_ID("document-save")
                    "data-class"_attr = "document-editor-save",
                    type = "button",
                    title = tooltip,
                    "aria-label"_attr = tooltip,
                    "aria-keyshortcuts"_attr = "Control+S",
                    disabled = observe(document.dirty, document.saveState).generate([&document]() {
                        return !document.dirty.value() || document.saveState.value() == Documents::SaveState::Saving;
                    }),
                    onClick = std::move(onSave),
                },
                .styleVariant = observe(document.dirty).generate([](bool dirty) {
                    return dirty ? Snc::StyleVariant::Primary : Snc::StyleVariant::Regular;
                }),
            });
            // clang-format on
        }

        Nui::ElementRenderer readOnlyMark(SharedData::DocumentReadOnlyReason reason)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Attributes::title;
            using Nui::Elements::div;
            using Nui::Elements::span;

            // clang-format off
            return span{
                class_ = "document-editor-read-only",
                TEST_ID("document-read-only")
                title = readOnlyTooltip(reason),
            }(
                Ui5Icons::locked(),
                span{class_ = "document-editor-read-only-text"}(language->get("documentEditor", "readOnly"))
            );
            // clang-format on
        }

        Nui::ElementRenderer header(Documents::Document const& document, std::function<void()> onSave)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Attributes::title;
            using Nui::Elements::div;
            using Nui::Elements::span;

            auto const& path = document.origin.toUtf8();
            const auto name = fileNameOf(document.origin);
            const auto directories = path.substr(0, path.size() - name.size());

            // clang-format off
            return div{class_ = "document-editor-header"}(
                span{class_ = "document-editor-origin"}(
                    Ui5Icons::sys_monitor(),
                    span{class_ = "document-editor-origin-label"}(language->get("documentEditor", "local"))
                ),
                span{
                    class_ = "document-editor-path",
                    TEST_ID("document-path")
                    title = path,
                }(
                    span{class_ = "document-editor-directories"}(directories),
                    span{class_ = "document-editor-file-name"}(name)
                ),
                document.readOnly
                    ? readOnlyMark(*document.readOnly)
                    : span{class_ = "document-editor-save-area"}(saveStateMark(document), saveButton(document, onSave))
            );
            // clang-format on
        }

        Nui::ElementRenderer saveFailedBanner(Documents::Document const& document, std::function<void()> onRetry)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Attributes::title;
            using Nui::Elements::div;
            using Nui::Elements::span;

            // clang-format off
            return Snc::messageStrip({
                .text = fmt::format(
                    fmt::runtime(language->get("documentEditor", "saveFailed")), document.lastSaveFailure.message
                ),
                .styleVariant = Snc::StyleVariant::Danger,
                .actions = Snc::button({
                    .text = language->get("documentEditor", "retry"),
                    .attributes = {
                        TEST_ID("document-save-retry")
                        type = "button",
                        onClick = std::move(onRetry),
                    },
                }),
                .attributes = {
                    TEST_ID("document-save-failed")
                    "data-class"_attr = "document-editor-banner",
                    title = document.origin.toUtf8(),
                },
            });
            // clang-format on
        }
    };

    DocumentEditor::DocumentEditor(Documents::DocumentStore* store, Ids::DocumentId id)
        : impl_{std::make_unique<Implementation>(store, std::move(id))}
    {}

    ROAR_PIMPL_SPECIAL_FUNCTIONS_IMPL(DocumentEditor);

    Nui::ElementRenderer DocumentEditor::operator()()
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;

        auto const* const document = impl_->store->find(impl_->id);
        if (document == nullptr)
            return Nui::nil();

        const auto onSave = [this]()
        {
            save();
        };

        // clang-format off
        return div{
            class_ = "document-editor",
            TEST_ID("document-editor")
            TEST_ATTRIBUTE("document-id", impl_->id.value())
            TEST_ATTRIBUTE("path", document->origin.toUtf8())
            TEST_ATTRIBUTE("dirty", document->dirty)
        }(
            div{class_ = "document-editor-top"}(
                // Only a failure swaps the header, Idle and Saving keep it (and a focused Save).
                observe(document->saveFailed),
                [this, document, onSave]() -> Nui::ElementRenderer {
                    if (document->saveFailed.value())
                        return impl_->saveFailedBanner(*document, onSave);
                    return impl_->header(*document, onSave);
                }
            ),
            div{
                class_ = "document-editor-text",
                TEST_ID("document-text")
                reference.onMaterialize([this, document, onSave](Nui::val element) {
                    impl_->attach(std::move(element), *document, onSave);
                }),
            }()
        );
        // clang-format on
    }

    void DocumentEditor::save()
    {
        auto const* const document = impl_->store->find(impl_->id);
        if (document == nullptr || document->readOnly || !document->dirty.value() ||
            document->saveState.value() == Documents::SaveState::Saving)
        {
            return;
        }
        // The header follows the document's save state, nothing else waits for the result.
        impl_->store->save(impl_->id, [](std::expected<void, Documents::SaveFailure> const&) {});
        Nui::globalEventContext.executeActiveEventsImmediately();
    }
}
