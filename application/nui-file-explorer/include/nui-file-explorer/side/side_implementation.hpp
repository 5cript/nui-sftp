#pragma once

#include <nui-file-explorer/side_identity.hpp>
#include <nui-file-explorer/side_model_interface.hpp>
#include <nui-file-explorer/item_with_internals.hpp>
#include <nui-file-explorer/tile_size.hpp>
#include <nui-file-explorer/side_columns.hpp>
#include <nui-file-explorer/side/side_host.hpp>
#include <nui-file-explorer/side/side_settings.hpp>
#include <nui-file-explorer/side/selection_manager.hpp>
#include <nui-file-explorer/side/pending_selection.hpp>
#include <nui-file-explorer/side/item_order.hpp>
#include <nui-file-explorer/side/tile_size_stepper.hpp>

#include <nui/frontend/val.hpp>

#include <script-nui-components/popup_menu.hpp>
#include <script-nui-components/dropdown_menu.hpp>
#include <script-nui-components/popover.hpp>

#include <nui/frontend/elements.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/api/console.hpp>
#include <nui/event_system/listen.hpp>
#include <nui/event_system/update_by_key.hpp>

#include <utility/enum_string_convert.hpp>
#include <utility/format_bytes.hpp>
#include <utility/algorithm/case_convert.hpp>

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

using namespace std::string_literals;

namespace NuiFileExplorer
{
    class Side;

    struct SideImplementation
    {
        SideId id{generateSideId()};
        SideSettings settings;
        /**
         * @brief The file explorer this side is part of, set by Side::initialize.
         */
        ISideHost* host{nullptr};
        std::unique_ptr<ISideModel> model;

        Nui::Observed<std::vector<ItemRow>> items{};
        Nui::Observed<Flavor> flavor;
        SelectionManager selectionManager{items, flavor.value()};
        Nui::Observed<TileSize> tileSize;
        Nui::Observed<std::pair<SortCriterion, bool>> sorting{{SortCriterion::Name, true}};
        Nui::Observed<bool> showHiddenFiles{false};
        Nui::Observed<Texts> texts{};
        Nui::Observed<std::string> originHost{};
        Nui::Observed<std::optional<OriginWarning>> originWarning{};
        Nui::Observed<std::optional<SideNotice>> notice{};

        std::weak_ptr<Nui::Dom::BasicElement> sideElement{};
        std::weak_ptr<Nui::Dom::BasicElement> scrollContainer{};
        std::weak_ptr<Nui::Dom::BasicElement> searchTextBox{};

        Nui::Observed<bool> isPlacesWide{false};
        Nui::Observed<std::optional<bool>> isPlacesOpen{std::nullopt};
        Nui::val resizeObserver{Nui::val::undefined()};
        // Lifetime sentinel for ResizeObserver callback: the browser can deliver a queued
        // entry after ~Side, at which point `this` is dangling. The callback locks this
        // weak_ptr and no-ops when the Side is gone.
        std::shared_ptr<bool> alive = std::make_shared<bool>(true);

        // Loading-state plumbing for the side. `isLoading` flips immediately when navigation
        // starts; `showLoadingHint` only flips after a debounce so fast navigations don't flash
        // a placeholder element. `loadingHintTimerHandle` carries the setTimeout id to cancel.
        Nui::Observed<bool> isLoading{false};
        Nui::Observed<bool> showLoadingHint{false};
        Nui::val loadingHintTimerHandle{Nui::val::undefined()};
        Nui::ListenRemover<Nui::Observed<std::filesystem::path>> currentPathListener{};
        PendingSelection pendingSelection{};

        // Pagination: render-only slicing. SelectionManager remains index-absolute against
        // the full items vector. Default pageSize is intentionally large (the user prefers
        // unpaginated UX); the footer hides itself when pageCount <= 1.
        Nui::Observed<int> currentPage{0};
        Nui::Observed<int> pageSize{500};
        Nui::Observed<int> pageCount{1};

        // Active search filter (paginated directories). Empty means "no filter". The live
        // highlight mode used for small directories sets per-item `searchHighlight` instead.
        // `filterMatchIndices` is the absolute item indices that pass the filter, in order.
        // `filterMatchPosition` maps an absolute index to its position within the filtered
        // sequence, so the flavor render lambda can decide if the match falls on the current
        // pagination page in O(1).
        Nui::Observed<std::string> filterQuery{""};
        std::vector<long long> filterMatchIndices{};
        std::unordered_map<long long, long long> filterMatchPosition{};

