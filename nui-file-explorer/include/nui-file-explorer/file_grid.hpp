#pragma once

#include <nui-file-explorer/flavor.hpp>
#include <nui-file-explorer/side.hpp>
#include <nui-file-explorer/side_identity.hpp>
#include <nui/utility/move_detector.hpp>

#include <nui/frontend/element_renderer.hpp>
#include <nui/frontend/attributes/impl/attribute.hpp>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace NuiFileExplorer
{
    class FileGrid
    {
      public:
        /**
         * @param first Shown in the left column.
         * @param second Of another kind, shown in the right column. Without it there is only the left column.
         * @param makeSide Makes a second side of a kind, with settings and model but not initialized, when the user
         *        first needs it. Without this function the user has no choice between one and two columns.
         */
        FileGrid(
            std::shared_ptr<Side> first,
            std::shared_ptr<Side> second,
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
         * @brief Shows the first side in the right column and the second one in the left column, or the other way
         * round.
         */
        void swapSides(bool doSwap);

        /**
         * @brief Whether the first side is in the right column.
         */
        bool sidesSwapped() const;

        /**
         * @brief Sets a callback called when the user swaps the sides through the origin menu of a side, with whether
         * they are swapped now. Not called by swapSides.
         */
        void onSidesSwapped(std::function<void(bool)> callback);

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