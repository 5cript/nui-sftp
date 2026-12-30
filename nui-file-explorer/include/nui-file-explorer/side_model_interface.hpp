#pragma once

#include <nui-file-explorer/item.hpp>
#include <nui-file-explorer/drop_action.hpp>
#include <nui-file-explorer/error.hpp>
#include <nui-file-explorer/flavor.hpp>
#include <nui-file-explorer/side_kind.hpp>
#include <nui-file-explorer/places_provider_interface.hpp>
#include <nui-file-explorer/favorites_provider_interface.hpp>
#include <nui/event_system/observed_value.hpp>
#include <nui/frontend/element_renderer.hpp>
#include <nui-file-explorer/context_menu_item.hpp>

#include <functional>
#include <optional>
#include <filesystem>
#include <string>
#include <vector>

namespace NuiFileExplorer
{
    /**
     * @brief What a side can do with items that come from itself or from another side of its kind.
     */
    struct SideActions
    {
        bool move{false};
        bool copy{false};
        /**
         * @brief Why the side does not move at the moment, shown on the disabled entries. Empty when it does, and for a
         *        side that never will, which has no such entries.
         */
        std::string moveRefusal{};
        /** @brief The same for copies. */
        std::string copyRefusal{};

        bool any() const
        {
            return move || copy;
        }
    };

    /**
     * @brief Items that are dragged over a side.
     */
    struct DraggedItems
    {
        enum class Origin
        {
            SameKind,
            OtherKind,
            Desktop,
            /** @brief Something from elsewhere that is no item, such as a link to a web page. */
            NoItem,
        };

        Origin origin{Origin::SameKind};
        /**
         * @brief Empty for items from the desktop, which are not known before the drop.
         */
        std::vector<Item> items{};
        /**
         * @brief Where they would go below the directory of the side, as for ISideModel::onTransfer().
         */
        std::optional<std::string> subDir{};
        /**
         * @brief What the held modifier keys ask for.
         */
        DropAction suggested{DropAction::Move};
    };

    /**
     * @brief What a side shows while something is dragged over it.
     */
    struct DropHint
    {
        Nui::ElementRenderer label{};
        /** @brief The side does not take the drop, the label says so. */
        bool refused{false};
    };

    class ISideModel;

    /**
     * @brief The side that takes items of the side whose context menu opens: the one in the other column, or a hidden
     *        one of another kind.
     */
    struct OtherSide
    {
        SideKind kind{};
        ISideModel* model{nullptr};
        /**
         * @brief Whether the other column shows it. The user does not see where items go otherwise.
         */
        bool isShown{true};
        /**
         * @brief Empty while the side is hidden, what is selected there must have no effect.
         */
        std::vector<Item> selectedItems{};
        /**
         * @brief Entries that copy or move the items the menu is for to that side, for the model to put in the menu.
         *        None when the side is of another kind.
         */
        std::vector<ContextMenuItem> transferMenuItems{};
    };

    class ISideModel
    {
      public:
        virtual ~ISideModel() = default;
        ISideModel() = default;
        ISideModel(ISideModel const&) = default;
        ISideModel(ISideModel&&) = default;
        ISideModel& operator=(ISideModel const&) = default;
        ISideModel& operator=(ISideModel&&) = default;

        /**
         * @brief Returns the current path.
         *
         * @return Nui::Observed<std::filesystem::path> const&
         */
        virtual Nui::Observed<std::filesystem::path> const& currentPath() const = 0;

        virtual void setItemUpdateFunction(std::function<void(bool, bool)> doUpdate) = 0;

        /**
         * @brief What this side shows.
         */
        virtual SideKind kind() const = 0;

        /**
         * @brief Navigate to the given (full) path.
         *
         * @param path
         */
        virtual void navigateTo(std::filesystem::path const& path) = 0;

        /**
         * @brief Shows the first directory of a new side, the one another side of its kind is at. It may be gone.
         */
        virtual void startIn(std::filesystem::path const& directory)
        {
            navigateTo(directory);
        }

        /**
         * @brief Called when an item is double clicked or ENTER is pressed while an item is selected.
         *
         * @param callback
         */
        virtual void onActivateItem(Item const& item) = 0;

        /**
         * @brief Called when a new item is requested to be created.
         *
         * @param callback
         */
        virtual void onNewItem(Item::Type type) = 0;

        /**
         * @brief Called by side class to get the current items.
         *
         * @param callback
         */
        virtual const std::vector<Item>& items() const = 0;

        /**
         * @brief Set a callback for when the user enters a new path (not triggered by the setPath method).
         *
         * @param callback Called when the user enters a new path (not triggered by the setPath method).
         */
        virtual void onPathChange(std::filesystem::path const& path) = 0;

        /**
         * @brief Set a callback for when the refresh button is clicked.
         *
         * @param callback Called when the refresh button is clicked
         */
        virtual void onRefresh() = 0;

        /**
         * @brief The side is shown again after it was hidden, or something changed its files. Its listing may be out of
         *        date and its directory may be gone.
         */
        virtual void onOutdated()
        {
            onRefresh();
        }

        /**
         * @brief Triggered when items are requested to be deleted.
         *
         * @param callback
         */
        virtual void onDelete(std::vector<Item> const& items) = 0;

        /**
         * @brief Triggered when item is requested to be renamed.
         *
         * @param callback
         */
        virtual void onRename(Item const& item) = 0;

        /**
         * @brief Triggered when item is requested to be queried for attrs.
         *
         * @param callback
         */
        virtual void onProperties(Item const& item) = 0;