        // Type-ahead: accumulates printable keystrokes while the side has focus. Each new
        // key resets a 750ms timer; on timeout the buffer clears and any type-ahead
        // highlight is lifted. The match is rendered using the existing search-highlight
        // mechanism so it visually matches the search box's highlight style.
        std::string typeAheadBuffer{};
        Nui::val typeAheadTimerHandle{Nui::val::undefined()};

        Nui::Observed<std::vector<std::filesystem::path>> pathBoxSuggestions{};
        bool isEnterDownInPathBox{false};
        /** @brief The button that got the last press of the mouse, null for none. */
        Nui::val buttonPressedByMouse{Nui::val::null()};
        std::map<long long, std::weak_ptr<Nui::Dom::BasicElement>> searchResultElements;
        std::weak_ptr<Nui::Dom::BasicElement> pathBoxElement{};

        ScriptNuiComponents::DropdownMenu newItemMenu{};
        ScriptNuiComponents::DropdownMenu sortMenu{};
        ScriptNuiComponents::DropdownMenu viewMenu{};
        ScriptNuiComponents::PopupMenu contextMenuPopup{};

        /**
         * @brief The column that shows this side, nothing while it is hidden. The left one has the border between the
         * sides on its right.
         */
        Nui::Observed<std::optional<Column>> column{Column::Left};

        Nui::Observed<bool> isBlocked{false};

        /**
         * @brief What the hint for a drag over this side depends on.
         */
        struct DragPoint
        {
            /** @brief Unset for a drag from the desktop. */
            std::optional<SideId> source{};
            /** @brief The item under the pointer, -1 for none. */
            int itemIndex{-1};
            DropAction suggested{DropAction::Move};
            /** @brief False for something from elsewhere that no side takes. */
            bool bringsItems{true};

            friend bool operator==(DragPoint const&, DragPoint const&) = default;
        };

        /**
         * @brief Where the drag over this side was last, nothing while there is none.
         */
        std::optional<DragPoint> dragPoint{};
        /**
         * @brief Nothing hides the hint.
         */
        Nui::Observed<std::optional<DropHint>> dropHint{};
        /**
         * @brief The item that is highlighted because a drop would go into it, -1 for none.
         */
        int dropHoverIndex{-1};

        void endDrag()
        {
            dropHoverIndex = -1;
            if (!dragPoint)
                return;
            dragPoint.reset();
            dropHint = std::nullopt;
        }

        /**
         * @brief The directory of the listed items, a new listing of it keeps page and scroll position.
         */
        std::filesystem::path listedDirectory{};

        /**
         * @brief Where the items of a restored side go once it is laid out, which scrolling needs.
         */
        std::vector<double> restoredScrollPositions{};

        /**
         * @brief The kind of the side in the other column, nothing while there is no other column.
         */
        Nui::Observed<std::optional<SideKind>> kindNextTo{};

        /**
         * @brief The menus of the origin card and the origin chip that choose what this side shows. Made in
         * Side::initialize when there is more than one kind to choose from, then kept for as long as the side lives.
         */
        std::optional<ScriptNuiComponents::Popover> originCardMenu{};
        std::optional<ScriptNuiComponents::Popover> originChipMenu{};

        /**
         * @brief Whether only some of the items have an element, which ones depends on their place in the listing.
         */
        bool isSliced() const
        {
            return pageCount.value() > 1 || !filterQuery.value().empty();
        }

        /**
         * @brief Shows the items in the chosen order. Syncing the change is left to the caller.
         */
        void sortItems()
        {
            selectionManager.keepSelectionInNewOrder(
                [this]()
                {
                    showRows(items.value(), true, !isSliced());
                }
            );
            findFilterMatches(filterQuery.value());
        }

        /**
         * @brief Shows the items in the order the user chose, still scrolled to where they were, and updates the page.
         */
        void changeOrder(std::pair<SortCriterion, bool> order)
        {
            const auto positions = scrollerPositions();
            sorting = order;
            sortItems();
            Nui::globalEventContext.sync();
            // The browser scrolls along with a row that other rows are moved around.
            scrollTo(positions);
        }

        /**
         * @brief Calls @p callback with each element that scrolls the items and its index.
         */
        void forEachScroller(std::function<void(std::size_t, Nui::val)> const& callback);
        std::vector<double> scrollerPositions();

        /**
         * @brief Scrolls each scroller to its position in @p positions, to the top without one.
         */
        void scrollTo(std::vector<double> const& positions);

        /**
         * @brief Finds the items that pass the filter @p query, none when it is empty. Needed again once the items have
         * another order.
         */
        void findFilterMatches(std::string const& query);

