#pragma once

#include <nui-file-explorer/item.hpp>
#include <nui-file-explorer/flavor.hpp>
#include <nui-file-explorer/side_identity.hpp>
#include <nui-file-explorer/side_model_interface.hpp>
#include <nui-file-explorer/side_view.hpp>
#include <nui-file-explorer/item_with_internals.hpp>
#include <nui-file-explorer/side/side_settings.hpp>
#include <nui-file-explorer/side/side_implementation.hpp>
#include <nui-file-explorer/side/icon_flavor.hpp>
#include <nui-file-explorer/side/places.hpp>
#include <nui-file-explorer/side/table_flavor.hpp>

#include <nui/frontend/element_renderer.hpp>
#include <nui/frontend/api/keyboard_event.hpp>
#include <nui/frontend/api/mouse_event.hpp>

#include <functional>
#include <memory>

namespace NuiFileExplorer
{
    class Side
    {
      public:
        friend class FlavorImplementation;
        friend class IconFlavor;
        friend class TableFlavor;

        /**
         * @brief Construct a new side given settings and model.
         *
         * @param settings
         * @param model
         */
        Side(SideSettings settings, std::unique_ptr<ISideModel> model);
        ~Side();
        Side(const Side&) = delete;
        Side& operator=(const Side&) = delete;
        Side(Side&&);
        Side& operator=(Side&&);

        /**
         * @brief Makes the side part of a file explorer, which has to outlive it.
         */
        void initialize(ISideHost& host);

        ISideModel& model();

        /**
         * @brief Tells this side from all others. Stays the same for as long as the side lives.
         */
        SideIdentity identity() const;

        /**
         * @brief Pulls items from model and displays them. With @p reapplySelection, items of the same directory as
         *        before also keep the page and the scroll position.
         */
        void updateItems(bool sorted, bool reapplySelection);

        /**
         * @brief Determines how the grid should be displayed.
         */
        void flavor(Flavor value);

        /**
         * @brief Returns the current grid flavor.
         */
        Flavor flavor() const;

        /**
         * @brief Sets the size of the tiles in the icon view. Does not call SideSettings::onTileSizeChanged.
         * Syncing the change is left to the caller.
         */
        void tileSize(TileSize value);

        /**
         * @brief Returns the size of the tiles in the icon view.
         */
        TileSize tileSize() const;

        /**
         * @brief Whether hidden files are currently shown on this side.
         */
        bool showHiddenFiles() const;

        /**
         * @brief Apply the hidden-file visibility setting.  Invokes the
         *        SideSettings::onShowHiddenFilesChanged callback and re-sorts
         *        visible items — same semantic as toggling via the head-menu
         *        button, minus the user-gesture source.
         */
        void showHiddenFiles(bool value);

        /**
         * @brief Current sort criterion and ascending flag (criterion, ascending).
         */
        std::pair<SortCriterion, bool> sort() const;

        /**
         * @brief Apply a sort criterion + direction and re-sort in place.
         */
        void sort(std::pair<SortCriterion, bool> value);

        /**
         * @brief Places panel open/closed state.  std::nullopt means "follow
         *        the responsive width default", which the ResizeObserver flips
         *        between wide (inline) and narrow (popup) modes.
         */
        std::optional<bool> placesOpen() const;

        /**
         * @brief Force the places panel into the given open state, or clear
         *        the override to fall back to responsive width default.
         */
        void placesOpen(std::optional<bool> value);

        /**
         * @brief Returns all selected items.
         */
        std::vector<Item> selectedItems() const;

        /**
         * @brief Replaces the texts the side renders, for example after a language change. Syncing the change is
         * left to the caller.
         */
        void texts(Texts value);

        /**
         * @brief The texts the side currently renders.
         */
        Texts const& texts() const;

        /**
         * @brief Sets the user and host the origin card names. Syncing the change is left to the caller.
         */
        void originHost(std::string value);

        /**
         * @brief Shows a warning about the origin as an icon on the origin chip and as a line on the origin card, or
         * removes it. Syncing the change is left to the caller.
         */
        void originWarning(std::optional<OriginWarning> value);

