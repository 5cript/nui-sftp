#include <frontend/session_components/document_tabs.hpp>
#include <frontend/components/document_editor.hpp>
#include <frontend/dialog/confirm_dialog.hpp>
#include <frontend/documents/document_store.hpp>
#include <frontend/documents/unsaved_sequence.hpp>
#include <log/log.hpp>
#include <utility/language.hpp>
#include <utility/lifetime_token.hpp>

#include <fmt/format.h>
#include <nui/frontend/dom/element.hpp>
#include <nui/event_system/event_context.hpp>
#include <nui/event_system/listen.hpp>

#include <algorithm>
#include <unordered_map>
#include <utility>

namespace
{
    Nui::val contentPanelManager()
    {
        return Nui::val::global("contentPanelManager");
    }
}

struct DocumentTabs::Implementation
{
    /** @brief A document shown in a tab of the session, with the listeners that keep the tab's marks current. */
    struct View
    {
        std::unique_ptr<Components::DocumentEditor> editor;
        std::shared_ptr<Nui::Dom::Element> element;
        std::shared_ptr<void> dirtyListener;
        std::shared_ptr<void> saveStateListener;
    };

    Params params;
    std::unordered_map<std::string, View> views{};
    Utility::LifetimeToken lifetime{};

    explicit Implementation(Params params)
        : params{std::move(params)}
    {}

    std::optional<Ids::DocumentId> shownDocumentOf(Paths::LocalPath const& path) const
    {
        for (auto const& id : params.store->openDocuments().documentsOf(params.owner))
        {
            auto const* const document = params.store->find(id);
            if (document != nullptr && document->origin == path && views.contains(id.value()))
                return id;
        }
        return std::nullopt;
    }

    static Nui::val titleOf(Documents::Document const& document)
    {
        auto title = Nui::val::object();
        title.set("label", Documents::fileNameOf(document.origin));
        title.set("caption", document.origin.toUtf8());
        title.set("dirty", document.dirty.value());
        title.set("saving", document.saveState.value() == Documents::SaveState::Saving);
        return title;
    }

    void updateTitle(Documents::Document const& document)
    {
        const auto title = titleOf(document);
        contentPanelManager().call<bool>("setDocumentTitle", params.sessionLayoutId, document.id.value(), title);
    }

    void showOpenFailure(Paths::LocalPath const& path, Documents::OpenFailure const& failure, std::function<void()> openExternally)
    {
        if (failure.failure == SharedData::DocumentOpenFailure::TooLarge)
        {
            params.confirmDialog->open({
                .headerText = language->get("documentEditor", "tooLargeHeader"),
                .text = fmt::format(
                    fmt::runtime(language->get("documentEditor", "tooLargeText")),
                    Documents::fileNameOf(path),
                    failure.size
                ),
                .buttons = ConfirmDialog::Button::Yes | ConfirmDialog::Button::No,
                // The session may be gone by the answer.
                .onClose = lifetime.guarded(
                    [openExternally = std::move(openExternally)](std::optional<ConfirmDialog::Button> button)
                    {
                        if (button == ConfirmDialog::Button::Yes && openExternally)
                            openExternally();
                    }
                ),
            });
            return;
        }
        params.confirmDialog->open({
            .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
            .headerText = fmt::format(
                fmt::runtime(language->get("documentEditor", "openFailedHeader")), Documents::fileNameOf(path)
            ),
            .text = failure.message,
            .buttons = ConfirmDialog::Button::Ok,
        });
    }
};

DocumentTabs::DocumentTabs(Params params)
    : impl_{std::make_unique<Implementation>(std::move(params))}
{}

ROAR_PIMPL_SPECIAL_FUNCTIONS_IMPL(DocumentTabs);

void DocumentTabs::openLocal(Paths::LocalPath const& path, std::function<void()> openExternally)
{
    if (const auto shown = impl_->shownDocumentOf(path); shown)
    {
        contentPanelManager().call<bool>("activateDocumentTab", impl_->params.sessionLayoutId, shown->value());
        return;
    }
    impl_->params.store->openLocal(
        path,
        impl_->params.owner,
        impl_->lifetime.guarded(
            [this, path, openExternally = std::move(openExternally)](
                std::expected<Ids::DocumentId, Documents::OpenFailure> const& opened
            ) mutable
            {
                if (!opened)
                    return impl_->showOpenFailure(path, opened.error(), std::move(openExternally));
                if (!contentPanelManager().call<bool>("addDocumentTab", impl_->params.sessionLayoutId, opened->value()))
                {
                    Log::error("The tab of a document could not be added");
                    impl_->params.store->close(*opened);
                }
            }
        )
    );
}

Nui::val DocumentTabs::makeView(std::string const& documentId)
{
    const auto id = Ids::makeDocumentId(documentId);
    auto const* const document = impl_->params.store->find(id);
    if (document == nullptr || document->owner != impl_->params.owner || impl_->views.contains(documentId))
        return Nui::val::undefined();

    auto editor = std::make_unique<Components::DocumentEditor>(impl_->params.store, impl_->params.confirmDialog, id);
    auto element = Nui::Dom::makeStandaloneElement((*editor)());
    const auto onChange = [this, id](auto const&)
    {
        if (auto const* const changed = impl_->params.store->find(id); changed != nullptr)
            impl_->updateTitle(*changed);
    };
    auto dirtyListener = Nui::smartListen(document->dirty, onChange);
    auto saveStateListener = Nui::smartListen(document->saveState, onChange);
    auto& view = impl_->views[documentId] = Implementation::View{
        .editor = std::move(editor),
        .element = std::move(element),
        .dirtyListener = std::make_shared<decltype(dirtyListener)>(std::move(dirtyListener)),
        .saveStateListener = std::make_shared<decltype(saveStateListener)>(std::move(saveStateListener)),
    };
    Nui::globalEventContext.executeActiveEventsImmediately();
    auto made = Nui::val::object();
    made.set("node", view.element->val());
    made.set("title", Implementation::titleOf(*document));
    return made;
}

void DocumentTabs::dropView(std::string const& documentId)
{
    impl_->views.erase(documentId);
}

void DocumentTabs::requestClose(std::string const& documentId)
{
    const auto id = Ids::makeDocumentId(documentId);
    const auto close = [this, documentId, id]()
    {
        contentPanelManager().call<bool>("closeDocumentTab", impl_->params.sessionLayoutId, documentId);
        impl_->params.store->close(id);
    };
    if (!impl_->params.store->openDocuments().isUnsaved(id))
        return close();
    Documents::askAboutUnsaved({
        .store = impl_->params.store,
        .confirmDialog = impl_->params.confirmDialog,
        .documents = {id},
        .show = impl_->lifetime.guarded(
            [this](Ids::DocumentId const& shown)
            {
                contentPanelManager().call<bool>("activateDocumentTab", impl_->params.sessionLayoutId, shown.value());
            }
        ),
        // The session may be gone by the answer, its documents with it.
        .onAnswered = impl_->lifetime.guarded(
            [close](std::vector<Ids::DocumentId> const&)
            {
                close();
            }
        ),
    });
}
