#pragma once

#include <nui/frontend/api/drag_event.hpp>
#include <nui-file-explorer/item.hpp>
#include <nui-file-explorer/side_identity.hpp>
#include <nui-file-explorer/side_model_interface.hpp>

namespace NuiFileExplorer
{
    struct DropEventResult
    {
        /// This drop was handed to the backend, which returns it via rpc elsewhere.
        bool delegatedToBackend = false;
        std::optional<std::vector<Item>> externDroppedItems = std::nullopt;
        /** @brief The side the items come from, unset for items from the desktop. */
        std::optional<SideId> sourceSide = std::nullopt;
        /** @brief Where the items go below the directory of the side they were dropped on, see transferTargetOf. */
        std::optional<std::string> internalDropSubdir = std::nullopt;
        /** @brief Whether the browser engine may have passed on only some of the dropped items. */
        bool mayBeIncomplete = false;
    };

    /**
     * @brief What the modifier keys held during @p event ask for. Items of a side move unless Ctrl, or Alt (Option on
     *        macOS), asks for a copy; items from the desktop are copied unless Shift, or Cmd on macOS, asks for a move.
     */
    DropAction suggestedDropAction(Nui::WebApi::DragEvent const& event, bool fromDesktop);

    /**
     * @brief Reads what was dropped on a side. Files whose paths only the backend can read are handed to it.
     *
     * @param sideId The side the drop hit.
     * @param sideModel The model of that side.
     * @param droppedOnItem The item of that side the drop hit, if any.
     */
    std::optional<DropEventResult> extractDropEvent(
        Nui::WebApi::DragEvent event,
        SideId const& sideId,
        ISideModel& sideModel,
        std::optional<Item> const& droppedOnItem
    );
}