        /**
         * @brief Tells the side which column shows it, nothing hides it. It moves there on the next sync of events,
         * without being rendered again.
         *
         * @param kindNextTo The kind of the side in the other column, nothing without one.
         */
        void showInColumn(std::optional<Column> column, std::optional<SideKind> kindNextTo);

        /**
         * @brief Dims the side and takes no mouse and keyboard input for it, or ends that. The caller syncs the change.
         */
        void blocked(bool value);

        /**
         * @brief What the user selected and which of the items are on the screen.
         */
        SideView view();

        /**
         * @brief Shows the items of the model with @p view, on a side that replaces the one it was taken from.
         */
        void restoreView(SideView const& view);

        /**
         * @brief Gives the side the keyboard focus. It has to be displayed.
         */
        void focus();

        /**
         * @brief Returns the paths of all selected items.
         */
        std::vector<std::filesystem::path> selectedPaths() const;

        /**
         * @brief Overlays the shown items at @p fullPaths with a trash icon until the next listing replaces them.
         *        Syncing the change is left to the caller.
         *
         * @param fullPaths The full paths of the items whose delete is queued.
         */
        void markPendingDelete(std::vector<std::filesystem::path> const& fullPaths);

        /**
         * @brief Closes the path suggestions.
         */
        void closePathSuggestions(bool otherSideToo = false) const;

        /**
         * @brief Use this to close all menus and deselect all items.
         */
        void onUneventfulClick();

        /**
         * @brief Set the Path in an input box.
         */
        void path(std::filesystem::path const& path);

        /**
         * @brief Navigates to @p directory and selects the item @p name there once the listing has loaded, as a
         *        single click on it does: the selection is replaced, the keyboard continues from the item, the item
         *        is scrolled into view and the side takes the focus. Navigating elsewhere before the listing arrives
         *        cancels the selection, a listing without the item selects nothing.
         *
         * @param directory The directory to show.
         * @param name The file name of the item in @p directory.
         */
        void navigateAndSelect(std::filesystem::path const& directory, std::filesystem::path const& name);

        /**
         * @brief Returns the current path.
         *
         * @return std::filesystem::path
         */
        std::filesystem::path path();

        /**
         * @brief Closes all menus without deselecting items.
         *
         * @return Returns whether or not the context menu was closed.
         */
        bool closeMenus();

        /**
         * @brief Access the places panel, might return nullptr
         *
         * @return Places*
         */
        Places* places();

        Nui::ElementRenderer operator()();

      private:
        /**
         * @brief How the file explorer names the kind of this side, nullptr without a name.
         */
        SideKindSettings const* kindSettings() const;
        Nui::ElementRenderer originIconAndKind();
        std::string originClass(std::string const& baseClass) const;
        Nui::ElementRenderer originChip();
        Nui::ElementRenderer originChipWarning();
        Nui::ElementRenderer originCard();
        Nui::ElementRenderer originCardContent(bool withChevron);
        Nui::ElementRenderer originCardWarning();
        Nui::ElementRenderer originMenu(std::optional<ScriptNuiComponents::Popover>* menu);
        Nui::ElementRenderer
        originMenuItem(SideKindSettings const& shown, std::optional<ScriptNuiComponents::Popover>* menu);
        Nui::ElementRenderer swapMenuItem(std::optional<ScriptNuiComponents::Popover>* menu);
        Nui::ElementRenderer headMenu();
        Nui::ElementRenderer headTools();
        Nui::ElementRenderer pathBar();
        Nui::ElementRenderer filter();
        Nui::ElementRenderer pathBarSuggestions();
        Nui::ElementRenderer otherColumnButton();

        /**
         * @brief Calls @p callback with each element that scrolls the items and its index.
         */
        void forEachScroller(std::function<void(std::size_t, Nui::val)> const& callback);
        std::vector<double> scrollerPositions();

        /**
         * @brief The scroll positions of the shown items, those still to be restored on a side that is not laid out.
         */
        std::vector<double> scrollPositionsToKeep();

