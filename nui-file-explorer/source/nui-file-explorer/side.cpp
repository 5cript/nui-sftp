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
#include <ui5-sap-icons/icons/synchronize.hpp>
#include <ui5-sap-icons/icons/copy.hpp>
#include <ui5-sap-icons/icons/paste.hpp>
#include <ui5-sap-icons/icons/scissors.hpp>
#include <ui5-sap-icons/icons/laptop.hpp>
#include <ui5-sap-icons/icons/it-host.hpp>
#include <ui5-sap-icons/icons/warning.hpp>
#include <ui5-sap-icons/icons/slim-arrow-down.hpp>
#include <ui5-sap-icons/icons/accept.hpp>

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

        std::uint64_t clipboardSequence = 0;

        /**
         * @brief A document-wide unique id for an origin menu, several file explorers can be open at once.
         */
        std::string nextOriginMenuId(std::string_view where)
        {
            static unsigned int originMenuCount = 0u;
            return fmt::format("nfe-origin-{}-{}", where, ++originMenuCount);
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
    void Side::initialize(Side* otherSide)
    {
        iconFlavor_ = std::make_unique<IconFlavor>(*this, otherSide, IconFlavor::Layout::Icons);
        tilesFlavor_ = std::make_unique<IconFlavor>(*this, otherSide, IconFlavor::Layout::Tiles);
        tableFlavor_ = std::make_unique<TableFlavor>(*this, otherSide);
        impl_->otherSide = otherSide;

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
        // Only a side that moves items within itself can cut, the other side would copy them anyway.
        if (items.empty() || (cut && !impl_->model->actionsOnSide().move))
            return;
        impl_->clipboard = {.items = std::move(items), .cut = cut, .sequence = ++clipboardSequence};
    }

    SideImplementation::Clipboard* Side::pasteableClipboard()
    {
        const auto actions = impl_->model->actionsOnSide();
        const auto takesOwnItems = impl_->clipboard.cut ? actions.move : actions.copy;
        auto* const ownClipboard = !impl_->clipboard.items.empty() && takesOwnItems ? &impl_->clipboard : nullptr;
        auto* const otherClipboard = impl_->otherSide && !impl_->otherSide->impl_->clipboard.items.empty()
            ? &impl_->otherSide->impl_->clipboard
            : nullptr;
        if (otherClipboard != nullptr && (ownClipboard == nullptr || otherClipboard->sequence > ownClipboard->sequence))
            return otherClipboard;
        return ownClipboard;
    }

    void Side::pasteClipboard(std::optional<Item> const& into)
    {
        auto* const clipboardPointer = pasteableClipboard();
        if (clipboardPointer == nullptr)
            return;
        auto& clipboard = *clipboardPointer;
        const auto fromOtherSide = &clipboard != &impl_->clipboard;
        const auto source = fromOtherSide ? impl_->otherSide->identity() : identity();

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

        const auto other = impl_->otherSide ? std::optional{impl_->otherSide->identity()} : std::nullopt;
        if (dropHandlerOf(source.id, identity(), other) == DropHandler::SourceSide)
            return impl_->otherSide->model().onTransfer(clipboard.items, *target);
        const auto action = clipboard.cut ? DropAction::Move : DropAction::Copy;
        impl_->model->onPasteOnSide(
            clipboard.items,
            *target,
            action,
            [impl = impl_.get(), cut = clipboard.cut, sequence = clipboard.sequence]()
            {
                // Cut items are gone from where they were, they can be pasted only once.
                if (cut && impl->clipboard.sequence == sequence)
                    impl->clipboard = {};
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
            style = observe(impl_->displayedOnLeft).generate([this]() -> std::string {
                if (impl_->displayedOnLeft.value())
                    return "order: 0; border-right: 1px solid var(--nui-file-grid-border-color);";
                return "order: 1;";
            }),
            "keydown"_event = [this](Nui::WebApi::KeyboardEvent event) {
                processKeyboardEvent(event);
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
                    style = observe(impl_->displayedOnLeft).generate([this]() -> std::string {
                        if (impl_->displayedOnLeft.value())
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
                        observe(impl_->flavor),
                        [this]() -> Nui::ElementRenderer {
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
                )
            ),
            [this]() -> Nui::ElementRenderer {
                if (!impl_->settings.pathBarOnTop)
                    return pathBar();
                return Nui::nil();
            }()
        );
        // clang-format on
    }

    ISideModel& Side::model()
    {
        return *impl_->model;
    }

    SideIdentity Side::identity() const
    {
        return {.id = impl_->id, .origin = impl_->model->origin()};
    }

    void Side::updateItems(bool sorted, bool reapplySelection)
    {
        const auto& items = impl_->model->items();

        const auto selectedPaths = impl_->selectionManager.selectedPaths();
        impl_->selectionManager.loseTrackToAllSelections();

        std::set<std::filesystem::path> pathSet;

        impl_->items.value().clear();
        const bool showHidden = impl_->showHiddenFiles.value();
        auto visibleItems = items |
            std::views::filter(
                [showHidden](auto const& item)
                {
                    const auto filename = item.displayName();
                    return showHidden || item.isParentLink || filename.empty() || filename[0] != '.';
                }
            );
        for (auto const& item : visibleItems)
            pathSet.insert(item.fullPath);
        std::ranges::transform(
            visibleItems,
            std::back_inserter(impl_->items.value()),
            [](auto const& item)
            {
                return ItemWithInternals{item};
            }
        );
        if (sorted)
            impl_->sortItems();

        // New directory listing invalidates any active filter — clear it so items aren't
        // silently hidden after navigation.
        if (!impl_->filterQuery.value().empty())
            impl_->filterQuery = "";

        // Recompute paging derived state from the new items count. Reset to page 0 on every
        // navigation so users always start from the top of a freshly-loaded directory.
        const auto pageSizeValue = std::max(1, impl_->pageSize.value());
        const auto itemCount = impl_->items.value().size();
        const int newPageCount =
            std::max(1, static_cast<int>((itemCount + static_cast<std::size_t>(pageSizeValue) - 1) /
                                         static_cast<std::size_t>(pageSizeValue)));
        if (impl_->pageCount.value() != newPageCount)
            impl_->pageCount = newPageCount;
        if (impl_->currentPage.value() != 0)
            impl_->currentPage = 0;

        impl_->items.modifyNow();

        // TODO: expensive, also do I want this?
        // reapply selection:
        if (reapplySelection && !selectedPaths.empty())
        {
            std::set<std::filesystem::path> diff;
            std::set_intersection(
                pathSet.begin(),
                pathSet.end(),
                selectedPaths.begin(),
                selectedPaths.end(),
                std::inserter(diff, diff.begin())
            );
            for (auto const& path : diff)
                impl_->selectionManager.select(path);
        }

        // reapply search
        if (auto searchTextBox = impl_->searchTextBox.lock(); searchTextBox)
        {
            const auto query = searchTextBox->val()["value"].as<std::string>();
            if (!query.empty())
                search(query);
        }

        clearNavigationLoading();

        // Reset scroll on the actual scrolling flavor container so a fresh listing always
        // starts from the top, regardless of where the previous directory was scrolled to.
        if (auto contentEl = impl_->scrollContainer.lock(); contentEl)
        {
            const auto scrollers = contentEl->val().call<Nui::val>(
                "querySelectorAll", std::string{".nui-file-grid-icons, .nui-file-grid-table"}
            );
            const auto count = scrollers["length"].as<int>();
            for (int idx = 0; idx < count; ++idx)
                scrollers[idx].set("scrollTop", 0);
        }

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
                [this]() {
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
        impl_->items.modify();
    }

    std::optional<bool> Side::placesOpen() const
    {
        return impl_->isPlacesOpen.value();
    }

    void Side::placesOpen(std::optional<bool> value)
    {
        impl_->isPlacesOpen = value;
    }

    bool Side::placesWide() const
    {
        return impl_->isPlacesWide.value();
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
        if (otherSideToo && impl_->otherSide)
            impl_->otherSide->closePathSuggestions(false);
    }

    void Side::onUneventfulClick()
    {
        closePathSuggestions(true);
        const auto localCloseResult = closeMenus();
        const auto otherCloseResult = impl_->otherSide ? impl_->otherSide->closeMenus() : false;
        if (!localCloseResult && !otherCloseResult)
        {
            impl_->selectionManager.deselectAll();
            if (impl_->otherSide)
                impl_->otherSide->impl_->selectionManager.deselectAll();
        }
    }

    std::vector<Item> Side::selectedItems() const
    {
        std::vector<Item> result{};
        for (auto const& item : impl_->items.value())
        {
            if (item.isSelected() && item.isSelectable())
                result.push_back(item.item);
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
        if (impl_->otherSide)
            impl_->otherSide->closeMenus();

        const auto otherSelected = impl_->otherSide ? impl_->otherSide->selectedItems() : std::vector<Item>{};
        auto menuItems = impl_->model->contextMenuItems(clickItems, otherSelected);

        if (impl_->onSynchronize && impl_->otherSide)
        {
            namespace Snc = ScriptNuiComponents;

            // A directory whose name is not valid UTF-8 has no path to synchronize.
            const auto isSyncRoot = [](std::vector<Item> const& items)
            {
                return items.size() == 1 && items[0].isDirectoryLike() && items[0].nameIsValidUtf8;
            };
            const bool thisSideOk = isSyncRoot(clickItems);
            const bool otherSideOk = isSyncRoot(otherSelected);

            menuItems.push_back(Snc::PopupMenu::separator());
            if (thisSideOk && otherSideOk)
            {
                const bool thisIsLocal = impl_->model->origin() == SideOrigin::Local;
                const auto localPath = thisIsLocal ? clickItems[0].fullPath : otherSelected[0].fullPath;
                const auto remotePath = thisIsLocal ? otherSelected[0].fullPath : clickItems[0].fullPath;
                menuItems.push_back(Snc::PopupMenu::item(
                    impl_->texts.value().contextMenu.synchronize,
                    Ui5Icons::synchronize(),
                    [this, localPath, remotePath]() { impl_->onSynchronize(localPath, remotePath); }
                ));
            }
            else
            {
                menuItems.push_back(Snc::PopupMenu::item(
                    impl_->texts.value().contextMenu.synchronize,
                    Ui5Icons::synchronize(),
                    {},
                    /*disabled=*/true,
                    /*shortcut=*/{},
                    impl_->texts.value().contextMenu.synchronizeHint
                ));
            }
        }

        if (impl_->model->actionsOnSide().any())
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
                        clickItems.empty()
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
                        pasteableClipboard() == nullptr
                    ),
                    Snc::PopupMenu::separator(),
                }
            );
        }

        impl_->contextMenuPopup.setItems(std::move(menuItems));

        const auto mouseEvent = Nui::WebApi::MouseEvent{event};
        impl_->contextMenuPopup.openAt(mouseEvent.clientX(), mouseEvent.clientY());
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
        if (const auto sideElement = impl_->sideElement.lock(); sideElement)
        {
            auto options = Nui::val::object();
            options.set("preventScroll", true);
            sideElement->val().call<void>("focus", options);
        }
        Nui::globalEventContext.executeActiveEventsImmediately();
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

    void Side::onSwapRequested(std::function<void()> requestSwap)
    {
        impl_->onSwapRequested = std::move(requestSwap);
        // Rendered menu items keep pointing at the menus, so they are never replaced.
        auto const* other = impl_->otherSide;
        if (impl_->originCardMenu || !impl_->onSwapRequested || !impl_->settings.showOrigin || !other ||
            !other->impl_->settings.showOrigin)
            return;
        impl_->originCardMenu.emplace(
            ScriptNuiComponents::Popover::Options{.id = nextOriginMenuId("card")}, originMenu(&impl_->originCardMenu)
        );
        impl_->originChipMenu.emplace(
            ScriptNuiComponents::Popover::Options{.id = nextOriginMenuId("chip")}, originMenu(&impl_->originChipMenu)
        );
    }

    void Side::displayedOnLeft(bool value)
    {
        impl_->displayedOnLeft = value;
    }

    void Side::setOnSynchronize(
        std::function<void(std::filesystem::path, std::filesystem::path)> callback
    )
    {
        impl_->onSynchronize = std::move(callback);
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
        for (auto& item : impl_->items.value())
        {
            if (targets.contains(item.item.fullPath))
                item.isPendingDelete(true);
        }
    }

    Nui::ElementRenderer Side::originIconAndKind()
    {
        using namespace Nui::Attributes;
        using Nui::Elements::span;
        using Nui::Elements::fragment;

        const bool isLocal = impl_->model->origin() == SideOrigin::Local;

        // clang-format off
        return fragment(
            isLocal ? Ui5Icons::laptop() : Ui5Icons::it_host(),
            span{class_ = "nui-file-grid-origin-kind"}(
                observe(impl_->texts).generate([this, isLocal]() {
                    return isLocal ? impl_->texts.value().origin.local : impl_->texts.value().origin.remote;
                })
            )
        );
        // clang-format on
    }

    std::string Side::originClass(std::string const& baseClass) const
    {
        return fmt::format(
            "{} {}",
            baseClass,
            impl_->model->origin() == SideOrigin::Local ? "nui-file-grid-origin-local" : "nui-file-grid-origin-remote"
        );
    }

    Nui::ElementRenderer Side::originChip()
    {
        using namespace Nui::Attributes;
        using namespace Nui::Attributes::Literals;
        using Nui::Elements::button;
        using Nui::Elements::fragment;
        using Nui::Elements::span;

        if (!impl_->settings.showOrigin)
            return Nui::nil();

        const auto hostTitle = [this]()
        {
            return Nui::Attributes::title = observe(impl_->originHost).generate([this]() {
                return impl_->originHost.value();
            });
        };

        // clang-format off
        if (!impl_->originChipMenu || !impl_->onSwapRequested)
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

        if (!impl_->settings.showOrigin)
            return Nui::nil();

        // clang-format off
        if (!impl_->originCardMenu || !impl_->onSwapRequested)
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

        Side& local = impl_->model->origin() == SideOrigin::Local ? *this : *impl_->otherSide;
        Side& remote = &local == this ? *impl_->otherSide : *this;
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
            div{
                class_ = "nui-file-grid-origin-menu-heading",
                "aria-hidden"_attr = "true",
            }(
                heading()
            ),
            originMenuItem(local, menu),
            originMenuItem(remote, menu)
        );
        // clang-format on
    }

    Nui::ElementRenderer Side::originMenuItem(Side& shown, std::optional<ScriptNuiComponents::Popover>* menu)
    {
        using namespace Nui::Attributes;
        using namespace Nui::Attributes::Literals;
        using Nui::Elements::button;
        using Nui::Elements::span;

        const bool isCurrent = &shown == this;
        const bool isLocal = shown.impl_->model->origin() == SideOrigin::Local;
        auto* const impl = impl_.get();
        auto* const shownImpl = shown.impl_.get();

        // clang-format off
        return button{
            type = "button",
            class_ = isCurrent ? "nui-file-grid-origin-menu-item nui-file-grid-origin-menu-item-current"
                               : "nui-file-grid-origin-menu-item",
            role = "menuitemradio",
            "aria-checked"_attr = isCurrent ? "true" : "false",
            onClick = [impl, menu, isCurrent](Nui::WebApi::Event event) {
                event.stopPropagation();
                (*menu)->close();
                if (!isCurrent && impl->onSwapRequested)
                    impl->onSwapRequested();
            },
        }(
            isLocal ? Ui5Icons::laptop() : Ui5Icons::it_host(),
            span{class_ = "nui-file-grid-origin-menu-item-text"}(
                span{class_ = "nui-file-grid-origin-menu-item-label"}(
                    observe(impl->texts).generate([impl, isLocal]() {
                        return isLocal ? impl->texts.value().origin.local : impl->texts.value().origin.remote;
                    })
                ),
                span{class_ = "nui-file-grid-origin-host"}(
                    observe(shownImpl->originHost).generate([shownImpl]() {
                        return shownImpl->originHost.value();
                    })
                )
            ),
            isCurrent ? Ui5Icons::accept() : span{class_ = "nui-file-grid-origin-menu-item-check-space"}()
        );
        // clang-format on
    }

    Nui::ElementRenderer Side::headMenu()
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
            class_ = "nui-file-grid-head"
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
            impl_->newItemMenu(toolbarText(&Texts::Toolbar::newMenu), "nfe-new-" + sideId),
            impl_->sortMenu(toolbarText(&Texts::Toolbar::sortMenu), "nfe-sort-" + sideId),
            impl_->viewMenu(toolbarText(&Texts::Toolbar::viewMenu), "nfe-view-" + sideId),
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
                    "keydown"_event = [this](Nui::WebApi::KeyboardEvent event){
                        event.stopPropagation();
                        if (event.key() == "Tab")
                        {
                            event.preventDefault();
                            if (impl_->pathBoxSuggestions.value().empty())
                                return;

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
            for (auto& item : impl_->items.value())
                item.searchHighlight(ItemWithInternals::SearchHighlight::Off);
            return;
        }

        const auto normalizedQuery = Utility::FuzzySearch::normalize(query);
        const auto queryTokens = Utility::FuzzySearch::tokenize(normalizedQuery);

        for (auto& item : impl_->items.value())
        {
            item.searchHighlight(
                matchesQuery(item.item.displayName(), normalizedQuery, queryTokens)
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

        auto& items = impl_->items.value();

        // When a filter is active, non-matching items don't render, so only consider items
        // that are in the filter's match set; otherwise every item is a candidate.
        const bool filterActive = !impl_->filterQuery.value().empty();

        for (std::size_t i = 0; i < items.size(); ++i)
        {
            if (!items[i].isSelectable())
                continue;
            if (filterActive && impl_->filterMatchPosition.find(static_cast<long long>(i)) ==
                                    impl_->filterMatchPosition.end())
                continue;

            auto name = items[i].displayFilename;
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

    void Side::applyFilter(std::string query)
    {
        if (impl_->filterQuery.value() == query)
            return;

        impl_->filterMatchIndices.clear();
        impl_->filterMatchPosition.clear();

        if (!query.empty())
        {
            const auto normalizedQuery = Utility::FuzzySearch::normalize(query);
            const auto queryTokens = Utility::FuzzySearch::tokenize(normalizedQuery);
            auto const& items = impl_->items.value();
            for (std::size_t itemIdx = 0; itemIdx < items.size(); ++itemIdx)
            {
                if (matchesQuery(items[itemIdx].item.displayName(), normalizedQuery, queryTokens))
                {
                    const auto absoluteIndex = static_cast<long long>(itemIdx);
                    impl_->filterMatchPosition.emplace(
                        absoluteIndex, static_cast<long long>(impl_->filterMatchIndices.size())
                    );
                    impl_->filterMatchIndices.push_back(absoluteIndex);
                }
            }
        }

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