        /**
         * @brief Makes the rows of a listing.
         *
         * @param reuse Entries that look as before keep the row that shows them now.
         */
        std::vector<ItemRow> makeRows(std::ranges::input_range auto&& listed, bool reuse) const
        {
            std::map<std::filesystem::path, ItemRow> shown;
            if (reuse)
            {
                for (auto const& row : items.value())
                    shown.emplace(row->item.fullPath, row);
            }

            std::vector<ItemRow> rows;
            for (Item const& item : listed)
            {
                auto row = std::make_shared<ItemWithInternals>(item);
                // Taken out, a server can list a name twice.
                const auto before = shown.extract(item.fullPath);
                if (!before.empty() && before.mapped()->takeOver(*row))
                    row = before.mapped();
                rows.push_back(std::move(row));
            }
            return rows;
        }

        /**
         * @brief Replaces the listing. Syncing the change is left to the caller.
         *
         * @param keepElements Rows that are shown already keep their elements. Not possible when the listing is or was
         * sliced, see @ref isSliced.
         */
        void showRows(std::vector<ItemRow> rows, bool sorted, bool keepElements)
        {
            if (sorted)
            {
                const auto [criterion, ascending] = sorting.value();
                NuiFileExplorer::sortItems(
                    rows,
                    criterion,
                    ascending,
                    [](ItemRow const& row) -> Item const&
                    {
                        return row->item;
                    }
                );
            }
            for (std::size_t index = 0; index != rows.size(); ++index)
                rows[index]->index(index);

            if (keepElements)
            {
                Nui::updateByKey(items, std::move(rows), &ItemRow::get);
                return;
            }
            items.value() = std::move(rows);
            items.modify();
        }

        void focusSide()
        {
            const auto side = sideElement.lock();
            if (!side)
                return;
            auto options = Nui::val::object();
            options.set("preventScroll", true);
            side->val().call<void>("focus", options);
        }

        /**
         * @brief Lets the keys go to the items again once one of @p entries was picked, the menu it was in is gone.
         */
        std::vector<ScriptNuiComponents::PopupMenu::Entry>
        focusingSide(std::vector<ScriptNuiComponents::PopupMenu::Entry> entries)
        {
            for (auto& entry : entries)
            {
                auto* const item = std::get_if<ScriptNuiComponents::PopupMenu::MenuItem>(&entry);
                if (!item)
                    continue;
                item->action = [this, action = std::move(item->action)]()
                {
                    action();
                    focusSide();
                };
            }
            return entries;
        }

        /**
         * @brief Fills the dropdown menus with the current texts.
         */
        void setMenuItems()
        {
            namespace Snc = ScriptNuiComponents;

            newItemMenu.setItems({
                Snc::PopupMenu::item(
                    texts.value().newMenu.file,
                    std::string{},
                    [this]()
                    {
                        this->model->onNewItem(Item::Type::Regular);
                    }
                ),
                Snc::PopupMenu::item(
                    texts.value().newMenu.folder,
                    std::string{},
                    [this]()
                    {
                        this->model->onNewItem(Item::Type::Directory);
                    }
                ),
            });

            sortMenu.setItems(focusingSide({
                Snc::PopupMenu::item(
                    texts.value().sortMenu.nameAscending,
                    std::string{},
                    [this]()
                    {
                        changeOrder({SortCriterion::Name, true});
                    }
                ),
                Snc::PopupMenu::item(
                    texts.value().sortMenu.nameDescending,
                    std::string{},
                    [this]()
                    {
                        changeOrder({SortCriterion::Name, false});
                    }
                ),
                Snc::PopupMenu::item(
                    texts.value().sortMenu.sizeAscending,
                    std::string{},
                    [this]()
                    {
                        changeOrder({SortCriterion::Size, true});
                    }
                ),
                Snc::PopupMenu::item(
                    texts.value().sortMenu.sizeDescending,
                    std::string{},
                    [this]()
                    {
                        changeOrder({SortCriterion::Size, false});
                    }
                ),
                Snc::PopupMenu::item(
                    texts.value().sortMenu.infoAscending,
                    std::string{},
                    [this]()
                    {
                        changeOrder({SortCriterion::Info, true});
                    }
                ),
                Snc::PopupMenu::item(
                    texts.value().sortMenu.infoDescending,
                    std::string{},
                    [this]()
                    {
                        changeOrder({SortCriterion::Info, false});
                    }
                ),
                Snc::PopupMenu::item(
                    texts.value().sortMenu.modificationTimeAscending,
                    std::string{},
                    [this]()
                    {
                        changeOrder({SortCriterion::Mtime, true});
                    }
                ),
                Snc::PopupMenu::item(
                    texts.value().sortMenu.modificationTimeDescending,
                    std::string{},
                    [this]()
                    {
                        changeOrder({SortCriterion::Mtime, false});
                    }
                ),
            }));

            std::vector<Snc::PopupMenu::Entry> viewItems{
                Snc::PopupMenu::sectionHeader(texts.value().viewMenu.style),
                Snc::PopupMenu::item(
                    texts.value().viewMenu.icons,
                    std::string{},
                    [this]()
                    {
                        pickFlavor(Flavor::Icons);
                        Nui::globalEventContext.executeActiveEventsImmediately();
                    }
                ),
                Snc::PopupMenu::item(
                    texts.value().viewMenu.tiles,
                    std::string{},
                    [this]()
                    {
                        pickFlavor(Flavor::Tiles);
                        Nui::globalEventContext.executeActiveEventsImmediately();
                    }
                ),
                Snc::PopupMenu::item(
                    texts.value().viewMenu.table,
                    std::string{},
                    [this]()
                    {
                        pickFlavor(Flavor::Table);
                        Nui::globalEventContext.executeActiveEventsImmediately();
                    }
                ),
            };
            if (flavor.value() != Flavor::Table)
            {
                viewItems.push_back(Snc::PopupMenu::separator());
                viewItems.push_back(Snc::PopupMenu::custom(
                    [this]()
                    {
                        return tileSizeStepper({
                            .tileSize = tileSize,
                            .texts = texts.value().viewMenu,
                            .onPick =
                                [this](TileSize size)
                            {
                                pickTileSize(size);
                            },
                        });
                    }
                ));
            }
            viewMenu.setItems(focusingSide(std::move(viewItems)));
        }

