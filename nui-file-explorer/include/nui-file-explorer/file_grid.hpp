#pragma once

#include <nui-file-explorer/flavor.hpp>
#include <nui-file-explorer/item.hpp>
#include <nui-file-explorer/side.hpp>
#include <nui-file-explorer/side_columns.hpp>
#include <nui-file-explorer/side_identity.hpp>
#include <nui-file-explorer/side_kind_settings.hpp>
#include <nui/utility/move_detector.hpp>

#include <nui/frontend/element_renderer.hpp>
#include <nui/frontend/attributes/impl/attribute.hpp>

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace NuiFileExplorer
{
    /**
     * @brief What the columns of a file grid show and how wide they are.
     */
    struct FileGridLayout
    {
        ColumnLayout columns{};
        /**
         * @brief Width of the left column in percent, nothing until the user dragged the divider.
         */
        std::optional<double> leftColumnPercent{};
    };

    /**
     * @brief The items copied or cut last in a file grid.
     */
    struct CopiedItems
    {
        /**
         * @brief The index of the side they come from in FileGrid::sides().
         */
        std::size_t side{0};
        std::vector<Item> items{};
        bool cut{false};
    };

    class FileGrid
    {
      public:
        /**
         * @param first Shown in the left column.
         * @param second Of another kind, shown in the right column. Without it there is only the left column.
         * @param kinds The kinds a column can show, in the order of the origin menu. There is no menu for a single one.
         * @param makeSide Makes a second side of a kind, with settings and model but not initialized, when the user
         *        first needs it, nullptr for a kind that has only one side. Without this function the user has no
         *        choice between one and two columns.
         */
        FileGrid(
            std::shared_ptr<Side> first,
            std::shared_ptr<Side> second,
            std::vector<SideKindSettings> kinds,
            std::function<std::shared_ptr<Side>(SideKind const&)> makeSide
        );
        ~FileGrid();
        FileGrid(const FileGrid&) = delete;
        FileGrid& operator=(const FileGrid&) = delete;
        FileGrid(FileGrid&&);
        FileGrid& operator=(FileGrid&&);

        /**
         * @brief Use this to close all menus and deselect all items.
         */
        void onUneventfulClick();

        /**
         * @brief Closes all menus without deselecting items.
         */
        void closeMenus();

        Nui::ElementRenderer operator()(std::vector<Nui::Attribute>&& attributes = {});

        /**
         * @brief The side with the given id, also a hidden one, nullptr when it is none of this grid.
         */
        Side* findSide(SideId const& id);

        /**
         * @brief All sides, hidden ones included. The first side of a kind comes before the second one.
         */
        std::vector<Side*> sides() const;

        /**
         * @brief The sides the columns show, from left to right.
         */
        std::vector<Side*> shownSides() const;

        /**
         * @brief Shows the kind of the first side in the right column and the other kind in the left one, or the other
         * way round. Does nothing while both columns show the same kind.
         */
        void swapSides(bool doSwap);

        /**
         * @brief Shows a side of the kind @p kind to the user. A single column gets a second one with it, of two
         *        columns without that kind the right one changes.
         *
         * @return The side, nullptr when there is none of that kind.
         */
        Side* reveal(SideKind const& kind);

        FileGridLayout layout() const;

        /**
         * @brief Shows the columns as @p layout says, for a file grid that takes the place of another one. Makes the
         *        sides that are missing, they start without a directory unless the first side of their kind has one.
         *
         * @return False without a change when the sides here are of other kinds.
         */
        bool restore(FileGridLayout const& layout);

        /**
         * @brief What can be pasted, nothing before the user copied something.
         */
        std::optional<CopiedItems> copiedItems() const;

        /**
         * @brief Lets the user paste @p copied, for a file grid that takes the place of another one.
         */
        void copiedItems(CopiedItems copied);

        /**
         * @brief Sets a callback called when the user swaps the sides through the origin menu of a side, with whether
         * the kind of the first side is in the right column now. Not called by swapSides.
         */
        void onSidesSwapped(std::function<void(bool)> callback);

        /**
         * @brief Replaces the labels and reasons of the kinds, for example after a language change. They have to be the
         *        same kinds in the same order. Syncing the change is left to the caller.
         */
        void kinds(std::vector<SideKindSettings> value);

        /**
         * @brief Replaces the texts of all sides, for example after a language change. Syncing the change is
         * left to the caller.
         */
        void texts(Texts const& value);

      private:
        Nui::MoveDetector moveDetector_;
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };
}