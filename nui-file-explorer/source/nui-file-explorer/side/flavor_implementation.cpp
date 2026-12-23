#include "nui/frontend/api/console.hpp"
#include <nui-file-explorer/side/flavor_implementation.hpp>
#include <nui-file-explorer/side.hpp>
#include <nui-file-explorer/preprocessor.hpp>
#include <nui-file-explorer/drop_event_extractor.hpp>
#include <nui-file-explorer/side_drag_type.hpp>

#include <nui/frontend/api/json.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>

namespace NuiFileExplorer
{
    namespace
    {
        /**
         * @brief The drop effect for items this side moves or copies within itself, @p suggested when it can do that.
         */
        std::string dropEffectOf(SideActions const& actions, DropAction suggested)
        {
            if (!actions.any())
                return "none";
            const auto copies = actions.copy && (suggested == DropAction::Copy || !actions.move);
            return copies ? "copy" : "move";
        }
    }

    FlavorImplementation::FlavorImplementation(Side& side, Side* otherSide)
        : side_{&side}
        , otherSide_{otherSide}
    {}
    SideImplementation& FlavorImplementation::impl() const
    {
        return *side_->impl_;
    }
    SideImplementation* FlavorImplementation::otherImpl() const
    {
        return otherSide_ ? &*otherSide_->impl_ : nullptr;
    }
    DropHandler FlavorImplementation::handlerOf(std::optional<Ids::SideId> const& source) const
    {
        return dropHandlerOf(
            source, side_->identity(), otherSide_ ? std::optional{otherSide_->identity()} : std::nullopt
        );
    }
    void FlavorImplementation::onDrop(Nui::WebApi::DragEvent event, std::optional<Item> const& droppedOnItem)
    {
        event.stopPropagation();
        event.preventDefault();

        auto eventExtracted = extractDropEvent(event, side_->identity().id, side_->model(), droppedOnItem);
        if (!eventExtracted.has_value())
            return;

        if (eventExtracted->delegatedToBackend)
            return;

        if (eventExtracted->externDroppedItems.has_value())
        {
            if (handlerOf(std::nullopt) == DropHandler::TargetSide)
            {
                side_->model().onDropOnSide(
                    *eventExtracted->externDroppedItems,
                    eventExtracted->internalDropSubdir,
                    suggestedDropAction(event, true)
                );
                return;
            }
            Nui::WebApi::Console::log("External items dropped: ", eventExtracted->externDroppedItems->size());
            if (otherImpl())
            {
                otherSide_->model().onDropExternal(
                    *eventExtracted->externDroppedItems,
                    eventExtracted->internalDropSubdir,
                    eventExtracted->issueWebkitWarning
                );
            }
            return;
        }

        if (!eventExtracted->sourceSide)
            return;

        const auto handler = handlerOf(eventExtracted->sourceSide);
        if (handler == DropHandler::Nobody)
        {
            Nui::WebApi::Console::log("Items of another file explorer were dropped, they are ignored.");
            return;
        }

        const auto fromThisSide = *eventExtracted->sourceSide == side_->identity().id;
        const auto draggedItems = fromThisSide ? side_->selectedItems() : otherSide_->selectedItems();
        if (handler == DropHandler::SourceSide)
        {
            otherSide_->model().onTransfer(draggedItems, eventExtracted->internalDropSubdir);
            return;
        }

        // Dropping the dragged items on one of themselves is taken for a drag that was given up.
        if (droppedOnItem &&
            std::ranges::any_of(
                draggedItems,
                [&droppedOnItem](Item const& item)
                {
                    return item.fullPath == droppedOnItem->fullPath;
                }
            ))
            return;
        side_->model().onDropOnSide(
            draggedItems, eventExtracted->internalDropSubdir, suggestedDropAction(event, false)
        );
    }

    int FlavorImplementation::resolveItemIndex(Nui::val target)
    {
        if (target.isNull() || target.isUndefined())
            return -1;
        auto node = target.call<Nui::val>("closest", "[data-index]"s);
        if (node.isNull() || node.isUndefined())
            return -1;
        auto idxAttr = node.call<Nui::val>("getAttribute", "data-index"s);
        if (idxAttr.isNull() || idxAttr.isUndefined())
            return -1;
        try
        {
            return std::stoi(idxAttr.as<std::string>());
        }
        catch (...)
        {
            return -1;
        }
    }

    void FlavorImplementation::setHoverItem(int index)
    {
        auto& items = impl().items.value();
        int next = index;
        if (next >= 0 &&
            (static_cast<std::size_t>(next) >= items.size() || !items[next].item.isDirectoryLike()))
        {
            next = -1;
        }
        if (next == currentHoverIndex_)
            return;
        if (currentHoverIndex_ >= 0 && static_cast<std::size_t>(currentHoverIndex_) < items.size())
            items[currentHoverIndex_].isDropHovered(false);
        if (next >= 0)
            items[next].isDropHovered(true);
        currentHoverIndex_ = next;
    }

    void FlavorImplementation::onDelegatedDragStart(Nui::WebApi::DragEvent event)
    {
        event.stopPropagation();

        // Preserve prior UX: only items that are part of the current selection can initiate a drag.
        const int index = resolveItemIndex(event.val()["target"]);
        auto& items = impl().items.value();
        if (index < 0 || static_cast<std::size_t>(index) >= items.size() || !items[index].isSelected())
        {
            event.preventDefault();
            return;
        }

        auto dataTransferOpt = event.dataTransfer();
        if (!dataTransferOpt.has_value())
            return;

        Nui::val info = Nui::val::object();
        info.set("sideId", side_->identity().id.value());
        dataTransferOpt->setData("application/json", Nui::JSON::stringify(info));
        dataTransferOpt->setData(sideDragTypeOf(side_->identity().id), "1");
        event.val()["dataTransfer"].set("effectAllowed", "copyMove"s);
    }

    void FlavorImplementation::onDelegatedDragOver(Nui::WebApi::DragEvent event)
    {
        event.val().call<void>("preventDefault");
        setHoverItem(resolveItemIndex(event.val()["target"]));

        // The cursor tells what a drop does: a side moves or copies items of its own kind, if it can, anything else is
        // transferred or taken from the desktop as a copy. The desktop never sees a move, it must not remove what it
        // dragged.
        const auto dataTransfer = event.dataTransfer();
        if (!dataTransfer)
            return;
        const auto source = sideOfDragTypes(dataTransfer->types());
        const auto handler = handlerOf(source);
        const auto effect = [&]() -> std::string
        {
            if (handler == DropHandler::Nobody)
                return "none";
            if (source && handler == DropHandler::TargetSide)
                return dropEffectOf(side_->model().actionsOnSide(), suggestedDropAction(event, false));
            return "copy";
        }();
        event.val()["dataTransfer"].set("dropEffect", effect);
    }

    void FlavorImplementation::onDelegatedDragLeave(Nui::WebApi::DragEvent event)
    {
        auto related = event.val()["relatedTarget"];
        auto current = event.val()["currentTarget"];
        if (!related.isNull() && !related.isUndefined() && !current.isNull() && !current.isUndefined() &&
            current.call<bool>("contains", related))
        {
            return;
        }
        setHoverItem(-1);
    }

    void FlavorImplementation::onDelegatedDrop(Nui::WebApi::DragEvent event)
    {
        const int index = resolveItemIndex(event.val()["target"]);
        setHoverItem(-1);

        auto& items = impl().items.value();
        std::optional<Item> droppedOn;
        if (index >= 0 && static_cast<std::size_t>(index) < items.size())
            droppedOn = items[index].item;
        onDrop(std::move(event), droppedOn);
    }
}