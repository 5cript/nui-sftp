#include <frontend/session_components/document_tabs.hpp>
#include <frontend/components/document_editor.hpp>
#include <frontend/dialog/confirm_dialog.hpp>
#include <frontend/documents/document_store.hpp>
#include <frontend/documents/unsaved_sequence.hpp>
#include <frontend/notifications.hpp>
#include <log/log.hpp>
#include <text_document/detect.hpp>
#include <utility/language.hpp>
#include <utility/lifetime_token.hpp>

#include <boost/describe/enum_to_string.hpp>
#include <fmt/format.h>
#include <nui/frontend/dom/element.hpp>
#include <nui/event_system/event_context.hpp>
#include <nui/event_system/listen.hpp>

#include <algorithm>
#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <variant>

namespace
{
    static_assert(
        Persistence::doubleClickEditorSizeLimit == TextDocument::binarySampleSize,
        "the double click opens text files whose whole content detect() reads"
    );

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

    /**
     * @brief Whether a double click hands a file to the external program, without a question, for @p failure.
     */
    bool opensExternallyOnDoubleClick(Documents::OpenFailure const& failure)
    {
        return failure.failure == SharedData::DocumentOpenFailure::TooLarge ||
            failure.failure == SharedData::DocumentOpenFailure::NotAFile;
    }

    /**
     * @brief The size limit of an open that @p opening asks for below the editor options'.
     */
    std::optional<std::uint64_t> sizeLimitOf(EditorOpening opening)
    {
        if (opening == EditorOpening::DoubleClick)
            return Persistence::doubleClickEditorSizeLimit;
        return std::nullopt;
    }

    /**
     * @brief Where the content panel puts a new document tab, from @p options.
     */
    Nui::val placementOf(Persistence::EditorOptions const& options)
    {
        auto placement = Nui::val::object();
        placement.set("anchor", std::string{boost::describe::enum_to_string(options.documentPlacement.anchor, "")});
        placement.set("action", std::string{boost::describe::enum_to_string(options.documentPlacement.action, "")});
        placement.set("nextToLastDocument", options.nextToLastDocument);
        placement.set("front", options.documentsToFront);
        return placement;
    }
}

/**
 * @brief The opens without an answer. They go from one session of a workspace to the next one.
 */
struct DocumentOpens
{
    using Answer = std::expected<Ids::DocumentId, Documents::OpenFailure>;

    struct Open
    {
        Documents::Origin origin;
        /** @brief What asked for it, a later Open in Editor may change that. */
        EditorOpening opening;
        /** @brief Hands the file to its external program, may be empty. */
        std::function<void()> openExternally{};
    };

    /** @brief By request. */
    std::unordered_map<std::uint64_t, Open> pending{};
    std::uint64_t next{0u};
    /** @brief The session that shows the documents, empty without one. */
    std::function<void(Open, Answer const&)> onAnswer{};
};

struct DocumentTabs::Implementation
{
    /** @brief A document shown in a tab of the session, with the listeners that keep the tab's marks current. */
    struct View
    {
        std::unique_ptr<Components::DocumentEditor> editor;
        std::shared_ptr<Nui::Dom::Element> element;
        std::shared_ptr<void> dirtyListener;
        std::shared_ptr<void> saveStateListener;
        std::shared_ptr<void> movesListener;
    };

    Params params;
    /** @brief The server the session's remote side shows, nothing before it is connected. */
    std::optional<RemoteBinding> remote{};
    std::unordered_map<std::string, View> views{};
    /** @brief So a second open of one file waits for the first. Never nullptr. */
    std::shared_ptr<DocumentOpens> opens{std::make_shared<DocumentOpens>()};
    bool hasLayout{false};
    Utility::LifetimeToken lifetime{};

    explicit Implementation(Params params)
        : params{std::move(params)}
    {
        answerOpens();
    }

    ~Implementation()
    {
        opens->onAnswer = {};
    }

    Implementation(Implementation const&) = delete;
    Implementation(Implementation&&) = delete;
    Implementation& operator=(Implementation const&) = delete;
    Implementation& operator=(Implementation&&) = delete;