        /**
         * @brief Scrolls each scroller to its position in @p positions, to the top without one.
         */
        void scrollTo(std::vector<double> const& positions);
        void onContextMenu(ItemWithInternals* item, Nui::val event);

        /**
         * @brief Opens the context menu of the selected items next to the first of them, for the menu key.
         */
        void onContextMenuKey(Nui::val event);

        /**
         * @brief Opens the context menu of @p item, or of the selected items without one, at a point of the window.
         */
        void openContextMenu(ItemWithInternals* item, double x, double y);

        /**
         * @brief The context menu entries that copy or move @p items to the directory @p other shows, none when it is
         *        of another kind.
         */
        std::vector<ContextMenuItem> otherSideMenuItems(std::vector<Item> const& items, Side& other);
        void onItemClicked(ItemWithInternals const& item, Nui::WebApi::MouseEvent event);
        void processKeyboardEvent(Nui::WebApi::KeyboardEvent event);

        /**
         * @brief Puts @p items on the clipboard, @p cut moves them when they are pasted on a side of this kind. Only a
         *        side that can move items within itself can cut. Any other empties the clipboard, so that no later
         * paste takes what was on it before.
         */
        void copyToClipboard(std::vector<Item> items, bool cut);

        /**
         * @brief Why this side cannot paste what is on the clipboard, empty when it can or does not say.
         */
        std::string pasteRefusal() const;

        /**
         * @brief Why this side cannot move or copy its own items, empty when it can or does not say.
         */
        std::string refusalOf(DropAction action) const;

        /**
         * @brief Tells the user what @ref refusalOf says, if there is a reason.
         */
        void showRefusalOf(DropAction action);

        /**
         * @brief Tells the user why this side cannot paste what is on the clipboard, if there is a reason.
         */
        void showPasteRefused();

        /**
         * @brief The clipboard if this side can paste what is on it, nullptr otherwise.
         */
        Clipboard* pasteableClipboard();

        /**
         * @brief Pastes what was copied or cut last on any side: items of a side of another kind are transferred, all
         *        others are copied or moved.
         *
         * @param into The directory that takes the items, the directory this side shows when unset.
         */
        void pasteClipboard(std::optional<Item> const& into);
        void search(std::string query);
        void onPathBoxSuggestionHit(std::filesystem::path const& path);

        /**
         *  @brief Mark the side as currently loading a directory listing. Schedules a debounced
         *         visibility hint so fast navigations don't flash a placeholder.
         */
        void beginNavigationLoading();

        /**
         *  @brief Cancel any pending loading-hint timer and clear the loading state.
         */
        void clearNavigationLoading();

        /**
         *  @brief Selects the item requested by @ref navigateAndSelect when the listing just shown is of its
         *         directory, and ends the request.
         */
        void selectPendingItem();

        /**
         *  @brief Commit the search box value as a filter that hides non-matching items.
         *         Used only in paginated mode; for small directories the live highlight path
         *         in @ref search is used instead.
         */
        void applyFilter(std::string query);

        /**
         *  @brief Append @p key to the type-ahead buffer, (re)start the idle timer, and
         *         jump to the first item whose filename starts with the accumulated buffer
         *         (case-insensitive). The match is highlighted using the existing search
         *         highlight so it looks the same as a search box hit.
         */
        void handleTypeAheadKey(std::string const& key);

        /**
         *  @brief Clear the type-ahead buffer and any type-ahead highlight. Leaves the
         *         current selection in place.
         */
        void clearTypeAhead();

      private:
        Nui::ElementRenderer placesPanel();
        /**
         * @brief The frame around the side while a drop would go to it, with the label of ISideModel::dropHint().
         */
        Nui::ElementRenderer dropHint();

      private:
        std::unique_ptr<SideImplementation> impl_;
        std::unique_ptr<IconFlavor> iconFlavor_;
        std::unique_ptr<IconFlavor> tilesFlavor_;
        std::unique_ptr<TableFlavor> tableFlavor_;
        std::unique_ptr<Places> places_;
    };
}