        /**
         * @brief Switches between the icon, tiles and table view. The View menu shows the tile size only in the icon
         * and tiles view. Syncing the change is left to the caller.
         */
        void setFlavor(Flavor value)
        {
            flavor = value;
            selectionManager.setFlavor(value);
            setMenuItems();
        }

        /**
         * @brief Applies the view the user picked and reports it. Syncing the change is left to the caller.
         */
        void pickFlavor(Flavor value)
        {
            setFlavor(value);
            if (settings.onFlavorChanged)
                settings.onFlavorChanged(value);
        }

        /**
         * @brief Applies the tile size the user picked and reports it. Syncing the change is left to the caller.
         */
        void pickTileSize(TileSize size)
        {
            tileSize = size;
            if (settings.onTileSizeChanged)
                settings.onTileSizeChanged(size);
        }

        SideImplementation(SideSettings settings, std::unique_ptr<ISideModel> model)
            : settings{std::move(settings)}
            , model{std::move(model)}
            , flavor{this->settings.flavor}
            , tileSize{this->settings.tileSize}
            , showHiddenFiles{this->settings.showHiddenFiles}
            , texts{this->settings.texts}
            , pageSize{std::max(1, this->settings.pageSize)}
        {
            newItemMenu.setOnOpen(
                [this]()
                {
                    sortMenu.close();
                    viewMenu.close();
                    contextMenuPopup.close();
                }
            );
            sortMenu.setOnOpen(
                [this]()
                {
                    newItemMenu.close();
                    viewMenu.close();
                    contextMenuPopup.close();
                }
            );
            viewMenu.setOnOpen(
                [this]()
                {
                    newItemMenu.close();
                    sortMenu.close();
                    contextMenuPopup.close();
                }
            );

            setMenuItems();

            selectionManager.setScrollIntoViewCallback(
                [this](std::size_t idx)
                {
                    // Keyboard navigation can land us on an item that's outside the current
                    // pagination slice, in that case we first jump to the page that contains
                    // the active index, force the render flush so the element materializes,
                    // and only then scroll it into view.
                    const auto pageSizeValue = std::max(1, pageSize.value());
                    const int targetPage = static_cast<int>(idx / static_cast<std::size_t>(pageSizeValue));
                    if (targetPage != currentPage.value())
                    {
                        currentPage = targetPage;
                        items.modifyNow();
                        Nui::globalEventContext.executeActiveEventsImmediately();
                    }

                    auto elem = items.value()[idx]->element.lock();
                    if (elem)
                    {
                        auto options = Nui::val::object();
                        options.set("behavior", "auto"s);
                        options.set("block", "nearest"s);
                        options.set("inline", "nearest"s);
                        options.set("container", "nearest"s);
                        options.set("scrollMode", "if-needed"s);
                        elem->val().call<void>("scrollIntoView", options);
                    }
                }
            );
        }
    };
}