    /** @brief The answers of the opens come here from now on. */
    void answerOpens()
    {
        opens->onAnswer = [this](DocumentOpens::Open open, DocumentOpens::Answer const& answer)
        {
            onAnswer(std::move(open), answer);
        };
    }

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
     * @brief Whether the session shows the file of @p origin, or opens it now: its tab comes to the front, if any. An
     *        Open in Editor (@p opening) of a file a double click opens makes that open one of Open in Editor.
     */
    bool shownOrOpening(Documents::Origin const& origin, EditorOpening opening)
    {
        if (activateShown(origin))
            return true;
        const auto pending = std::ranges::find_if(
            opens->pending,
            [&origin](auto const& open)
            {
                return Documents::sameFile(open.second.origin, origin);
            }
        );
        if (pending == opens->pending.end())
            return false;
        if (opening == EditorOpening::OpenInEditor)
            pending->second.opening = EditorOpening::OpenInEditor;
        return true;
    }

    /**
     * @brief Notes @p open until its answer, which goes to the function returned.
     */
    std::function<void(DocumentOpens::Answer const&)> note(DocumentOpens::Open open)
    {
        const auto request = opens->next++;
        opens->pending.emplace(request, std::move(open));
        return [opens = opens, request, store = params.store](DocumentOpens::Answer const& answer)
        {
            auto asked = opens->pending.extract(request);
            if (!asked.empty() && opens->onAnswer)
                return opens->onAnswer(std::move(asked.mapped()), answer);
            // Nobody waits for the document any more.
            if (answer)
                store->close(*answer);
        };
    }

    /**
     * @brief A tab for the document that was opened, or the failure shown.
     */
    void onAnswer(DocumentOpens::Open open, DocumentOpens::Answer const& opened)
    {
        const bool doubleClick = open.opening == EditorOpening::DoubleClick;
        if (!opened)
        {
            if (doubleClick && opensExternallyOnDoubleClick(opened.error()))
                return handToExternalProgram(open.openExternally);
            return showOpenFailure(open.origin, opened.error(), std::move(open.openExternally));
        }
        if (doubleClick && isBinary(*opened))
        {
            params.store->close(*opened);
            return handToExternalProgram(open.openExternally);
        }
        addTab(*opened, "The tab of a document could not be added");
    }

    /** @brief Hands the file to its external program, when the open has one. */
    static void handToExternalProgram(std::function<void()> const& openExternally)
    {
        if (openExternally)
            openExternally();
    }

    /** @brief Whether the document @p id was detected as binary, so it shows in Hex. */
    bool isBinary(Ids::DocumentId const& id) const
    {
        auto const* const document = params.store->find(id);
        return document != nullptr && document->detection.mode == TextDocument::DocumentMode::Hex;
    }