        /**
         * @brief Triggered when items of this side are requested to go to @p target, a side of another kind.
         *
         * @param subDir Where the items go below the directory @p target shows: a child directory, ".." for
         *        its parent, nothing for the directory itself (see transferTargetOf).
         */
        virtual void
        onTransfer(ISideModel& target, std::vector<Item> const& items, std::optional<std::string> const& subDir) = 0;

        /**
         * @brief Why items cannot go between this side and one of another kind at the moment, empty while they can. The
         *        context menu shows it on the disabled Paste entry.
         */
        virtual std::string transferRefusal() const
        {
            return {};
        }

        /**
         * @brief The user pasted with the keyboard while transferRefusal() gives a reason. Tells it.
         */
        virtual void showTransferRefused()
        {}

        /**
         * @brief The user cut or pasted with the keyboard while actionsOnSide() says why @p action is not possible.
         *        Tells it.
         */
        virtual void showActionRefused([[maybe_unused]] DropAction action)
        {}

        /**
         * @brief Items from the desktop were dropped on this side.
         *
         * @param items Known by their absolute path on this machine only, see Item::dropped.
         * @param subDir Where the items go below the directory this side shows, as for @ref onTransfer.
         * @param suggested What the modifier keys held during the drop ask for.
         * @param mayBeIncomplete Whether the browser engine may have passed on only some of the dropped items.
         */
        virtual void onDropExternal(
            std::vector<Item> const& items,
            std::optional<std::string> const& subDir,
            DropAction suggested,
            bool mayBeIncomplete
        ) = 0;

        /**
         * @brief What this side can do with items of its own kind that are dropped or pasted on it, nothing by default.
         */
        virtual SideActions actionsOnSide() const
        {
            return {};
        }

        /**
         * @brief Items this side moves or copies itself were dropped on it, see @ref dropHandlerOf.
         *
         * @param subDir Where the items go below the directory this side shows, as for @ref onTransfer.
         * @param suggested What the modifier keys held during the drop ask for.
         */
        virtual void onDropOnSide(
            std::vector<Item> const& /*items*/,
            std::optional<std::string> const& /*subDir*/,
            DropAction /*suggested*/
        )
        {
            onError(Error{.code = ErrorCode::DropOnSameSide});
        }

        /**
         * @brief Says what a drop of @p dragged on this side does and where the items go, or that the side does not
         *        take it. Shown during the drag. Nothing when the drop has no effect.
         */
        virtual std::optional<DropHint> dropHint(DraggedItems const& /*dragged*/) const
        {
            return std::nullopt;
        }

        /**
         * @brief Items of a side of this kind were pasted on this one, see @ref actionsOnSide.
         *
         * @param subDir Where the items go below the directory this side shows, as for @ref onTransfer.
         * @param onQueued Called once the items are on their way, a cut is then taken off the clipboard. May be empty.
         */
        virtual void onPasteOnSide(
            std::vector<Item> const& /*items*/,
            std::optional<std::string> const& /*subDir*/,
            DropAction /*action*/,
            std::function<void()> /*onQueued*/
        )
        {}

        /**
         * @brief Items of another side of this kind were sent to this one with "Copy to Other Side" or "Move to Other
         *        Side", see @ref actionsOnSide. They go to @ref currentPath, also while that is still loading.
         */
        virtual void onSendToSide(std::vector<Item> const& /*items*/, DropAction /*action*/)
        {}

        /**
         * @brief Triggered when an error occurs. The model words the error, so it can localize it.
         */
        virtual void onError(Error const& error) = 0;

        /**
         * @brief Create a list of suggestions for the path box based on the given path.
         * This should be fast and expected to be called on every key press. The output should be limited to the given
         * number of entries only.
         *
         * @param path The path to generate suggestions for
         * @param maxSuggestions The maximum number of suggestions to return (0 = no limit)
         * @param onResultsAvailable Callback to call when results are available
         */
        virtual void generatePathBoxSuggestions(
            std::filesystem::path const& path,
            int maxSuggestions,
            std::function<void(std::vector<std::filesystem::path> const&)> onResultsAvailable
        ) = 0;

        /**
         * @brief Goes back to the previous path, if any.
         */
        virtual void goBack() = 0;

        /**
         * @brief Returns the context menu items for the given selection.
         * Called just before the context menu opens; the returned entries
         * are used directly as PopupMenu items, allowing each side model to
         * expose exactly the actions that make sense for its context.
         *
         * @param selectedItems The items currently selected (may be empty).
         * @param otherSide The side that takes the items, nothing when there is none.
         * @return std::vector<ContextMenuItem>
         */
        virtual std::vector<ContextMenuItem>
        contextMenuItems(std::vector<Item> const& selectedItems, std::optional<OtherSide> const& otherSide) = 0;

        /**
         * @brief Optional interface: provides default system places (XDG / Windows known folders).
         *
         * @return Pointer to the provider or nullptr if not supported.
         */
        virtual IPlacesProvider* placesProvider()
        {
            return nullptr;
        }

        /**
         * @brief Returns true if the root entry ("/") should be shown in the places panel.
         *        Defaults to false; override to enable on non-Windows engines.
         *
         * @return bool
         */
        virtual bool showRootEntry() const
        {
            return false;
        }

        /**
         * @brief Optional interface: provides drive/volume entries (Windows-specific).
         *
         * @return Pointer to the provider or nullptr if not supported.
         */
        virtual IDrivesProvider* drivesProvider()
        {
            return nullptr;
        }

        /**
         * @brief Optional interface: manages user-defined favorite paths.
         *
         * @return Pointer to the provider or nullptr if not supported.
         */
        virtual IFavoritesProvider* favoritesProvider()
        {
            return nullptr;
        }
    };
}