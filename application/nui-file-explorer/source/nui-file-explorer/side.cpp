#include <nui-file-explorer/side.hpp>
#include <nui-file-explorer/drop_handler.hpp>
#include <nui-file-explorer/transfer_target.hpp>

#include <nui/frontend/elements.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/api/console.hpp>
#include <nui/event_system/listen.hpp>
#include <nui/frontend/api/keyboard_event.hpp>
#include <nui/frontend/api/mouse_event.hpp>
#include <nui/frontend/api/drag_event.hpp>
#include <nui/frontend/api/event.hpp>
#include <nui/frontend/api/dom_rect.hpp>

#include <utility/enum_string_convert.hpp>
#include <utility/format_bytes.hpp>
#include <utility/algorithm/case_convert.hpp>
#include <utility/fuzzy_search.hpp>

#include <script-nui-components/button.hpp>
#include <script-nui-components/text_input.hpp>
#include <script-nui-components/pagination.hpp>
#include <nui/frontend/utility/functions.hpp>
#include <ui5-sap-icons/icons/show.hpp>
#include <ui5-sap-icons/icons/hide.hpp>
#include <ui5-sap-icons/icons/refresh.hpp>
#include <ui5-sap-icons/icons/search.hpp>
#include <ui5-sap-icons/icons/menu.hpp>
#include <ui5-sap-icons/icons/copy.hpp>
#include <ui5-sap-icons/icons/move.hpp>
#include <ui5-sap-icons/icons/paste.hpp>
#include <ui5-sap-icons/icons/scissors.hpp>
#include <ui5-sap-icons/icons/screen-split-one.hpp>
#include <ui5-sap-icons/icons/screen-split-two.hpp>
#include <ui5-sap-icons/icons/warning.hpp>
#include <ui5-sap-icons/icons/slim-arrow-down.hpp>
#include <ui5-sap-icons/icons/accept.hpp>
#include <ui5-sap-icons/icons/resize-horizontal.hpp>

#include <string>
#include <string_view>

using namespace std::string_literals;

namespace NuiFileExplorer
{
    namespace
    {
        // How long the type-ahead buffer survives between keystrokes. A new keystroke
        // resets this; once it expires the buffer is cleared and the highlight is lifted.
        constexpr int typeAheadIdleTimeoutMs = 750;

        /**
         * @brief A document-wide unique id for an origin menu, several file explorers can be open at once.
         */
        std::string nextOriginMenuId(std::string_view where)
        {
            static unsigned int originMenuCount = 0u;
            return fmt::format("nfe-origin-{}-{}", where, ++originMenuCount);
        }

        /**
         * @brief Whether @p target is a control or in one, which has its own use for Enter and Space.
         */
        bool isInControl(Nui::val const& target)
        {
            return !target.call<Nui::val>("closest", "button, a[href], input, select, textarea"s).isNull();
        }

        /**
         * @brief The button @p target is or is in, null for none. One that opens a menu does not count, its menu is
         *        used with the keys after a click.
         */
        Nui::val buttonAround(Nui::val const& target)
        {
            return target.call<Nui::val>("closest", "button:not([aria-haspopup])"s);
        }

        /**
         * @brief The arrow that shows the origin opens a menu.
         */
        Nui::ElementRenderer originChevron()
        {
            using namespace Nui::Attributes;
            using namespace Nui::Attributes::Literals;
            using Nui::Elements::span;

            return span{
                class_ = "nui-file-grid-origin-chevron",
                "aria-hidden"_attr = "true",
            }(Ui5Icons::slim_arrow_down());
        }
    }

    Side::Side(SideSettings settings, std::unique_ptr<ISideModel> model)
        : impl_(std::make_unique<SideImplementation>(std::move(settings), std::move(model)))
        , iconFlavor_{}
        , tilesFlavor_{}
        , tableFlavor_{}
        , places_{}
    {}
    void Side::initialize(ISideHost& host)
    {
        iconFlavor_ = std::make_unique<IconFlavor>(*this, IconFlavor::Layout::Icons);
        tilesFlavor_ = std::make_unique<IconFlavor>(*this, IconFlavor::Layout::Tiles);
        tableFlavor_ = std::make_unique<TableFlavor>(*this);
        impl_->host = &host;
        if (kindSettings() && host.kinds().value().size() > 1)
        {
            impl_->originCardMenu.emplace(
                ScriptNuiComponents::Popover::Options{.id = nextOriginMenuId("card")},
                originMenu(&impl_->originCardMenu)
            );
            impl_->originChipMenu.emplace(
                ScriptNuiComponents::Popover::Options{.id = nextOriginMenuId("chip")},
                originMenu(&impl_->originChipMenu)
            );
        }

        // Any path change is a navigation start. updateItems() clears the loading state when the
        // listing arrives, so the listener only has to mark the start.
        impl_->currentPathListener = Nui::smartListen(
            impl_->model->currentPath(),
            [this](auto const& path) {
                impl_->pendingSelection.onPathChanged(path);
                beginNavigationLoading();
            }
        );

        // PgUp/PgDn should align with the pagination step so keyboard paging matches the footer.
        impl_->selectionManager.setPageJumpSize(static_cast<std::size_t>(std::max(1, impl_->pageSize.value())));
        // Items a filter hides are never acted on: select-all and shift ranges skip them.
        impl_->selectionManager.setVisibilityPredicate(
            [impl = impl_.get()](std::size_t index)
            {
                return impl->filterQuery.value().empty() ||
                    impl->filterMatchPosition.contains(static_cast<long long>(index));
            }
        );

        if (impl_->model->placesProvider() || impl_->model->favoritesProvider() || impl_->model->drivesProvider())
        {
            places_ = std::make_unique<Places>(
                *impl_->model,
                impl_->texts,
                [this](std::filesystem::path const& path)
                {
                    impl_->model->navigateTo(path);
                }
            );

            impl_->resizeObserver = Nui::val::global("ResizeObserver")
                                        .new_(
                                            Nui::bind(
                                                [this, aliveWeak = std::weak_ptr<bool>(impl_->alive)](Nui::val entries, Nui::val)
                                                {
                                                    if (!aliveWeak.lock())
                                                        return;
                                                    const auto width = entries[0]["contentRect"]["width"].as<double>();
                                                    // A hidden side keeps its Places as they are.
                                                    if (!impl_->column.value())
                                                        return;
                                                    // Laid out for the first time, before it is painted.
                                                    if (!impl_->restoredScrollPositions.empty())
                                                        impl_->scrollTo(std::exchange(impl_->restoredScrollPositions, {}));
                                                    const bool wide = width >= 400.0;
                                                    if (wide != impl_->isPlacesWide.value())
                                                    {
                                                        impl_->isPlacesWide = wide;
                                                        Nui::globalEventContext.executeActiveEventsImmediately();
                                                    }
                                                },
                                                std::placeholders::_1,
                                                std::placeholders::_2
                                            )
                                        );
        }
    }
    Side::~Side()
    {
        // Tell the browser to stop delivering entries so no queued callback fires into
        // freed memory. The alive flag below is a belt-and-braces guard for any entry
        // already dispatched before disconnect takes effect.
        if (impl_ && !impl_->resizeObserver.isNull() && !impl_->resizeObserver.isUndefined())
            impl_->resizeObserver.call<void>("disconnect");
        if (impl_ && !impl_->typeAheadTimerHandle.isUndefined() &&
            !impl_->typeAheadTimerHandle.isNull())
        {
            Nui::val::global("clearTimeout")(impl_->typeAheadTimerHandle);
            impl_->typeAheadTimerHandle = Nui::val::undefined();
        }
        if (impl_ && !impl_->loadingHintTimerHandle.isUndefined() && !impl_->loadingHintTimerHandle.isNull())
        {
            Nui::val::global("clearTimeout")(impl_->loadingHintTimerHandle);
            impl_->loadingHintTimerHandle = Nui::val::undefined();
        }
        if (impl_)
            *impl_->alive = false;
    }
    Side::Side(Side&&) = default;
    Side& Side::operator=(Side&&) = default;