    /**
     * @brief Shows the document @p id in a tab where the editor options place it, or closes it with @p failure logged.
     *        Before there is a layout it waits for onLayoutAdded().
     */
    void addTab(Ids::DocumentId const& id, std::string_view failure)
    {
        if (!hasLayout)
            return;
        const auto placement = placementOf(params.store->editorOptions().value());
        if (!contentPanelManager().call<bool>("addDocumentTab", params.sessionLayoutId, id.value(), placement))
        {
            Log::error("{}", failure);
            params.store->close(id);
        }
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
        if (failure.failure == SharedData::DocumentOpenFailure::TooLarge && openExternally)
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
                        if (button == ConfirmDialog::Button::Yes)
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

DocumentTabs::Snapshot DocumentTabs::snapshot()
{
    std::erase_if(
        impl_->opens->pending,
        [](auto const& open)
        {
            if (!std::holds_alternative<Documents::RemoteOrigin>(open.second.origin))
                return false;
            Notifications::warning(
                fmt::format(
                    "{}: {}",
                    fmt::format(
                        fmt::runtime(language->get("documentEditor", "openFailedHeader")),
                        Documents::fileNameOf(open.second.origin)
                    ),
                    language->get("documentEditor", "openNotConnected")
                )
            );
            return true;
        }
    );
    // It belongs to a panel of this session.
    for (auto& [request, open] : impl_->opens->pending)
        open.openExternally = {};
    impl_->opens->onAnswer = {};
    return {.opens = std::exchange(impl_->opens, std::make_shared<DocumentOpens>())};
}

void DocumentTabs::showSnapshot(Snapshot snapshot)
{
    impl_->opens = std::move(snapshot.opens);
    impl_->answerOpens();
}

void DocumentTabs::onLayoutAdded()
{
    impl_->hasLayout = true;
    for (auto const& id : impl_->params.store->openDocuments().documentsOf(impl_->params.owner))
    {
        if (!impl_->views.contains(id.value()))
            impl_->addTab(id, "The tab of a document without one could not be added");
    }
}

void DocumentTabs::openLocal(Paths::LocalPath const& path, std::function<void()> openExternally, EditorOpening opening)
{
    if (impl_->shownOrOpening(path, opening))
        return;
    impl_->params.store->openLocal(
        path,
        impl_->params.owner,
        sizeLimitOf(opening),
        impl_->note({.origin = path, .opening = opening, .openExternally = std::move(openExternally)})
    );
}

bool DocumentTabs::doubleClickTriesEditor(SharedData::DirectoryEntry const& entry) const
{
    return Persistence::doubleClickTriesEditor(impl_->params.store->editorOptions().value(), entry);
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
                impl_->addTab(restored, "The tab of a restored document could not be added");
            }
        )
    );
}

void DocumentTabs::unbindRemote()
{
    impl_->remote.reset();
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
    return impl_->remote.has_value() && Documents::isBackupOf(backup, impl_->remote->server);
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
        impl_->params.owner,
        origin.sessionId,
        origin.server,
        backup,
        impl_->note({.origin = origin, .opening = EditorOpening::OpenInEditor})
    );
}

void DocumentTabs::openRemote(
    Paths::RemotePath const& path,
    std::function<void()> openExternally,
    EditorOpening opening
)
{
    if (!impl_->remote)
        return Log::error("A remote file was to open in the editor before the session's server was known");
    auto origin = Documents::RemoteOrigin{
        .sessionId = impl_->remote->sessionId,
        .server = impl_->remote->server,
        .path = path,
    };
    if (impl_->shownOrOpening(origin, opening))
        return;
    auto onOpened =
        impl_->note({.origin = origin, .opening = opening, .openExternally = std::move(openExternally)});
    impl_->params.store->openRemote(std::move(origin), impl_->params.owner, sizeLimitOf(opening), std::move(onOpened));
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

    auto editor = std::make_unique<Components::DocumentEditor>(
        impl_->params.store, impl_->params.confirmDialog, impl_->params.inputDialog, id
    );
    auto element = Nui::Dom::makeStandaloneElement((*editor)());
    const auto onChange = [this, id](auto const&)
    {
        if (auto const* const changed = impl_->params.store->find(id); changed != nullptr)
            impl_->updateTitle(*changed);
    };
    auto dirtyListener = Nui::smartListen(document->dirty, onChange);
    auto saveStateListener = Nui::smartListen(document->saveState, onChange);
    auto movesListener = Nui::smartListen(
        document->moves,
        [this, id, onChange](auto const& moves)
        {
            onChange(moves);
            auto const* const moved = impl_->params.store->find(id);
            if (moved != nullptr && impl_->params.onMoved)
                impl_->params.onMoved(moved->origin);
        }
    );
    auto& view = impl_->views[documentId] = Implementation::View{
        .editor = std::move(editor),
        .element = std::move(element),
        .dirtyListener = std::make_shared<decltype(dirtyListener)>(std::move(dirtyListener)),
        .saveStateListener = std::make_shared<decltype(saveStateListener)>(std::move(saveStateListener)),
        .movesListener = std::make_shared<decltype(movesListener)>(std::move(movesListener)),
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
