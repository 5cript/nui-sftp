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
#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>

namespace
{
    Nui::val contentPanelManager()
    {
        return Nui::val::global("contentPanelManager");
    }

    /**
     * @brief Why an open failed: the system's or the server's message, else the failure in words.
     */
    std::string openFailureText(Documents::OpenFailure const& failure)
    {
        if (!failure.message.empty())
            return failure.message;
        if (failure.failure == SharedData::DocumentOpenFailure::NotConnected)
            return language->get("documentEditor", "openNotConnected");
        if (failure.failure == SharedData::DocumentOpenFailure::NotAFile)
            return language->get("documentEditor", "openNotAFile");
        return language->get("documentEditor", "openFailed");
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
    /** @brief The server the session's remote side shows, nothing before it is connected. */
    std::optional<RemoteBinding> remote{};
    std::unordered_map<std::string, View> views{};
    Utility::LifetimeToken lifetime{};

    explicit Implementation(Params params)
        : params{std::move(params)}
    {}

    std::optional<Ids::DocumentId> shownDocumentOf(Documents::Origin const& origin) const
    {
        for (auto const& id : params.store->openDocuments().documentsOf(params.owner))
        {
            auto const* const document = params.store->find(id);
            if (document != nullptr && Documents::sameFile(document->origin, origin) && views.contains(id.value()))
                return id;
        }
        return std::nullopt;
    }

    /**
     * @brief Brings the tab of the document of @p origin to the front, false when the session shows none.
     */
    bool activateShown(Documents::Origin const& origin) const
    {
        const auto shown = shownDocumentOf(origin);
        if (shown)
            contentPanelManager().call<bool>("activateDocumentTab", params.sessionLayoutId, shown->value());
        return shown.has_value();
    }

    /**
     * @brief What an open hands its answer to: a tab for the document, or the failure shown.
     */
    std::function<void(std::expected<Ids::DocumentId, Documents::OpenFailure> const&)>
    onOpened(Documents::Origin origin, std::function<void()> openExternally)
    {
        return lifetime.guarded(
            [this, origin = std::move(origin), openExternally = std::move(openExternally)](
                std::expected<Ids::DocumentId, Documents::OpenFailure> const& opened
            ) mutable
            {
                if (!opened)
                    return showOpenFailure(origin, opened.error(), std::move(openExternally));
                if (!contentPanelManager().call<bool>("addDocumentTab", params.sessionLayoutId, opened->value()))
                {
                    Log::error("The tab of a document could not be added");
                    params.store->close(*opened);
                }
            }
        );
    }

    static Nui::val titleOf(Documents::Document const& document)
    {
        auto title = Nui::val::object();
        title.set("label", Documents::fileNameOf(document.origin));
        title.set("caption", Documents::originText(document.origin));
        title.set("dirty", document.dirty.value());
        title.set("saving", document.saveState.value() == Documents::SaveState::Saving);
        return title;
    }

    void updateTitle(Documents::Document const& document)
    {
        const auto title = titleOf(document);
        contentPanelManager().call<bool>("setDocumentTitle", params.sessionLayoutId, document.id.value(), title);
    }

    void showOpenFailure(
        Documents::Origin const& origin,
        Documents::OpenFailure const& failure,
        std::function<void()> openExternally
    )
    {
        if (failure.failure == SharedData::DocumentOpenFailure::TooLarge)
        {
            params.confirmDialog->open({
                .headerText = language->get("documentEditor", "tooLargeHeader"),
                .text = fmt::format(
                    fmt::runtime(language->get("documentEditor", "tooLargeText")),
                    Documents::fileNameOf(origin),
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
                fmt::runtime(language->get("documentEditor", "openFailedHeader")), Documents::fileNameOf(origin)
            ),
            .text = openFailureText(failure),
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
    if (impl_->activateShown(path))
        return;
    impl_->params.store->openLocal(path, impl_->params.owner, impl_->onOpened(path, std::move(openExternally)));
}

void DocumentTabs::bindRemote(RemoteBinding binding)
{
    impl_->remote = std::move(binding);
    impl_->params.store->rebind(impl_->params.owner, impl_->remote->sessionId, impl_->remote->server);
    impl_->params.store->restoreBackups(
        impl_->params.owner,
        impl_->remote->sessionId,
        impl_->remote->server,
        impl_->lifetime.guarded(
            [this](Ids::DocumentId const& restored)
            {
                if (!contentPanelManager().call<bool>(
                        "addDocumentTab", impl_->params.sessionLayoutId, restored.value()
                    ))
                {
                    Log::error("The tab of a restored document could not be added");
                    impl_->params.store->close(restored);
                }
            }
        )
    );
}

void DocumentTabs::showConnection(Documents::Connection connection)
{
    impl_->params.store->setConnection(impl_->params.owner, connection);
}

bool DocumentTabs::canOpenRemote() const
{
    return impl_->remote.has_value();
}

bool DocumentTabs::canOpenBackup(SharedData::DocumentBackup const& backup) const
{
    return impl_->remote.has_value() && Documents::isBackupOf(backup.server, impl_->remote->server);
}

void DocumentTabs::openBackup(SharedData::DocumentBackup const& backup)
{
    if (const auto open = impl_->params.store->documentOfBackup(backup.id); open)
    {
        auto const* const document = impl_->params.store->find(*open);
        if (document != nullptr && document->owner == impl_->params.owner)
            return show(*open);
    }
    if (!canOpenBackup(backup))
        return Log::error("A local copy was to open in a session of another server");
    auto origin = Documents::RemoteOrigin{
        .sessionId = impl_->remote->sessionId,
        .server = impl_->remote->server,
        .path = backup.path,
    };
    impl_->params.store->openBackup(
        impl_->params.owner, origin.sessionId, origin.server, backup, impl_->onOpened(origin, {})
    );
}

void DocumentTabs::openRemote(Paths::RemotePath const& path, std::function<void()> openExternally)
{
    if (!impl_->remote)
        return Log::error("A remote file was to open in the editor before the session's server was known");
    auto origin = Documents::RemoteOrigin{
        .sessionId = impl_->remote->sessionId,
        .server = impl_->remote->server,
        .path = path,
    };
    if (impl_->activateShown(origin))
        return;
    auto onOpened = impl_->onOpened(origin, std::move(openExternally));
    impl_->params.store->openRemote(std::move(origin), impl_->params.owner, std::move(onOpened));
}

void DocumentTabs::show(Ids::DocumentId const& id)
{
    contentPanelManager().call<bool>("activateDocumentTab", impl_->params.sessionLayoutId, id.value());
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
        // An earlier request that waited for the same save closed it already.
        if (impl_->params.store->find(id) == nullptr)
            return;
        contentPanelManager().call<bool>("closeDocumentTab", impl_->params.sessionLayoutId, documentId);
        impl_->params.store->close(id);
    };
    if (!impl_->params.store->openDocuments().isUnsaved(id))
        return close();
    auto mayAsk = impl_->params.mayAsk;
    if (mayAsk && !mayAsk())
        return;
    Documents::askAboutUnsaved({
        .store = impl_->params.store,
        .confirmDialog = impl_->params.confirmDialog,
        .documents = {id},
        // A close that waited for a save leaves the question to the window's close that started meanwhile.
        .stillAsking =
            [alive = impl_->lifetime.watch(), mayAsk = std::move(mayAsk)]()
        {
            return !alive.expired() && (!mayAsk || mayAsk());
        },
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