    void Side::processKeyboardEvent(Nui::WebApi::KeyboardEvent event)
    {
        auto actionWasTaken = Nui::ScopeExit(
            [&event]() noexcept
            {
                event.stopPropagation();
                event.preventDefault();
            }
        );

        if (event.key() == "Tab")
            impl_->buttonPressedByMouse = Nui::val::null();
        // A focused button is pressed with these, unless only a click left the focus there.
        if ((event.key() == "Enter" || event.key() == " ") && isInControl(event.target()) &&
            (impl_->buttonPressedByMouse.isNull() ||
                !buttonAround(event.target()).strictlyEquals(impl_->buttonPressedByMouse)))
        {
            actionWasTaken.disarm();
            return;
        }
        if (event.key() == "Escape" && closeMenus())
            return;
        if (event.key() == "F5")
        {
            closeMenus();
            impl_->model->onRefresh();
            return;
        }
        if (event.key() == "F2")
        {
            const auto selectedItems = this->selectedItems();
            if (selectedItems.size() == 1)
                impl_->model->onRename(selectedItems.front());
            return;
        }
        if (event.key() == "Delete")
        {
            const auto selectedItems = this->selectedItems();
            if (!selectedItems.empty())
                impl_->model->onDelete(selectedItems);
            return;
        }
        if (event.key() == "Enter")
        {
            const auto selectedItems = this->selectedItems();
            if (selectedItems.size() == 1)
                impl_->model->onActivateItem(selectedItems.front());
            return;
        }
        if (event.key() == "Backspace")
        {
            impl_->model->goBack();
            return;
        }
        if (event.key() == "h" && event.ctrlKey())
        {
            impl_->showHiddenFiles = !impl_->showHiddenFiles.value();
            if (impl_->settings.onShowHiddenFilesChanged)
                impl_->settings.onShowHiddenFilesChanged(impl_->showHiddenFiles.value());
            updateItems(true, false);
            return;
        }
        const auto commandKey = event.ctrlKey() || event.metaKey();
        if (commandKey && (event.key() == "c" || event.key() == "x"))
        {
            copyToClipboard(selectedItems(), event.key() == "x");
            return;
        }
        if (commandKey && event.key() == "v")
        {
            // A single selected directory takes the items.
            const auto selectedItems = this->selectedItems();
            const auto intoSelection = selectedItems.size() == 1 && selectedItems.front().isDirectoryLike();
            pasteClipboard(intoSelection ? std::optional{selectedItems.front()} : std::nullopt);
            return;
        }

        if (impl_->selectionManager.onKeyboardEvent(event))
            return;

        // Type-ahead: a printable single-ASCII-character key, no ctrl/alt/meta. Shift is
        // allowed (so "S" and "s" both work). The selection manager consumed arrow keys /
        // Home / End / PageUp / PageDown / Ctrl+A above, so any remaining single-char key
        // is fair game for type-ahead.
        const auto& key = event.key();
        if (!event.ctrlKey() && !event.altKey() && !event.metaKey() && key.size() == 1)
        {
            const auto c = static_cast<unsigned char>(key[0]);
            if (c >= 0x20 && c < 0x7F)
            {
                handleTypeAheadKey(key);
                return;
            }
        }

        actionWasTaken.disarm();
    }

    void Side::copyToClipboard(std::vector<Item> items, bool cut)
    {
        if (items.empty())
            return;
        auto& clipboard = impl_->host->clipboard();
        // Only a side that moves items within itself can cut, the other side would copy them anyway.
        if (cut && !impl_->model->actionsOnSide().move)
        {
            clipboard = {.sequence = clipboard.sequence + 1};
            return showRefusalOf(DropAction::Move);
        }
        clipboard = {
            .source = impl_->id,
            .items = std::move(items),
            .cut = cut,
            .sequence = clipboard.sequence + 1,
        };
    }

    std::string Side::pasteRefusal() const
    {
        auto const& clipboard = impl_->host->clipboard();
        auto const* const source = impl_->host->findSide(clipboard.source);
        if (!source || clipboard.items.empty())
            return {};
        if (dropHandlerOf(source->identity().kind, identity().kind) == DropHandler::SourceSide)
            return impl_->model->transferRefusal();
        return refusalOf(clipboard.cut ? DropAction::Move : DropAction::Copy);
    }

    std::string Side::refusalOf(DropAction action) const
    {
        const auto actions = impl_->model->actionsOnSide();
        if (action == DropAction::Move ? actions.move : actions.copy)
            return {};
        return action == DropAction::Move ? actions.moveRefusal : actions.copyRefusal;
    }

    void Side::showRefusalOf(DropAction action)
    {
        if (!refusalOf(action).empty())
            impl_->model->showActionRefused(action);
    }

    void Side::showPasteRefused()
    {
        if (pasteRefusal().empty())
            return;
        auto const& clipboard = impl_->host->clipboard();
        auto const* const source = impl_->host->findSide(clipboard.source);
        if (dropHandlerOf(source->identity().kind, identity().kind) == DropHandler::SourceSide)
            return impl_->model->showTransferRefused();
        showRefusalOf(clipboard.cut ? DropAction::Move : DropAction::Copy);
    }

    Clipboard* Side::pasteableClipboard()
    {
        auto& clipboard = impl_->host->clipboard();
        auto const* const source = impl_->host->findSide(clipboard.source);
        if (!source || clipboard.items.empty())
            return nullptr;
        if (dropHandlerOf(source->identity().kind, identity().kind) == DropHandler::SourceSide)
            return pasteRefusal().empty() ? &clipboard : nullptr;
        const auto actions = impl_->model->actionsOnSide();
        return (clipboard.cut ? actions.move : actions.copy) ? &clipboard : nullptr;
    }

    void Side::pasteClipboard(std::optional<Item> const& into)
    {
        auto* const clipboardPointer = pasteableClipboard();
        if (clipboardPointer == nullptr)
            return showPasteRefused();
        auto const& clipboard = *clipboardPointer;
        Side& source = *impl_->host->findSide(clipboard.source);

        // A directory that is one of the items cannot take them, the directory this side shows does.
        const auto intoOneOfThem = into && std::ranges::any_of(
                                               clipboard.items,
                                               [&into](Item const& item)
                                               {
                                                   return item.fullPath == into->fullPath;
                                               }
                                           );
        const auto target = into && !intoOneOfThem ? transferTargetOf(*into)
                                                   : std::expected<std::optional<std::string>, Error>{std::nullopt};
        if (!target)
            return impl_->model->onError(target.error());

        if (dropHandlerOf(source.identity().kind, identity().kind) == DropHandler::SourceSide)
            return source.model().onTransfer(model(), clipboard.items, *target);
        const auto action = clipboard.cut ? DropAction::Move : DropAction::Copy;
        impl_->model->onPasteOnSide(
            clipboard.items,
            *target,
            action,
            [host = impl_->host, cut = clipboard.cut, sequence = clipboard.sequence]()
            {
                // Cut items are gone from where they were, they can be pasted only once.
                if (cut && host->clipboard().sequence == sequence)
                    host->clipboard().items.clear();
            }
        );
    }

    Nui::ElementRenderer Side::operator()()
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;

        // clang-format off
        return div {
            class_ = "nui-file-grid-side",
            reference = [this](std::weak_ptr<Nui::Dom::BasicElement> const& ref) {
                impl_->sideElement = ref;
                if (!impl_->resizeObserver.isNull() && !impl_->resizeObserver.isUndefined())
                {
                    // A side rendered again, as by swapping the columns, must not keep watching its removed
                    // element, which reports a width of 0.
                    impl_->resizeObserver.call<void>("disconnect");
                    if (auto elem = ref.lock(); elem)
                        impl_->resizeObserver.call<void>("observe", elem->val());
                }
            },
            style = observe(impl_->column).generate([this]() -> std::string {
                if (!impl_->column.value())
                    return "display: none;";
                if (impl_->column.value() == Column::Left)
                    return "order: 0; border-right: 1px solid var(--nui-file-grid-border-color);";
                return "order: 1;";
            }),
            "inert"_attr = observe(impl_->isBlocked).generate([this]() -> std::optional<std::string> {
                return impl_->isBlocked.value() ? std::optional{"true"s} : std::nullopt;
            }),
            "keydown"_event = [this](Nui::WebApi::KeyboardEvent event) {
                processKeyboardEvent(event);
            },
            "mousedown"_event = [this](Nui::val event) {
                impl_->buttonPressedByMouse = buttonAround(event["target"]);
            },
            // Comes from the menu key when the side itself has the focus, a click hits what is in it.
            "contextmenu"_event = [this](Nui::val event) {
                if (event["target"].strictlyEquals(event["currentTarget"]))
                    onContextMenuKey(event);
            },
            tabIndex = 0,
        }(
            pathBarSuggestions(),
            [this]() -> Nui::ElementRenderer {
                if (impl_->settings.pathBarOnTop)
                    return pathBar();
                return Nui::nil();
            }(),
            headMenu(),
            impl_->contextMenuPopup(),
            // placesPanel(),
            div{
                class_ = "nui-file-grid-side-middle"
            }(
                // Inline places panel (wide mode, or always-open toggle)
                placesPanel(),
                div{
                    class_ = "nui-file-grid-side-content",
                    style = observe(impl_->column).generate([this]() -> std::string {
                        if (impl_->column.value() == Column::Left)
                            return "padding-right: 1px;";
                        return "padding-left: 1px;";
                    }),
                    reference = [this](std::weak_ptr<Nui::Dom::BasicElement> const& ref) {
                        impl_->scrollContainer = ref;
                    }
                }(
                    div{
                        class_ = "nui-file-grid-side-content-inner",
                        "contextmenu"_event = [this](Nui::val event) {
                            onContextMenu(nullptr, event);
                        }
                    }(
                        observe(impl_->flavor, impl_->notice),
                        [this]() -> Nui::ElementRenderer {
                            if (impl_->notice.value())
                                return noticeContent();
                            if (impl_->flavor.value() == Flavor::Icons)
                                return (*iconFlavor_)();
                            if (impl_->flavor.value() == Flavor::Tiles)
                                return (*tilesFlavor_)();
                            if (impl_->flavor.value() == Flavor::Table)
                                return (*tableFlavor_)();
                            return div{}();
                        }
                    ),
                    // Pagination footer lives inside the content column so it only spans the item
                    // area — the places panel sits to the left and is unaffected.
                    div{
                        class_ = "nui-file-grid-side-footer",
                        // Swallow bubbled clicks / mousedown so the FileGrid's outer
                        // onClick → onUneventfulClick → deselectAll doesn't fire, AND so the
                        // browser never shifts focus to a pagination button on mousedown —
                        // keeping focus on the side so PgUp/PgDn continue to flow through the
                        // side's keydown handler.
                        onClick = [](Nui::val event) {
                            event.call<void>("stopPropagation");
                        },
                        onMouseDown = [](Nui::val event) {
                            event.call<void>("preventDefault");
                        },
                    }(
                        observe(impl_->pageCount),
                        [this]() -> Nui::ElementRenderer {
                            if (impl_->pageCount.value() <= 1)
                                return Nui::nil();
                            return ScriptNuiComponents::pagination(ScriptNuiComponents::PaginationOptions{
                                .pageCount = &impl_->pageCount,
                                .currentPage = &impl_->currentPage,
                                .onPageChange = [this](int newPage) {
                                    impl_->currentPage = newPage;
                                    // The items.map render block re-evaluates per-item only when
                                    // the items vector itself signals a change, so trigger a
                                    // re-render so the new page's slice takes effect.
                                    impl_->items.modifyNow();
                                    Nui::globalEventContext.executeActiveEventsImmediately();

                                    // Pull focus back to the side so subsequent PgUp/PgDn land
                                    // on the Side's keydown handler instead of the pagination
                                    // button we just clicked.
                                    if (auto sideEl = impl_->sideElement.lock(); sideEl)
                                        sideEl->val().call<void>("focus");
                                },
                                .liveLabel = std::nullopt,
                            });
                        }
                    )
                ),
                dropHint()
            ),
            [this]() -> Nui::ElementRenderer {
                if (!impl_->settings.pathBarOnTop)
                    return pathBar();
                return Nui::nil();
            }()
        );
        // clang-format on
    }

    Nui::ElementRenderer Side::dropHint()
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;

        // clang-format off
        return div{
            class_ = observe(impl_->dropHint).generate([this]() -> std::string {
                auto const& hint = impl_->dropHint.value();
                return hint && hint->refused ? "nui-file-grid-drop-hint nui-file-grid-drop-hint-refused"
                                             : "nui-file-grid-drop-hint";
            }),
            style = observe(impl_->dropHint).generate([this]() -> std::string {
                return impl_->dropHint.value() ? "" : "display: none;";
            }),
        }(
            observe(impl_->dropHint),
            [this]() -> Nui::ElementRenderer {
                auto const& hint = impl_->dropHint.value();
                if (!hint)
                    return Nui::nil();
                return div{class_ = "nui-file-grid-drop-hint-label"}(hint->label);
            }
        );
        // clang-format on
    }

    Nui::ElementRenderer Side::noticeContent()
    {
        using namespace Nui::Attributes;
        using Nui::Elements::div;

        auto const& notice = *impl_->notice.value();
        // clang-format off
        return div{class_ = "nui-file-grid-notice"}(
            div{class_ = "nui-file-grid-notice-text"}(notice.text),
            ScriptNuiComponents::button({
                .text = notice.actionLabel,
                .attributes = {
                    onClick = [this, onAction = notice.onAction](Nui::WebApi::Event event) {
                        event.stopPropagation();
                        // The action may remove the button and this handler with it.
                        const auto action = onAction;
                        focus();
                        action();
                    },
                },
            })
        );
        // clang-format on
    }

    ISideModel& Side::model()
    {
        return *impl_->model;
    }

    SideIdentity Side::identity() const
    {
        return {.id = impl_->id, .kind = impl_->model->kind()};
    }

    void SideImplementation::forEachScroller(std::function<void(std::size_t, Nui::val)> const& callback)
    {
        const auto contentElement = scrollContainer.lock();
        if (!contentElement)
            return;
        const auto scrollers = contentElement->val().call<Nui::val>(
            "querySelectorAll", std::string{".nui-file-grid-icons, .nui-file-grid-table"}
        );
        const auto count = scrollers["length"].as<int>();
        for (int index = 0; index < count; ++index)
            callback(static_cast<std::size_t>(index), scrollers[index]);
    }

    std::vector<double> SideImplementation::scrollerPositions()
    {
        std::vector<double> positions;
        forEachScroller(
            [&positions](std::size_t, Nui::val scroller)
            {
                positions.push_back(scroller["scrollTop"].as<double>());
            }
        );
        return positions;
    }

    std::vector<double> Side::scrollPositionsToKeep()
    {
        return impl_->restoredScrollPositions.empty() ? impl_->scrollerPositions() : impl_->restoredScrollPositions;
    }

    SideView Side::view()
    {
        const auto selected = impl_->selectionManager.selectedPaths();
        return {
            .selectedPaths = {selected.begin(), selected.end()},
            .page = impl_->currentPage.value(),
            .scrollPositions = scrollPositionsToKeep(),
        };
    }

    void Side::restoreView(SideView const& view)
    {
        impl_->listedDirectory = impl_->model->currentPath().value();
        impl_->currentPage = view.page;
        impl_->restoredScrollPositions = view.scrollPositions;
        updateItems(true, true);
        for (auto const& path : view.selectedPaths)
            impl_->selectionManager.select(path);
    }

    void SideImplementation::scrollTo(std::vector<double> const& positions)
    {
        forEachScroller(
            [&positions](std::size_t index, Nui::val scroller)
            {
                scroller.set("scrollTop", index < positions.size() ? positions[index] : 0.);
            }
        );
    }

    void Side::updateItems(bool sorted, bool reapplySelection)
    {
        const auto& items = impl_->model->items();
        // The item under the pointer may be another one now, the drag shows the hint again if it is still here.
        impl_->endDrag();

        const auto directory = impl_->model->currentPath().value();
        const bool isSameListing = reapplySelection && directory == impl_->listedDirectory;
        if (!isSameListing)
            impl_->restoredScrollPositions.clear();
        const auto scrollPositions = isSameListing ? scrollPositionsToKeep() : std::vector<double>{};
        impl_->listedDirectory = directory;

        auto selectedPaths =
            reapplySelection ? impl_->selectionManager.selectedPaths() : std::set<std::filesystem::path>{};
        impl_->selectionManager.loseTrackToAllSelections();

        const bool showHidden = impl_->showHiddenFiles.value();
        auto visibleItems = items |
            std::views::filter(
                [showHidden](auto const& item)
                {
                    const auto filename = item.displayName();
                    return showHidden || item.isParentLink || filename.empty() || filename[0] != '.';
                }
            );
        const auto wasSliced = impl_->isSliced();
        auto rows = impl_->makeRows(visibleItems, isSameListing);
        // Taken out, a server can list a name twice.
        for (auto const& row : rows)
            row->isSelected(row->isSelectable() && selectedPaths.erase(row->item.fullPath) != 0u);

        // New directory listing invalidates any active filter — clear it so items aren't
        // silently hidden after navigation.
        if (!impl_->filterQuery.value().empty())
            impl_->filterQuery = "";

        // Recompute paging derived state from the new items count. Reset to page 0 on every
        // navigation so users always start from the top of another directory.
        const auto pageSizeValue = std::max(1, impl_->pageSize.value());
        const auto itemCount = rows.size();
        const int newPageCount =
            std::max(1, static_cast<int>((itemCount + static_cast<std::size_t>(pageSizeValue) - 1) /
                                         static_cast<std::size_t>(pageSizeValue)));
        if (impl_->pageCount.value() != newPageCount)
            impl_->pageCount = newPageCount;
        const int newPage = isSameListing ? std::min(impl_->currentPage.value(), newPageCount - 1) : 0;
        if (impl_->currentPage.value() != newPage)
            impl_->currentPage = newPage;

        impl_->showRows(std::move(rows), sorted, isSameListing && !wasSliced && !impl_->isSliced());
        impl_->selectionManager.refreshSelection();

        // reapply search
        if (auto searchTextBox = impl_->searchTextBox.lock(); searchTextBox)
        {
            const auto query = searchTextBox->val()["value"].as<std::string>();
            if (!query.empty())
                search(query);
        }

        clearNavigationLoading();

        // The rendering moves the scroll position. Another directory starts from the top, regardless of where the
        // previous one was scrolled to.
        impl_->scrollTo(scrollPositions);

        Nui::globalEventContext.executeActiveEventsImmediately();
        selectPendingItem();
    }

    void Side::beginNavigationLoading()
    {
        impl_->isLoading = true;

        // Cancel any previously scheduled hint flip — we want a fresh debounce window.
        if (!impl_->loadingHintTimerHandle.isUndefined() && !impl_->loadingHintTimerHandle.isNull())
        {
            Nui::val::global("clearTimeout")(impl_->loadingHintTimerHandle);
            impl_->loadingHintTimerHandle = Nui::val::undefined();
        }

        impl_->loadingHintTimerHandle = Nui::val::global("setTimeout")(
            Nui::bind(
                [this, alive = std::weak_ptr<bool>{impl_->alive}]()
                {
                    if (alive.expired())
                        return;
                    impl_->loadingHintTimerHandle = Nui::val::undefined();
                    if (impl_->isLoading.value())
                    {
                        impl_->showLoadingHint = true;
                        Nui::globalEventContext.executeActiveEventsImmediately();
                    }
                }
            ),
            150
        );
    }

    void Side::clearNavigationLoading()
    {
        if (!impl_->loadingHintTimerHandle.isUndefined() && !impl_->loadingHintTimerHandle.isNull())
        {
            Nui::val::global("clearTimeout")(impl_->loadingHintTimerHandle);
            impl_->loadingHintTimerHandle = Nui::val::undefined();
        }
        impl_->showLoadingHint = false;
        impl_->isLoading = false;
    }

    void Side::flavor(Flavor value)
    {
        impl_->setFlavor(value);
        Nui::globalEventContext.executeActiveEventsImmediately();
    }
    Flavor Side::flavor() const
    {
        return impl_->flavor.value();
    }

    void Side::tileSize(TileSize value)
    {
        impl_->tileSize = value;
    }
    TileSize Side::tileSize() const
    {
        return impl_->tileSize.value();
    }

    bool Side::showHiddenFiles() const
    {
        return impl_->showHiddenFiles.value();
    }

    void Side::showHiddenFiles(bool value)
    {
        if (impl_->showHiddenFiles.value() == value)
            return;
        impl_->showHiddenFiles = value;
        if (impl_->settings.onShowHiddenFilesChanged)
            impl_->settings.onShowHiddenFilesChanged(value);
        updateItems(true, false);
    }

    std::pair<SortCriterion, bool> Side::sort() const
    {
        return impl_->sorting.value();
    }

    void Side::sort(std::pair<SortCriterion, bool> value)
    {
        impl_->sorting = value;
        impl_->sortItems();
    }

    std::optional<bool> Side::placesOpen() const
    {
        return impl_->isPlacesOpen.value();
    }

    void Side::placesOpen(std::optional<bool> value)
    {
        impl_->isPlacesOpen = value;
    }

    void Side::onItemClicked(ItemWithInternals const& item, Nui::WebApi::MouseEvent event)
    {
        event.stopPropagation();
        closeMenus();

        impl_->selectionManager.onItemClicked(item, event);
    }

    void Side::closePathSuggestions(bool otherSideToo) const
    {
        impl_->pathBoxSuggestions.clear();
        if (!otherSideToo)
            return;
        if (auto const* const otherSide = impl_->host->shownNextTo(*this))
            otherSide->closePathSuggestions(false);
    }

    void Side::onUneventfulClick()
    {
        closePathSuggestions(true);
        const auto localCloseResult = closeMenus();
        auto* const otherSide = impl_->host->shownNextTo(*this);
        const auto otherCloseResult = otherSide ? otherSide->closeMenus() : false;
        if (!localCloseResult && !otherCloseResult)
        {
            impl_->selectionManager.deselectAll();
            if (otherSide)
                otherSide->impl_->selectionManager.deselectAll();
        }
    }

    std::vector<Item> Side::selectedItems() const
    {
        std::vector<Item> result{};
        for (auto const& item : impl_->items.value())
        {
            if (item->isSelected() && item->isSelectable())
                result.push_back(item->item);
        }
        return result;
    }

    bool Side::closeMenus()
    {
        const bool wasAnyOpen = impl_->contextMenuPopup.isOpen() || impl_->newItemMenu.isOpen() ||
            impl_->sortMenu.isOpen() || impl_->viewMenu.isOpen();
        impl_->newItemMenu.close();
        impl_->sortMenu.close();
        impl_->viewMenu.close();
        impl_->contextMenuPopup.close();
        return wasAnyOpen;
    }

    void Side::onContextMenu(ItemWithInternals* item, Nui::val event)
    {
        event.call<void>("stopPropagation");
        event.call<void>("preventDefault");

        const auto mouseEvent = Nui::WebApi::MouseEvent{event};
        openContextMenu(item, mouseEvent.clientX(), mouseEvent.clientY());
    }

    void Side::onContextMenuKey(Nui::val event)
    {
        event.call<void>("stopPropagation");
        event.call<void>("preventDefault");

        ItemWithInternals* first = nullptr;
        std::size_t selectedCount = 0;
        for (auto const& item : impl_->items.value())
        {
            if (!item->isSelected())
                continue;
            ++selectedCount;
            if (!first && !item->element.expired())
                first = item.get();
        }

        const auto element = first ? first->element.lock() : impl_->scrollContainer.lock();
        if (!element)
            return;
        const auto rectangle = element->val().call<Nui::val>("getBoundingClientRect");
        // The middle of the item, or just inside the empty space.
        const auto part = first ? 0.5 : 0.05;
        openContextMenu(
            selectedCount == 1u ? first : nullptr,
            rectangle["left"].as<double>() + rectangle["width"].as<double>() * part,
            rectangle["top"].as<double>() + rectangle["height"].as<double>() * part
        );
    }

    void Side::openContextMenu(ItemWithInternals* item, double x, double y)
    {
        std::vector<Item> clickItems;

        if (item != nullptr)
        {
            Nui::WebApi::Console::log("Context menu item: ", std::string{item->item.displayName()});
            auto selected = selectedItems();

            if (std::find_if(
                    selected.begin(),
                    selected.end(),
                    [&item](auto const& sel)
                    {
                        return sel.fullPath == item->item.fullPath;
                    }
                ) == selected.end())
            {
                impl_->selectionManager.deselectAll();
                impl_->selectionManager.select(*item);
                clickItems = {item->item};
            }
            else
                clickItems = selected;
        }
        else
        {
            Nui::WebApi::Console::log("Context menu item: none");
            clickItems = selectedItems();
        }

        // filter ".." from context menu items
        clickItems.erase(
            std::remove_if(
                clickItems.begin(),
                clickItems.end(),
                [](auto const& itm)
                {
                    return itm.isParentLink;
                }
            ),
            clickItems.end()
        );

        closeMenus();
        std::optional<OtherSide> otherSide{};
        if (auto* const partner = impl_->host->partnerOf(*this))
        {
            partner->closeMenus();
            const bool isShown = impl_->host->shownNextTo(*this) != nullptr;
            otherSide = OtherSide{
                .kind = partner->identity().kind,
                .model = &partner->model(),
                .isShown = isShown,
                .selectedItems = isShown ? partner->selectedItems() : std::vector<Item>{},
                .transferMenuItems = otherSideMenuItems(clickItems, *partner),
            };
        }
        auto menuItems = impl_->model->contextMenuItems(clickItems, otherSide);

        if (const auto actions = impl_->model->actionsOnSide(); actions.any() || !actions.moveRefusal.empty())
        {
            namespace Snc = ScriptNuiComponents;

            // Paste on a directory or ".." puts the items into it, anywhere else into the directory this side shows.
            const auto pasteInto =
                item != nullptr && item->item.isDirectoryLike() ? std::optional{item->item} : std::nullopt;
            auto const& texts = impl_->texts.value().contextMenu;
            menuItems.insert(
                menuItems.begin(),
                {
                    Snc::PopupMenu::item(
                        texts.cut,
                        Ui5Icons::scissors(),
                        [this, clickItems]()
                        {
                            copyToClipboard(clickItems, true);
                        },
                        clickItems.empty() || !actions.move,
                        /*shortcut=*/{},
                        actions.moveRefusal
                    ),
                    Snc::PopupMenu::item(
                        texts.copy,
                        Ui5Icons::copy(),
                        [this, clickItems]()
                        {
                            copyToClipboard(clickItems, false);
                        },
                        clickItems.empty()
                    ),
                    Snc::PopupMenu::item(
                        texts.paste,
                        Ui5Icons::paste(),
                        [this, pasteInto]()
                        {
                            pasteClipboard(pasteInto);
                        },
                        pasteableClipboard() == nullptr,
                        /*shortcut=*/{},
                        pasteRefusal()
                    ),
                    Snc::PopupMenu::separator(),
                }
            );
        }

        impl_->contextMenuPopup.setItems(std::move(menuItems));
        impl_->contextMenuPopup.openAt(x, y);
    }

    std::vector<ContextMenuItem> Side::otherSideMenuItems(std::vector<Item> const& items, Side& other)
    {
        namespace Snc = ScriptNuiComponents;

        const auto actions = other.model().actionsOnSide();
        const bool saysAnything = actions.any() || !actions.moveRefusal.empty();
        if (dropHandlerOf(identity().kind, other.identity().kind) != DropHandler::TargetSide || !saysAnything)
            return {};

        const auto transfer = [&items, &other](DropAction action)
        {
            return [items, &other, action]()
            {
                other.model().onSendToSide(items, action);
            };
        };
        auto const& texts = impl_->texts.value().contextMenu;
        // A move to the directory the items are in would do nothing.
        const bool isSameDirectory = other.path() == path();
        return {
            Snc::PopupMenu::item(
                texts.copyToOtherSide,
                Ui5Icons::copy(),
                transfer(DropAction::Copy),
                items.empty() || !actions.copy,
                /*shortcut=*/{},
                actions.copyRefusal
            ),
            Snc::PopupMenu::item(
                texts.moveToOtherSide,
                Ui5Icons::move(),
                transfer(DropAction::Move),
                items.empty() || !actions.move || isSameDirectory,
                /*shortcut=*/{},
                actions.move && isSameDirectory ? texts.sameDirectoryOnBothSides : actions.moveRefusal
            ),
            Snc::PopupMenu::separator(),
        };
    }

    void Side::path(std::filesystem::path const& path)
    {
        model().navigateTo(path);
        // Do NOT call onPathChange here. That is intentional.
    }

    void Side::navigateAndSelect(std::filesystem::path const& directory, std::filesystem::path const& name)
    {
        model().navigateTo(directory);
        impl_->pendingSelection.request(model().currentPath().value(), name);
    }

    void Side::selectPendingItem()
    {
        const auto itemPath = impl_->pendingSelection.take(model().currentPath().value());
        if (!itemPath || !impl_->selectionManager.jumpTo(*itemPath))
            return;
        closeMenus();
        focus();
        Nui::globalEventContext.executeActiveEventsImmediately();
    }

    void Side::focus()
    {
        impl_->focusSide();
    }

    std::filesystem::path Side::path()
    {
        return model().currentPath().value();
    }

    void Side::texts(Texts value)
    {
        impl_->texts = std::move(value);
        impl_->setMenuItems();
    }

    Texts const& Side::texts() const
    {
        return impl_->texts.value();
    }

    void Side::originHost(std::string value)
    {
        impl_->originHost = std::move(value);
    }

    void Side::originWarning(std::optional<OriginWarning> value)
    {
        impl_->originWarning = std::move(value);
    }

    void Side::notice(std::optional<SideNotice> value)
    {
        impl_->notice = std::move(value);
    }

    void Side::showInColumn(std::optional<Column> column, std::optional<SideKind> kindNextTo)
    {
        impl_->column = column;
        impl_->kindNextTo = std::move(kindNextTo);
    }

    void Side::blocked(bool value)
    {
        impl_->isBlocked = value;
    }

    std::vector<std::filesystem::path> Side::selectedPaths() const
    {
        std::vector<Item> selectedItems = this->selectedItems();
        std::vector<std::filesystem::path> result(selectedItems.size());
        std::transform(
            selectedItems.begin(),
            selectedItems.end(),
            result.begin(),
            [](auto const& item)
            {
                return item.fullPath;
            }
        );
        return result;
    }

    void Side::markPendingDelete(std::vector<std::filesystem::path> const& fullPaths)
    {
        const std::set<std::filesystem::path> targets{fullPaths.begin(), fullPaths.end()};
        for (auto const& item : impl_->items.value())
        {
            if (targets.contains(item->item.fullPath))
                item->isPendingDelete(true);
        }
    }

    SideKindSettings const* Side::kindSettings() const
    {
        auto const& kinds = impl_->host->kinds().value();
        const auto own = std::ranges::find(kinds, impl_->model->kind(), &SideKindSettings::kind);
        return own == kinds.end() ? nullptr : &*own;
    }

    Nui::ElementRenderer Side::originIconAndKind()
    {
        using namespace Nui::Attributes;
        using Nui::Elements::span;
        using Nui::Elements::fragment;

        // clang-format off
        return fragment(
            kindSettings()->icon(),
            span{class_ = "nui-file-grid-origin-kind"}(
                observe(impl_->host->kinds()).generate([this]() {
                    return kindSettings()->label;
                })
            )
        );
        // clang-format on
    }

    std::string Side::originClass(std::string const& baseClass) const
    {
        return fmt::format("{0} nui-file-grid-origin nui-file-grid-origin-{1}", baseClass, impl_->model->kind().name);
    }

    Nui::ElementRenderer Side::originChip()
    {
        using namespace Nui::Attributes;
        using namespace Nui::Attributes::Literals;
        using Nui::Elements::button;
        using Nui::Elements::fragment;
        using Nui::Elements::span;

        if (!kindSettings())
            return Nui::nil();

        const auto hostTitle = [this]()
        {
            return Nui::Attributes::title = observe(impl_->originHost).generate([this]() {
                return impl_->originHost.value();
            });
        };

        // clang-format off
        if (!impl_->originChipMenu)
        {
            return span{
                class_ = originClass("nui-file-grid-origin-chip"),
                hostTitle(),
            }(
                originIconAndKind(),
                originChipWarning()
            );
        }

        // The menu goes first, so the chip stays right before the path input.
        return fragment(
            (*impl_->originChipMenu)(),
            button{
                type = "button",
                class_ = originClass("nui-file-grid-origin-chip nui-file-grid-origin-select"),
                hostTitle(),
                "aria-haspopup"_attr = "menu",
                impl_->originChipMenu->target(),
                impl_->originChipMenu->anchor(),
                onClick = [](Nui::WebApi::Event event) {
                    event.stopPropagation();
                },
                "keydown"_event = [](Nui::WebApi::Event event) {
                    event.stopPropagation();
                },
            }(
                originIconAndKind(),
                originChevron(),
                originChipWarning()
            )
        );
        // clang-format on
    }

    Nui::ElementRenderer Side::originChipWarning()
    {
        using namespace Nui::Attributes;
        using Nui::Elements::span;

        // clang-format off
        return span{class_ = "nui-file-grid-origin-warning-host"}(
            observe(impl_->originWarning),
            [this]() -> Nui::ElementRenderer {
                auto const& warning = impl_->originWarning.value();
                if (!warning)
                    return Nui::nil();
                return span{
                    class_ = "nui-file-grid-origin-warning",
                    role = "img",
                    "aria-label"_attr = warning->label,
                    Nui::Attributes::title = fmt::format("{}\n{}", warning->label, warning->description),
                }(
                    Ui5Icons::warning()
                );
            }
        );
        // clang-format on
    }

    Nui::ElementRenderer Side::originCardWarning()
    {
        using namespace Nui::Attributes;
        using Nui::Elements::span;

        // clang-format off
        return span{class_ = "nui-file-grid-origin-warning-host"}(
            observe(impl_->originWarning),
            [this]() -> Nui::ElementRenderer {
                auto const& warning = impl_->originWarning.value();
                if (!warning)
                    return Nui::nil();
                return span{
                    class_ = "nui-file-grid-origin-card-warning",
                    Nui::Attributes::title = warning->description,
                }(
                    Ui5Icons::warning(),
                    span{}(warning->label)
                );
            }
        );
        // clang-format on
    }

    Nui::ElementRenderer Side::originCard()
    {
        using namespace Nui::Attributes;
        using namespace Nui::Attributes::Literals;
        using Nui::Elements::button;
        using Nui::Elements::div;
        using Nui::Elements::fragment;

        if (!kindSettings())
            return Nui::nil();

        // clang-format off
        if (!impl_->originCardMenu)
        {
            return div{
                class_ = originClass("nui-file-grid-origin-card"),
            }(
                originCardContent(false)
            );
        }

        return fragment(
            button{
                type = "button",
                class_ = originClass("nui-file-grid-origin-card nui-file-grid-origin-select"),
                "aria-haspopup"_attr = "menu",
                impl_->originCardMenu->target(),
                impl_->originCardMenu->anchor(),
                onClick = [](Nui::WebApi::Event event) {
                    event.stopPropagation();
                },
                "keydown"_event = [](Nui::WebApi::Event event) {
                    event.stopPropagation();
                },
            }(
                originCardContent(true)
            ),
            (*impl_->originCardMenu)()
        );
        // clang-format on
    }

    Nui::ElementRenderer Side::originCardContent(bool withChevron)
    {
        using namespace Nui::Attributes;
        using Nui::Elements::fragment;
        using Nui::Elements::span;

        // clang-format off
        return fragment(
            span{class_ = "nui-file-grid-origin-card-kind"}(
                originIconAndKind(),
                withChevron ? originChevron() : Nui::nil()
            ),
            span{
                class_ = "nui-file-grid-origin-host",
                Nui::Attributes::title = observe(impl_->originHost).generate([this]() {
                    return impl_->originHost.value();
                }),
            }(
                observe(impl_->originHost),
                [this]() -> Nui::ElementRenderer {
                    // User and host on their own lines keep both cards equally tall.
                    const auto noBreakSpace = std::string{" "};
                    auto const& userAndHost = impl_->originHost.value();
                    const auto at = userAndHost.find('@');
                    const auto user = at == std::string::npos ? noBreakSpace : userAndHost.substr(0, at + 1);
                    const auto host = at == std::string::npos ? userAndHost : userAndHost.substr(at + 1);
                    return fragment(
                        span{}(user),
                        span{}(host.empty() ? noBreakSpace : host)
                    );
                }
            ),
            originCardWarning()
        );
        // clang-format on
    }

    Nui::ElementRenderer Side::originMenu(std::optional<ScriptNuiComponents::Popover>* menu)
    {
        using namespace Nui::Attributes;
        using namespace Nui::Attributes::Literals;
        using Nui::Elements::div;

        const auto heading = [this]()
        {
            return observe(impl_->texts).generate([this]() {
                return impl_->texts.value().origin.showOnThisSide;
            });
        };

        // clang-format off
        return div{
            class_ = "nui-file-grid-origin-menu",
            role = "menu",
            "aria-label"_attr = heading(),
            onClick = [](Nui::WebApi::Event event) {
                event.stopPropagation();
            },
            "keydown"_event = [](Nui::WebApi::Event event) {
                event.stopPropagation();
            },
        }(
            Nui::range(impl_->host->kinds())
                .before(
                    div{
                        class_ = "nui-file-grid-origin-menu-heading",
                        "aria-hidden"_attr = "true",
                    }(
                        heading()
                    )
                )
                .after(swapMenuItem(menu)),
            [this, menu](long long, SideKindSettings const& kind) -> Nui::ElementRenderer {
                return originMenuItem(kind, menu);
            }
        );
        // clang-format on
    }

    Nui::ElementRenderer
    Side::originMenuItem(SideKindSettings const& shown, std::optional<ScriptNuiComponents::Popover>* menu)
    {
        using namespace Nui::Attributes;
        using namespace Nui::Attributes::Literals;
        using Nui::Elements::button;
        using Nui::Elements::span;

        const bool isCurrent = shown.kind == impl_->model->kind();
        const auto reason = [impl = impl_.get(), isCurrent, shown]()
        {
            if (isCurrent)
                return std::string{};
            if (!shown.unavailableReason.empty())
                return shown.unavailableReason;
            return impl->kindNextTo.value() == shown.kind ? shown.onlyOnceReason : std::string{};
        };
        auto* const first = impl_->host->firstOf(shown.kind);
        const auto hostLine = [&]() -> Nui::ElementRenderer
        {
            if (!first)
                return Nui::nil();
            return span{class_ = "nui-file-grid-origin-host"}(observe(first->impl_->originHost)
                    .generate(
                        [firstImpl = first->impl_.get()]()
                        {
                            return firstImpl->originHost.value();
                        }
                    ));
        };

        // clang-format off
        return button{
            type = "button",
            class_ = isCurrent ? "nui-file-grid-origin-menu-item nui-file-grid-origin-menu-item-current"
                               : "nui-file-grid-origin-menu-item",
            role = "menuitemradio",
            "aria-checked"_attr = isCurrent ? "true" : "false",
            disabled = observe(impl_->kindNextTo).generate([reason]() {
                return !reason().empty();
            }),
            onClick = [this, menu, isCurrent, kind = shown.kind](Nui::WebApi::Event event) {
                event.stopPropagation();
                (*menu)->close();
                if (!isCurrent)
                    impl_->host->showInColumnOf(*this, kind);
            },
        }(
            shown.icon(),
            span{class_ = "nui-file-grid-origin-menu-item-text"}(
                span{class_ = "nui-file-grid-origin-menu-item-label"}(shown.label),
                hostLine(),
                span{class_ = "nui-file-grid-origin-menu-item-reason"}(
                    observe(impl_->kindNextTo).generate(reason)
                )
            ),
            isCurrent ? Ui5Icons::accept() : span{class_ = "nui-file-grid-origin-menu-item-check-space"}()
        );
        // clang-format on
    }

    Nui::ElementRenderer Side::swapMenuItem(std::optional<ScriptNuiComponents::Popover>* menu)
    {
        using namespace Nui::Attributes;
        using Nui::Elements::button;
        using Nui::Elements::div;
        using Nui::Elements::span;

        // clang-format off
        return div{
            class_ = "nui-file-grid-origin-menu-swap",
            style = observe(impl_->kindNextTo).generate([impl = impl_.get()]() -> std::string {
                auto const& kindNextTo = impl->kindNextTo.value();
                return kindNextTo && *kindNextTo != impl->model->kind() ? "" : "display: none;";
            }),
        }(
            button{
                type = "button",
                class_ = "nui-file-grid-origin-menu-item",
                role = "menuitem",
                onClick = [this, menu](Nui::WebApi::Event event) {
                    event.stopPropagation();
                    (*menu)->close();
                    impl_->host->swapColumns();
                    focus();
                },
            }(
                Ui5Icons::resize_horizontal(),
                span{class_ = "nui-file-grid-origin-menu-item-label"}(
                    observe(impl_->texts).generate([impl = impl_.get()]() {
                        return impl->texts.value().origin.swapSides;
                    })
                )
            )
        );
        // clang-format on
    }

    Nui::ElementRenderer Side::headMenu()
    {
        using Nui::Attributes::class_;

        // clang-format off
        return Nui::Elements::div{
            class_ = "nui-file-grid-head"
        }(
            headTools(),
            otherColumnButton()
        );
        // clang-format on
    }

    Nui::ElementRenderer Side::headTools()
    {
        using namespace Nui;
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;
        namespace Snc = ScriptNuiComponents;

        const auto sideId = impl_->id.value();
        const auto toolbarText = [this](std::string Texts::Toolbar::* member)
        {
            return observe(impl_->texts).generate(
                [this, member]()
                {
                    return impl_->texts.value().toolbar.*member;
                }
            );
        };

        // clang-format off
        return div{
            class_ = "nui-file-grid-head-tools"
        }(
            // Burger button: always visible when a places panel exists
            [this]() -> Nui::ElementRenderer {
                if (!places_)
                    return Nui::nil();
                return Snc::button({
                    .icon = Ui5Icons::menu(),
                    .attributes = {
                        onClick = [this]() {
                            Nui::WebApi::Console::log("Toggling places panel.");
                            if (!impl_->isPlacesOpen.value().has_value())
                                impl_->isPlacesOpen = !impl_->isPlacesWide.value(); // if we don't have a state for open vs. closed, just open it as a popup. Otherwise, toggle the state.
                            else
                                impl_->isPlacesOpen = !*impl_->isPlacesOpen.value();
                        }
                    }
                });
            }(),
            impl_->newItemMenu(toolbarText(&Texts::Toolbar::newMenu), "nfe-new-" + sideId, {"aria-haspopup"_attr = "menu"}),
            impl_->sortMenu(toolbarText(&Texts::Toolbar::sortMenu), "nfe-sort-" + sideId, {"aria-haspopup"_attr = "menu"}),
            impl_->viewMenu(toolbarText(&Texts::Toolbar::viewMenu), "nfe-view-" + sideId, {"aria-haspopup"_attr = "menu"}),
            div{}(
                observe(impl_->showHiddenFiles),
                [this]() -> Nui::ElementRenderer {
                    return Snc::button({
                        .icon = impl_->showHiddenFiles.value() ? Ui5Icons::show() : Ui5Icons::hide(),
                        .attributes = {
                            onClick = [this]() {
                                impl_->showHiddenFiles = !impl_->showHiddenFiles.value();
                                if (impl_->settings.onShowHiddenFilesChanged)
                                    impl_->settings.onShowHiddenFilesChanged(impl_->showHiddenFiles.value());
                                updateItems(true, false);
                            }
                        }
                    });
                }
            ),
            filter()
        );
        // clang-format on
    }

    Nui::ElementRenderer Side::otherColumnButton()
    {
        using namespace Nui::Attributes;
        using namespace Nui::Attributes::Literals;
        using Nui::Elements::div;

        if (!impl_->host->offersColumnChoice())
            return Nui::nil();

        // clang-format off
        return div{
            class_ = "nui-file-grid-head-end"
        }(
            observe(impl_->kindNextTo, impl_->texts),
            [this]() -> Nui::ElementRenderer {
                const bool isOnly = !impl_->kindNextTo.value();
                auto const& texts = impl_->texts.value().toolbar;
                auto const& label = isOnly ? texts.twoSides : texts.onlyThisSide;
                return ScriptNuiComponents::button({
                    .text = isOnly ? label : std::string{},
                    .icon = isOnly ? Ui5Icons::screen_split_two() : Ui5Icons::screen_split_one(),
                    .attributes = {
                        Nui::Attributes::title = label,
                        "aria-label"_attr = label,
                        onClick = [this](Nui::WebApi::Event event) {
                            // A click that reaches the file grid would clear the selection.
                            event.stopPropagation();
                            impl_->host->toggleOtherColumn(*this);
                            // The button is rendered again and loses the focus.
                            focus();
                        },
                    },
                });
            }
        );
        // clang-format on
    }

    Nui::ElementRenderer Side::placesPanel()
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;

        if (!places_)
            return Nui::nil();

        // clang-format off
        return div{
            class_ = "nui-file-grid-places",
            style = observe(impl_->isPlacesOpen, impl_->isPlacesWide).generate([](std::optional<bool> isOpen, bool isWide) {
                const auto decidingBool = isOpen.has_value() ? isOpen.value() : isWide;
                Nui::WebApi::Console::log("Generating places panel style with isOpen={} and isWide={}, decides={}", isOpen, isWide, decidingBool);
                return fmt::format("display: {};", decidingBool ? "block" : "none");
            }),
            onClick = [](Nui::val event) {
                event.call<void>("stopPropagation");
            }
        }(
            originCard(),
            (*places_)()
        );
        // clang-format on
    }

    Places* Side::places()
    {
        return places_.get();
    }

    void Side::onPathBoxSuggestionHit(std::filesystem::path const& path)
    {
        impl_->model->navigateTo(path);
        if (auto box = impl_->pathBoxElement.lock(); box)
        {
            box->val().call<void>("focus");
        }
        impl_->pathBoxSuggestions.clear();
    }

    Nui::ElementRenderer Side::pathBarSuggestions()
    {
        using namespace Nui;
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;
        using Nui::Elements::span;

        // clang-format off
        return div{
            class_ = [this](){
                if (impl_->settings.pathBarOnTop)
                    return "nui-file-explorer-suggestions-overlay top";
                return "nui-file-explorer-suggestions-overlay bottom";
            }(),
            style = observe(impl_->pathBoxSuggestions).generate([this](){
                return fmt::format("display: {};", impl_->pathBoxSuggestions.value().empty() ? "none" : "flex");
            })
        }(
            impl_->pathBoxSuggestions.map([this](long long index, auto const& hit) {
                const auto submit = [this, hit]() {
                    onPathBoxSuggestionHit(hit);
                };

                return div{
                    class_ = "nui-file-explorer-suggestions-item",
                    tabIndex = -1,
                    reference =
                        [this, index](auto&& weakElement) {
                            impl_->searchResultElements[index] = std::move(weakElement);
                        },
                    onClick = submit,
                    onKeyDown = [this, index, submit](Nui::WebApi::KeyboardEvent event) {
                        event.stopPropagation();

                        const auto code = event.key();

                        if (code == "Enter")
                            return submit();

                        if (code == "Escape")
                        {
                            impl_->pathBoxSuggestions.clear();
                            return;
                        }

                        if (code == "ArrowDown" ||
                            code == "ArrowUp")
                        {
                            auto nextElement = impl_->searchResultElements.find(
                                index + (code == "ArrowDown" ? 1 : -1));
                            if (nextElement == impl_->searchResultElements.end())
                                return;

                            auto element = nextElement->second.lock();
                            if (!element)
                                return;

                            element->val().call<void>("focus");
                            auto options = Nui::val::object();
                            options.set("block", "nearest"s);
                            element->val().call<void>("scrollIntoView", options);
                            event.preventDefault();
                        }
                    },
                }(
                    div{}(hit.string())
                );
            })
        );
        // clang-format on
    }

    Nui::ElementRenderer Side::pathBar()
    {
        using namespace Nui;
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;

        // clang-format off
        return div {
            class_ = "nui-file-grid-path-bar",
            style = [this](){
                if (impl_->settings.pathBarOnTop)
                    return "border-bottom: 1px solid var(--nui-file-grid-border-color)";
                return "border-top: 1px solid var(--nui-file-grid-border-color)";
            }()
        }(
            ScriptNuiComponents::button({
                .icon = Ui5Icons::refresh(),
                .attributes = {
                    onClick = [this](){
                        impl_->model->onRefresh();
                    }
                }
            }),
            originChip(),
            ScriptNuiComponents::textInput({
                .value = "",
                .attributes = {
                    reference = [this](std::weak_ptr<Nui::Dom::BasicElement> const& ref){
                        impl_->pathBoxElement = ref;
                    },
                    type = "text",
                    "value"_prop = observe(model().currentPath()).generate([this](){
                        return model().currentPath().value().generic_string();
                    }),
                    "blur"_event = [this](Nui::val){
                        impl_->isEnterDownInPathBox = false;
                    },
                    "keydown"_event = [this](Nui::WebApi::KeyboardEvent event){
                        event.stopPropagation();
                        if (event.key() == "Enter")
                            impl_->isEnterDownInPathBox = true;
                        if (event.key() == "Tab")
                        {
                            // Without a suggestion to take, Tab leaves the path bar.
                            if (event.shiftKey() || impl_->pathBoxSuggestions.value().empty())
                            {
                                impl_->pathBoxSuggestions.clear();
                                return;
                            }
                            event.preventDefault();

                            if (impl_->pathBoxSuggestions.value().size() == 1)
                            {
                                impl_->model->onPathChange(impl_->pathBoxSuggestions.value().front());
                                return;
                            }

                            auto firstElementIt = impl_->searchResultElements.find(0);
                            if (firstElementIt == impl_->searchResultElements.end())
                                return;
                            auto element = firstElementIt->second.lock();
                            if (!element)
                                return;
                            element->val().call<void>("focus");
                            return;
                        }
                    },
                    "keyup"_event = [this](Nui::WebApi::KeyboardEvent event){
                        event.stopPropagation();
                        if (event.key() == "Enter")
                        {
                            // The release of a key that was pressed elsewhere, as in a dialog that closed on it.
                            if (!std::exchange(impl_->isEnterDownInPathBox, false))
                                return;
                            Nui::WebApi::Console::log("Path box Enter hit");
                            impl_->model->onPathChange(std::filesystem::path{event.target()["value"].as<std::string>()});
                            event.preventDefault();
                            return;
                        }

                        if (event.key() == "Tab")
                        {
                            event.preventDefault();
                            return;
                        }

                        if (event.key() == "Escape")
                        {
                            impl_->pathBoxSuggestions.clear();
                            event.preventDefault();
                            return;
                        }

                        if (event.key() == "ArrowDown" ||
                            event.key() == "ArrowUp")
                        {
                            if (impl_->pathBoxSuggestions.value().empty())
                                return;

                            auto isDownNotUp = event.key() == "ArrowDown";
                            auto firstElementIt = impl_->searchResultElements.find(
                                isDownNotUp ? 0 : static_cast<long long>(impl_->pathBoxSuggestions.value().size() - 1));
                            if (firstElementIt == impl_->searchResultElements.end())
                                return;

                            auto element = firstElementIt->second.lock();
                            if (!element)
                                return;

                            element->val().call<void>("focus");
                            event.preventDefault();
                            return;
                        }

                        const auto inputValue = event.target()["value"].as<std::string>();
                        impl_->model->generatePathBoxSuggestions(
                            std::filesystem::path{inputValue},
                            0,
                            [this](std::vector<std::filesystem::path> const& suggestions){
                                const auto pathBox = impl_->pathBoxElement.lock();
                                if (!pathBox ||
                                    !Nui::val::global("document")["activeElement"].strictlyEquals(pathBox->val()))
                                    return;
                                impl_->pathBoxSuggestions = suggestions;
                                Nui::globalEventContext.executeActiveEventsImmediately();
                            }
                        );
                    }
                },
                .dontUpdateValue = true
            })
        );
        // clang-format on
    }

    Nui::ElementRenderer Side::filter()
    {
        using namespace Nui;
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;

        // clang-format off
        return div{
            class_ = "nui-file-grid-filter"
        }(
            Ui5Icons::search(),
            ScriptNuiComponents::textInput({
                .value = impl_->filterQuery.value(),
                .attributes = {
                    placeHolder = observe(impl_->texts).generate([this]() {
                        return impl_->texts.value().toolbar.searchPlaceholder;
                    }),
                    reference = [this](std::weak_ptr<Nui::Dom::BasicElement> const& ref){
                        impl_->searchTextBox = ref;
                    },
                    "keyup"_event = [this](Nui::val event){
                        event.call<void>("stopPropagation");
                        search(event["target"]["value"].as<std::string>());
                    },
                    "keydown"_event = [this](Nui::val event){
                        event.call<void>("stopPropagation");
                        // In paginated mode typing doesn't do anything visually (search()
                        // skips the per-item scan). Enter commits the query as a filter so the
                        // grid re-renders to only matching items.
                        if (event["key"].as<std::string>() == "Enter")
                            applyFilter(event["target"]["value"].as<std::string>());
                    },
                    "blur"_event = [this](Nui::val event){
                        // Same commit path as Enter — when focus leaves the box, treat the
                        // current contents as the filter.
                        applyFilter(event["target"]["value"].as<std::string>());
                    },
                },
                .dontUpdateValue = true,
            })
        );
        // clang-format on
    }

    namespace
    {
        constexpr double searchHitScore = 90.;
        constexpr double searchMinimumScore = 60.;

        /**
         * @brief Whether an item matches the query, as a case-insensitive substring or fuzzily. Used by both search
         * (highlight) and applyFilter (hide non-matches) so the two modes agree on what counts as a match.
         */
        bool matchesQuery(
            std::string_view itemText,
            std::u32string const& normalizedQuery,
            std::vector<std::u32string> const& queryTokens
        )
        {
            const auto item = Utility::FuzzySearch::NormalizedText::fromUtf8(itemText);
            return item.text.find(normalizedQuery) != std::u32string::npos ||
                Utility::FuzzySearch::bestPartialRatio(item.tokens, queryTokens, searchHitScore) >= searchMinimumScore;
        }
    }

    void Side::search(std::string query)
    {
        // Paginated directories: skip the per-item highlight scan on every keystroke. The
        // commit path (Enter / blur) calls applyFilter() instead, which re-renders the visible
        // slice to only matching items.
        if (impl_->pageCount.value() > 1 || !impl_->filterQuery.value().empty())
        {
            if (query.empty() && !impl_->filterQuery.value().empty())
                applyFilter("");
            return;
        }

        if (query.empty())
        {
            for (auto const& item : impl_->items.value())
                item->searchHighlight(ItemWithInternals::SearchHighlight::Off);
            return;
        }

        const auto normalizedQuery = Utility::FuzzySearch::normalize(query);
        const auto queryTokens = Utility::FuzzySearch::tokenize(normalizedQuery);

        for (auto const& item : impl_->items.value())
        {
            item->searchHighlight(
                matchesQuery(item->item.displayName(), normalizedQuery, queryTokens)
                    ? ItemWithInternals::SearchHighlight::Highlight
                    : ItemWithInternals::SearchHighlight::Muted
            );
        }
    }

    void Side::handleTypeAheadKey(std::string const& key)
    {
        impl_->typeAheadBuffer += key;

        // (Re)start the idle timer. Any prior pending timeout is cancelled so consecutive
        // keystrokes within the idle window keep the buffer alive.
        if (!impl_->typeAheadTimerHandle.isUndefined() && !impl_->typeAheadTimerHandle.isNull())
            Nui::val::global("clearTimeout")(impl_->typeAheadTimerHandle);

        impl_->typeAheadTimerHandle = Nui::val::global("setTimeout")(
            Nui::bind(
                [this]() {
                    impl_->typeAheadTimerHandle = Nui::val::undefined();
                    clearTypeAhead();
                }
            ),
            typeAheadIdleTimeoutMs
        );

        auto needle = impl_->typeAheadBuffer;
        Utility::Algorithm::toLowerCaseInplace(needle);

        auto const& items = impl_->items.value();

        // When a filter is active, non-matching items don't render, so only consider items
        // that are in the filter's match set; otherwise every item is a candidate.
        const bool filterActive = !impl_->filterQuery.value().empty();

        for (std::size_t i = 0; i < items.size(); ++i)
        {
            if (!items[i]->isSelectable())
                continue;
            if (filterActive && impl_->filterMatchPosition.find(static_cast<long long>(i)) ==
                                    impl_->filterMatchPosition.end())
                continue;

            auto name = items[i]->displayFilename;
            Utility::Algorithm::toLowerCaseInplace(name);
            if (name.size() >= needle.size() && name.compare(0, needle.size(), needle) == 0)
            {
                impl_->selectionManager.jumpTo(i);
                Nui::globalEventContext.executeActiveEventsImmediately();
                return;
            }
        }
    }

    void Side::clearTypeAhead()
    {
        impl_->typeAheadBuffer.clear();
    }

    void SideImplementation::findFilterMatches(std::string const& query)
    {
        filterMatchIndices.clear();
        filterMatchPosition.clear();
        if (query.empty())
            return;

        const auto normalizedQuery = Utility::FuzzySearch::normalize(query);
        const auto queryTokens = Utility::FuzzySearch::tokenize(normalizedQuery);
        for (std::size_t itemIdx = 0; itemIdx < items.value().size(); ++itemIdx)
        {
            if (!matchesQuery(items.value()[itemIdx]->item.displayName(), normalizedQuery, queryTokens))
                continue;
            const auto absoluteIndex = static_cast<long long>(itemIdx);
            filterMatchPosition.emplace(absoluteIndex, static_cast<long long>(filterMatchIndices.size()));
            filterMatchIndices.push_back(absoluteIndex);
        }
    }

    void Side::applyFilter(std::string query)
    {
        if (impl_->filterQuery.value() == query)
            return;

        impl_->findFilterMatches(query);

        // Pagination must apply to the filtered set, not the underlying vector. When the filter
        // is empty the regular pagination (computed off items.size()) takes over again.
        const auto pageSizeValue = std::max(1, impl_->pageSize.value());
        const std::size_t paginationCount = query.empty() ? impl_->items.value().size()
                                                          : impl_->filterMatchIndices.size();
        const int newPageCount = std::max(
            1,
            static_cast<int>(
                (paginationCount + static_cast<std::size_t>(pageSizeValue) - 1) /
                static_cast<std::size_t>(pageSizeValue)
            )
        );
        if (impl_->pageCount.value() != newPageCount)
            impl_->pageCount = newPageCount;
        if (impl_->currentPage.value() != 0)
            impl_->currentPage = 0;

        impl_->filterQuery = std::move(query);
        impl_->selectionManager.refreshSelection();
        impl_->items.modifyNow();
        Nui::globalEventContext.executeActiveEventsImmediately();
    }
}